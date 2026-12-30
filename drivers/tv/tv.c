// TV outputs: RGB (PAL timing) with composite sync and software composite (NTSC)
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
#define CVBS_LINE_SIZE 910 // 63.6 us
#define CVBS_SYNC_SIZE 64
#define CVBS_BURST 76
#define CVBS_IMAGE 212 // 320 pixels, 2 samples each
#define CVBS_COLORS 256
#define CVBS_DAC(x) (0x40 | (((x) << 2) & 0x30) | (((x) >> 2) & 0x0C) | ((x) & 3)) // without sync
#define CVBS_BLANK 15
#define CVBS_BLACK 17
#define CVBS_WHITE 43 // above the black one
#define CVBS_CHROMA 15

static uint32_t* cvbs_colors = 0; // samples of the colors, then the text palette without chroma
static uint32_t cvbs_burst;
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
static void __time_critical_func(sync_line)(uint8_t* p, uint32_t types, uint32_t half, uint32_t sync_size, uint32_t levels) {
    for (int i = 2; i--; types >>= 2, p += half) {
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

//основная функция заполнения буферов видеоданных
static bool __time_critical_func(video_timer_callbackTV)(repeating_timer_t* rt) {
    static uint32_t line = 0;
    uint8_t* p;
    while ((p = next_line())) {
        if (++line == N_LINES) line = 0;
        int32_t type = -1; // types of halves: first | second << 2
        if (line < 5) {
            type = (0x55400u >> (line * 4)) & 15;
        } else if (line >= 310 && line < 318) {
            type = (0xD5500155u >> ((line - 310) * 4)) & 15;
        } else if (line == 622) {
            type = 6;
        }
        if (type >= 0) {
            sync_line(p, type, LINE_SIZE / 2, SYNC_SIZE, SYNC << 8 | NO_SYNC);
            continue;
        }
        video_fill(p, SYNC, SYNC_SIZE);
        const uint32_t y = line < 310 ? line - (23 + 24) : line < 622 ? line - (335 + 24) : 240;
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

static bool __time_critical_func(video_timer_callback_cvbs)(repeating_timer_t* rt) {
    static uint32_t line = 0;
    static uint32_t phase = 0; // there are 227.5 periods of the subcarrier in the line
    uint8_t* p;
    while ((p = next_line())) {
        if (++line == 525) line = 0;
        phase ^= 1;
        int32_t type = -1;
        if (line < 9) {
            type = line < 3 || line > 5 ? 5 : 0;
        } else if (line >= 262 && line < 268) {
            type = (0x001556u >> ((line - 262) * 4)) & 15;
        } else if (line >= 268 && line < 272) {
            type = (0xD554u >> ((line - 268) * 4)) & 15;
        }
        if (type >= 0) {
            sync_line(p, type, CVBS_LINE_SIZE / 2, CVBS_SYNC_SIZE, CVBS_DAC(CVBS_BLANK));
            continue;
        }
        const bool text = cvbs_state->bitness == 16; // letters are not readable with the color subcarrier
        video_fill(p, 0, CVBS_SYNC_SIZE);
        video_fill(p + CVBS_SYNC_SIZE, CVBS_DAC(CVBS_BLANK), CVBS_IMAGE - CVBS_SYNC_SIZE);
        if (!text) {
            const uint32_t burst = phase ? cvbs_burst >> 16 | cvbs_burst << 16 : cvbs_burst;
            for (uint32_t i = 0; i < 9; ++i) ((volatile uint32_t*)(p + CVBS_BURST))[i] = burst;
        }
        uint8_t* out = p + CVBS_IMAGE;
        const uint32_t y = line < 262 ? line - 20 : line - 282;
        const video_renderer_fn renderer = video_renderer;
        if (y < 240 && renderer && renderer(out + 320, y)) {
            // each pixel is replaced by 2 samples, the source is always ahead of the destination
            const uint8_t* src = out + 320;
            const uint16_t* colors = (const uint16_t*)(cvbs_colors + (text ? CVBS_COLORS - 200 : 0)) + phase;
            const int32_t next = phase ? -1 : 1;
            for (uint32_t i = 160; i--; out += 4) {
                const uint32_t c0 = *src++;
                const uint32_t c1 = *src++;
                ((uint16_t*)out)[0] = colors[c0 * 2];
                ((uint16_t*)out)[1] = colors[(int32_t)(c1 * 2) + next];
            }
        } else {
            video_fill(out, CVBS_DAC(CVBS_BLACK), 640);
        }
        video_fill(p + CVBS_IMAGE + 640, CVBS_DAC(CVBS_BLANK), CVBS_LINE_SIZE - CVBS_IMAGE - 640);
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

// chroma: 0 - black and white
static uint32_t cvbs_color(uint32_t color888, int32_t chroma) {
    const int32_t B = color888 & 0xff;
    const int32_t G = color888 >> 8 & 0xff;
    const int32_t R = color888 >> 16 & 0xff;
    const int32_t Y = (306 * R + 601 * G + 117 * B) >> 10;
    const int32_t Q = (423 * (B - Y) + 489 * (R - Y)) * chroma / (1024 * 255);
    const int32_t I = (753 * (R - Y) - 274 * (B - Y)) * chroma / (1024 * 255);
    const int32_t y = CVBS_BLACK + Y * CVBS_WHITE / 255;
    return cvbs_sample(y, -I) | cvbs_sample(y, -Q) << 8 | cvbs_sample(y, I) << 16 | cvbs_sample(y, Q) << 24;
}

static bool cvbs_init(void) {
    cvbs_state = get_graphics_state();
    cvbs_colors = (uint32_t*)pvPortMalloc((CVBS_COLORS + 16) * sizeof(uint32_t));
    if (!cvbs_colors) return false;
    for (int i = 0; i < CVBS_COLORS; ++i) cvbs_colors[i] = cvbs_color(i * 0x010101, 0);
    for (int i = 0; i < 16; ++i) {
        cvbs_colors[200 + i] = cvbs_color(video_text_colors[i], CVBS_CHROMA * 3 / 2);
        cvbs_colors[CVBS_COLORS + i] = cvbs_color(video_text_colors[i], 0);
    }
    cvbs_burst = CVBS_DAC(CVBS_BLANK - 7) * 0x01000001u | CVBS_DAC(CVBS_BLANK + 7) * 0x00010100u;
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
    const uint32_t stride = composite ? (CVBS_LINE_SIZE + 3) & ~3 : LINE_SIZE;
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
        &PIO_VIDEO->txf[sm], lines_buf, composite ? CVBS_LINE_SIZE : LINE_SIZE);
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
    // 8 bits of the fraction: 315 / 22 MHz (4 periods of the subcarrier) or 44.8 / 3 MHz
    const uint32_t hz = clock_get_hz(clk_sys);
    const uint32_t div = cvbs_colors ? (hz / 1000 * 704 + 39375 / 2) / 39375 : hz * 3 / 175000;
    pio_sm_set_clkdiv_int_frac(PIO_VIDEO, SM_video, div >> 8, div & 0xFF);
}
