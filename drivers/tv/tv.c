// TV outputs: RGB (PAL timing) with composite sync and software composite (NTSC, PAL)
#include <hardware/clocks.h>
#include <pico/time.h>
#include "FreeRTOS.h"
#include "task.h"
#include "video.h"

#ifndef TV_BASE_PIN
#define TV_BASE_PIN (6)
#endif

static const uint16_t pio_program_instructions_conv_TV[] = {
    //	 .wrap_target
    0x80a0, //  0: pull   block
    0x40e8, //  1: in	 osr, 8
    0x4037, //  2: in	 x, 23
    0x8020, //  3: push   block
    //	 .wrap
};

static const struct pio_program pio_program_conv_addr_TV = {
    .instructions = pio_program_instructions_conv_TV,
    .length = 4,
    .origin = -1,
};

//программа видеовывода VGA
static const uint16_t pio_program_TV_instructions[] = {
    //	 .wrap_target
    0x6008, //  0: out	pins, 8
    //	 .wrap
};

static const struct pio_program program_pio_TV = {
    .instructions = pio_program_TV_instructions,
    .length = 1,
    .origin = -1,
};

// pixel clock is 7.4(6) MHz, each pixel is sent twice
#define N_LINES 625
#define LINE_SIZE 476 // 63.9 us
#define SYNC_SIZE 34 // 4.7 us
#define IMAGE_BEGIN 78 // 10.5 us
#define IMAGE_SHIFT (IMAGE_BEGIN + 33)

#define SYNC 241
#define NO_SYNC 240

#define N_LINE_BUF_log2 (2)
#define N_LINE_BUF (1 << N_LINE_BUF_log2)

static uint8_t* lines_buf = 0;
static uint8_t* __scratch_y("tv_driver_data") rd_addr_DMA_CTRL[N_LINE_BUF] __attribute__((aligned(4 * N_LINE_BUF)));

static uint offs_prg0 = 0;
static uint offs_prg1 = 0;
static int SM_video = -1;
static int SM_conv = -1;

static int dma_chan_ctrl;
static int dma_chan;
static int dma_chan_pal_conv_ctrl;
static int dma_chan_pal_conv;

static uint16_t __scratch_y("palette_conv") conv_color[256] __attribute__((aligned(512)));
static repeating_timer_t video_timer;

// Software composite: 4 samples per period of the color subcarrier, 6-bit DAC is made of pins of RGB
#define CVBS_COLORS 256
#define CVBS_DAC(x) (0x40 | (((x) << 2) & 0x30) | (((x) >> 2) & 0x0C) | ((x) & 3)) // without sync
#define CVBS_BLANK 15
#define CVBS_CHROMA 15
#define CVBS_BURST 7

typedef struct {
    uint16_t lines, size, sync, burst, burst_size, image, image_size; // in samples, burst and image are aligned
    uint8_t black, white, chroma; // the white level is above the black one
    uint8_t phase; // the shift of the subcarrier for each line, samples
} cvbs_t;

static const cvbs_t cvbs_ntsc = { 525, 910, 64, 76, 36, 212, 640, 17, 43, 22, 2 }; // 63.6 us, 227.5 periods
static const cvbs_t cvbs_pal = { 625, 1135, 84, 100, 40, 248, 800, 15, 40, 20, 3 }; // 64 us, 283.75 periods

static cvbs_t cvbs; // the current one, in RAM for the interrupt
static bool is_pal = false;
// 4 samples for each of the colors, 16 text colors without chroma, then the colors for lines with inverted V (PAL)
static uint32_t* cvbs_colors = 0;
static uint32_t cvbs_burst[2];
static const graphics_state_t* cvbs_state;

void tv_set_palette(uint8_t i, uint32_t color888) {
    if (i >= 240) return;
    static const uint8_t conv0[] = { 0b00, 0b00, 0b01, 0b10, 0b10, 0b10, 0b11, 0b11 };
    static const uint8_t conv1[] = { 0b00, 0b01, 0b01, 0b01, 0b10, 0b11, 0b11, 0b11 };
    const uint8_t B = (color888 & 0xff) / 42;
    const uint8_t G = (color888 >> 8 & 0xff) / 42;
    const uint8_t R = (color888 >> 16 & 0xff) / 42;
    const uint8_t c_hi = conv0[R] << 4 | conv0[G] << 2 | conv0[B];
    const uint8_t c_lo = conv1[R] << 4 | conv1[G] << 2 | conv1[B];
    conv_color[i] = 0xc0c0 | c_hi << 8 | c_lo;
}

// Halves of the lines with frame sync: 0 - |___|--, 1 - |_|----, 2 - |__|---, 3 - ------
static void __time_critical_func(sync_line)(uint8_t* p, uint32_t types, uint32_t size, uint32_t sync_size, uint32_t levels) {
    uint32_t half = size >> 1;
    for (int i = 2; i--; types >>= 2, p += half, half = size - half) {
        const uint32_t type = types & 3;
        const uint32_t sync = type == 0 ? half - sync_size : type == 1 ? sync_size / 2 : type == 2 ? sync_size : 0;
        video_fill(p, levels >> 8, sync);
        video_fill(p + sync, levels, half - sync);
    }
}

static uint32_t inx_out = 0;

// the next line to be filled, 0 - all of them are ready
static uint8_t* __time_critical_func(next_line)(void) {
    //индекс выводимой строки
    const uint32_t inx = (dma_hw->ch[dma_chan_ctrl].read_addr - (uint32_t)rd_addr_DMA_CTRL) / 4 - 2;
    if (inx_out == (inx & (N_LINE_BUF - 1))) return 0;
    uint8_t* p = rd_addr_DMA_CTRL[inx_out];
    inx_out = (inx_out + 1) & (N_LINE_BUF - 1);
    return p;
}

// types of halves of the line for 625 lines: first | second << 2, -1 - there is no frame sync
static int32_t __time_critical_func(line_type_625)(uint32_t line) {
    if (line < 5) return (0x55400u >> (line * 4)) & 15;
    if (line >= 310 && line < 318) return (0xD5500155u >> ((line - 310) * 4)) & 15;
    return line == 622 ? 6 : -1;
}

static uint32_t __time_critical_func(line_y_625)(uint32_t line) {
    return line < 310 ? line - (23 + 24) : line < 622 ? line - (335 + 24) : 240;
}

static int32_t __time_critical_func(line_type_525)(uint32_t line) {
    if (line < 9) return line < 3 || line > 5 ? 5 : 0;
    if (line >= 262 && line < 268) return (0x001556u >> ((line - 262) * 4)) & 15;
    if (line >= 268 && line < 272) return (0xD554u >> ((line - 268) * 4)) & 15;
    return -1;
}

//основная функция заполнения буферов видеоданных
static bool __time_critical_func(video_timer_callbackTV)(repeating_timer_t* rt) {
    static uint32_t line = 0;
    uint8_t* p;
    while ((p = next_line())) {
        if (++line == N_LINES) line = 0;
        const int32_t type = line_type_625(line);
        if (type >= 0) {
            sync_line(p, type, LINE_SIZE, SYNC_SIZE, SYNC << 8 | NO_SYNC);
            continue;
        }
        video_fill(p, SYNC, SYNC_SIZE);
        const uint32_t y = line_y_625(line);
        const video_renderer_fn renderer = video_renderer;
        if (y < 240 && renderer && renderer(p + IMAGE_SHIFT, y)) {
            video_fill(p + SYNC_SIZE, NO_SYNC, IMAGE_SHIFT - SYNC_SIZE);
            video_fill(p + IMAGE_SHIFT + 320, NO_SYNC, LINE_SIZE - IMAGE_SHIFT - 320);
        } else {
            video_fill(p + SYNC_SIZE, NO_SYNC, LINE_SIZE - SYNC_SIZE);
        }
    }
    return true;
}

// Pixels are replaced by samples of their colors, the source is always ahead of the destination.
// Phase of the samples is the same for all of words of the line
static void __time_critical_func(cvbs_image)(uint32_t* out, const uint8_t* src, const uint32_t* colors, uint32_t shift) {
    const uint8_t* const end = src + 320;
    const uint32_t back = (32 - shift) & 31;
    #define PIXEL(name) uint32_t name = colors[*src++]; name = name >> shift | name << back
    if (cvbs.image_size == 640) { // 2 samples for each pixel
        while (src != end) {
            PIXEL(c0);
            PIXEL(c1);
            *out++ = (c0 & 0xFFFF) | (c1 & 0xFFFF0000);
        }
        return;
    }
    while (src != end) { // 5 samples for 2 pixels
        PIXEL(c0);
        PIXEL(c1);
        PIXEL(c2);
        PIXEL(c3);
        PIXEL(c4);
        *out++ = (c0 & 0xFFFFFF) | (c1 & 0xFF000000);
        *out++ = (c1 & 0xFF) | (c2 & 0xFFFFFF00);
        *out++ = (c3 & 0xFFFF) | (c4 & 0xFFFF0000);
        PIXEL(c5);
        PIXEL(c6);
        PIXEL(c7);
        *out++ = (c4 & 0xFF) | (c5 & 0xFFFF00) | (c6 & 0xFF000000);
        *out++ = (c6 & 0xFFFF) | (c7 & 0xFFFF0000);
    }
    #undef PIXEL
}

static bool __time_critical_func(video_timer_callback_cvbs)(repeating_timer_t* rt) {
    static uint32_t line = 0;
    static uint32_t phase = 0; // of the subcarrier, samples
    static uint32_t inverted = 0; // V, for PAL
    uint8_t* p;
    while ((p = next_line())) {
        if (++line >= cvbs.lines) line = 0;
        phase = (phase + cvbs.phase) & 3;
        const bool pal = cvbs.phase & 1;
        if (pal) inverted ^= 1;
        else inverted = 0;
        const int32_t type = pal ? line_type_625(line) : line_type_525(line);
        if (type >= 0) {
            sync_line(p, type, cvbs.size, cvbs.sync, CVBS_DAC(CVBS_BLANK));
            continue;
        }
        const bool text = cvbs_state->bitness == 16; // letters are not readable with the color subcarrier
        const uint32_t shift = phase * 8;
        const uint32_t image = cvbs.image;
        const uint32_t image_size = cvbs.image_size;
        video_fill(p, 0, cvbs.sync);
        video_fill(p + cvbs.sync, CVBS_DAC(CVBS_BLANK), image - cvbs.sync);
        if (!text) {
            uint32_t burst = cvbs_burst[inverted];
            burst = burst >> shift | burst << ((32 - shift) & 31);
            volatile uint32_t* b = (volatile uint32_t*)(p + cvbs.burst);
            for (uint32_t i = cvbs.burst_size / 4; i--; ) *b++ = burst;
        }
        uint8_t* out = p + image;
        uint8_t* src = out + image_size - 320;
        const uint32_t y = pal ? line_y_625(line) : line < 262 ? line - 20 : line - 282;
        const video_renderer_fn renderer = video_renderer;
        if (y < 240 && renderer && renderer(src, y)) {
            cvbs_image((uint32_t*)out, src, cvbs_colors + (text ? CVBS_COLORS - 200 : inverted ? CVBS_COLORS + 16 : 0), shift);
        } else {
            video_fill(out, CVBS_DAC(cvbs.black), image_size);
        }
        video_fill(out + image_size, CVBS_DAC(CVBS_BLANK), cvbs.size - image - image_size);
    }
    return true;
}

static uint32_t cvbs_sample(int32_t y, int32_t c) {
    if (c > CVBS_CHROMA) c = CVBS_CHROMA;
    if (c < -CVBS_CHROMA) c = -CVBS_CHROMA;
    y += c;
    if (y > 63) y = 63;
    return CVBS_DAC(y);
}

// a, b - chroma in the samples 0 and 1, it is opposite in 2 and 3
static uint32_t cvbs_samples(int32_t y, int32_t a, int32_t b) {
    return cvbs_sample(y, a) | cvbs_sample(y, b) << 8 | cvbs_sample(y, -a) << 16 | cvbs_sample(y, -b) << 24;
}

// chroma: 0 - black and white, < 0 - inverted V
static uint32_t cvbs_color(uint32_t color888, int32_t chroma) {
    const int32_t B = color888 & 0xff;
    const int32_t G = color888 >> 8 & 0xff;
    const int32_t R = color888 >> 16 & 0xff;
    const int32_t Y = (306 * R + 601 * G + 117 * B) >> 10;
    const int32_t y = cvbs.black + Y * cvbs.white / 255;
    const int32_t k = chroma < 0 ? -chroma : chroma;
    if (is_pal) { // V, U
        return cvbs_samples(y, 898 * (R - Y) * chroma / (1024 * 255), 505 * (B - Y) * k / (1024 * 255));
    }
    const int32_t Q = (423 * (B - Y) + 489 * (R - Y)) * k / (1024 * 255);
    const int32_t I = (753 * (R - Y) - 274 * (B - Y)) * k / (1024 * 255);
    return cvbs_samples(y, -I, -Q);
}

static bool cvbs_init(void) {
    cvbs = is_pal ? cvbs_pal : cvbs_ntsc;
    cvbs_state = get_graphics_state();
    cvbs_colors = (uint32_t*)pvPortMalloc((is_pal ? CVBS_COLORS * 2 + 16 : CVBS_COLORS + 16) * sizeof(uint32_t));
    if (!cvbs_colors) return false;
    for (int t = 0; t <= is_pal; ++t) {
        uint32_t* const colors = cvbs_colors + (t ? CVBS_COLORS + 16 : 0);
        const int32_t chroma = t ? -cvbs.chroma : cvbs.chroma;
        for (int i = 0; i < CVBS_COLORS; ++i) colors[i] = cvbs_color(i * 0x010101, 0);
        for (int i = 0; i < 16; ++i) colors[200 + i] = cvbs_color(video_text_colors[i], chroma);
    }
    cvbs.white = 63 - cvbs.black; // there is no chroma above the white text
    for (int i = 0; i < 16; ++i) cvbs_colors[CVBS_COLORS + i] = cvbs_color(video_text_colors[i], 0);
    cvbs_burst[0] = is_pal ? cvbs_samples(CVBS_BLANK, CVBS_BURST, -CVBS_BURST) : cvbs_samples(CVBS_BLANK, -CVBS_BURST, CVBS_BURST);
    cvbs_burst[1] = cvbs_samples(CVBS_BLANK, -CVBS_BURST, -CVBS_BURST);
    return true;
}

// conversion of the palette for RGB: PIO SM and 2 DMA channels
static void rgb_init(void) {
    SM_conv = pio_claim_unused_sm(PIO_VIDEO, true);
    dma_chan_pal_conv_ctrl = dma_claim_unused_channel(true);
    dma_chan_pal_conv = dma_claim_unused_channel(true);

    //заполнение палитры по умолчанию(ч.б.)
    for (int i = 0; i < 240; ++i) tv_set_palette(i, (i << 16) | (i << 8) | i);
    for (int i = 0; i < 16; ++i) tv_set_palette(200 + i, video_text_colors[i]);
    conv_color[NO_SYNC] = 0b1100000011000000; //нет синхры
    conv_color[SYNC] = 0b1000000010000000; //есть синхра

    offs_prg1 = pio_add_program(PIO_VIDEO, &pio_program_conv_addr_TV);
    video_pio_set_x(SM_conv, (uint32_t)conv_color >> 9);

    //настройка PIO SM для конвертации
    pio_sm_config c_c = pio_get_default_sm_config();
    sm_config_set_wrap(&c_c, offs_prg1, offs_prg1 + (pio_program_conv_addr_TV.length - 1));
    sm_config_set_in_shift(&c_c, true, false, 32);
    pio_sm_init(PIO_VIDEO, SM_conv, offs_prg1, &c_c);
    pio_sm_set_enabled(PIO_VIDEO, SM_conv, true);
}

static void rgb_conv_start(void) {
    //канал - конвертер палитры
    video_dma_setup(dma_chan_pal_conv, dma_chan_pal_conv_ctrl, DMA_SIZE_16, false, pio_get_dreq(PIO_VIDEO, SM_video, true),
        &PIO_VIDEO->txf[SM_video], conv_color, 1);
    //канал управления конвертером палитры
    video_dma_setup(dma_chan_pal_conv_ctrl, dma_chan_pal_conv, DMA_SIZE_32, false, pio_get_dreq(PIO_VIDEO, SM_conv, false),
        &dma_hw->ch[dma_chan_pal_conv].read_addr, &PIO_VIDEO->rxf[SM_conv], 1);
    dma_start_channel_mask(1u << dma_chan_pal_conv_ctrl);
}

//выделение и настройка общих ресурсов: 4 DMA канала, 2 PIO программы и 2 SM (композит - 2 канала, 1 программа и 1 SM)
bool tv_start(bool composite) {
    const uint32_t line_size = !composite ? LINE_SIZE : is_pal ? cvbs_pal.size : cvbs_ntsc.size;
    const uint32_t stride = (line_size + 3) & ~3;
    lines_buf = (uint8_t*)pvPortMalloc(N_LINE_BUF * stride);
    if (!lines_buf) return false;
    if (composite && !cvbs_init()) {
        vPortFree(lines_buf);
        lines_buf = 0;
        return false;
    }
    video_fill(lines_buf, composite ? CVBS_DAC(CVBS_BLANK) : NO_SYNC, N_LINE_BUF * stride);
    for (int i = 0; i < N_LINE_BUF; ++i) rd_addr_DMA_CTRL[i] = lines_buf + i * stride;
    inx_out = 0;
    video_bgcolor = 200;

    SM_video = pio_claim_unused_sm(PIO_VIDEO, true);
    dma_chan_ctrl = dma_claim_unused_channel(true);
    dma_chan = dma_claim_unused_channel(true);
    if (!composite) rgb_init();

    offs_prg0 = pio_add_program(PIO_VIDEO, &program_pio_TV);
    //настройка PIO SM для вывода данных
    pio_sm_config c_c = pio_get_default_sm_config();
    sm_config_set_wrap(&c_c, offs_prg0, offs_prg0 + (program_pio_TV.length - 1));
    for (int i = 0; i < 8; i++) {
        pio_gpio_init(PIO_VIDEO, TV_BASE_PIN + i);
        gpio_set_drive_strength(TV_BASE_PIN + i, GPIO_DRIVE_STRENGTH_12MA);
        gpio_set_slew_rate(TV_BASE_PIN + i, GPIO_SLEW_RATE_FAST);
    }
    pio_sm_set_consecutive_pindirs(PIO_VIDEO, SM_video, TV_BASE_PIN, 8, true); //конфигурация пинов на выход
    sm_config_set_out_pins(&c_c, TV_BASE_PIN, 8);
    sm_config_set_out_shift(&c_c, true, true, composite ? 8 : 16);
    sm_config_set_fifo_join(&c_c, PIO_FIFO_JOIN_TX);
    pio_sm_init(PIO_VIDEO, SM_video, offs_prg0, &c_c);
    tv_reclock();
    pio_sm_set_enabled(PIO_VIDEO, SM_video, true);

    //основной рабочий канал
    const int sm = composite ? SM_video : SM_conv;
    video_dma_setup(dma_chan, dma_chan_ctrl, DMA_SIZE_8, true, pio_get_dreq(PIO_VIDEO, sm, true),
        &PIO_VIDEO->txf[sm], lines_buf, line_size);
    //контрольный канал для основного
    video_dma_setup(dma_chan_ctrl, dma_chan, DMA_SIZE_32, true, DREQ_FORCE,
        &dma_hw->ch[dma_chan].read_addr, rd_addr_DMA_CTRL, 1);
    dma_channel_config cfg = dma_get_channel_config(dma_chan_ctrl);
    channel_config_set_ring(&cfg, false, 2 + N_LINE_BUF_log2);
    dma_channel_set_config(dma_chan_ctrl, &cfg, false);
    if (!composite) rgb_conv_start();
    dma_start_channel_mask(1u << dma_chan_ctrl);

    return add_repeating_timer_us(20, composite ? video_timer_callback_cvbs : video_timer_callbackTV, NULL, &video_timer);
}

void tv_stop(void) {
    if (!lines_buf) return; // it was not started
    cancel_repeating_timer(&video_timer);
    uint32_t channels = (1u << dma_chan_ctrl) | (1u << dma_chan);
    if (SM_conv >= 0) channels |= (1u << dma_chan_pal_conv_ctrl) | (1u << dma_chan_pal_conv);
    video_dma_stop(channels, 0);
    pio_sm_set_enabled(PIO_VIDEO, SM_video, false);
    if (SM_conv >= 0) {
        pio_sm_set_enabled(PIO_VIDEO, SM_conv, false);
        pio_remove_program(PIO_VIDEO, &pio_program_conv_addr_TV, offs_prg1);
        pio_sm_unclaim(PIO_VIDEO, SM_conv);
        SM_conv = -1;
    }
    pio_remove_program(PIO_VIDEO, &program_pio_TV, offs_prg0);
    pio_sm_unclaim(PIO_VIDEO, SM_video);
    SM_video = -1;
    vPortFree(cvbs_colors);
    cvbs_colors = 0;
    vPortFree(lines_buf);
    lines_buf = 0;
}

void tv_reclock(void) {
    if (SM_video < 0) return;
    // 8 bits of the fraction: 4 periods of the subcarrier (17.734475 or 315 / 22 MHz) or 44.8 / 3 MHz
    const uint32_t hz = clock_get_hz(clk_sys);
    const uint32_t khz = hz / 1000;
    const uint32_t div = !cvbs_colors ? hz * 3 / 175000 :
        is_pal ? (khz * 2048 + 141876 / 2) / 141876 : (khz * 704 + 39375 / 2) / 39375;
    pio_sm_set_clkdiv_int_frac(PIO_VIDEO, SM_video, div >> 8, div & 0xFF);
}

void tv_set_pal(bool pal) {
    if (is_pal == pal) return;
    is_pal = pal;
    if (cvbs_colors) { // to be restarted
        tv_stop();
        tv_start(true);
    }
}

bool tv_is_pal(void) {
    return is_pal;
}
