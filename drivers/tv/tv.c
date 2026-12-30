// RGB (PAL timing) output with composite sync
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
static uint8_t* __time_critical_func(half_line)(uint8_t* p, uint32_t type) {
    const uint32_t half = LINE_SIZE / 2;
    const uint32_t sync = type == 0 ? half - SYNC_SIZE : type == 1 ? SYNC_SIZE / 2 : type == 2 ? SYNC_SIZE : 0;
    video_fill(p, SYNC, sync);
    video_fill(p + sync, NO_SYNC, half - sync);
    return p + half;
}

//основная функция заполнения буферов видеоданных
static bool __time_critical_func(video_timer_callbackTV)(repeating_timer_t* rt) {
    static uint32_t inx_out = 0;
    static uint32_t line = 0;
    while (true) {
        //индекс выводимой строки
        const uint32_t inx = (dma_hw->ch[dma_chan_ctrl].read_addr - (uint32_t)rd_addr_DMA_CTRL) / 4 - 2;
        if (inx_out == (inx & (N_LINE_BUF - 1))) break;
        uint8_t* p = rd_addr_DMA_CTRL[inx_out];
        inx_out = (inx_out + 1) & (N_LINE_BUF - 1);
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
            half_line(half_line(p, type & 3), type >> 2);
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

//выделение и настройка общих ресурсов - 4 DMA канала, PIO программ и 2 SM
bool tv_start(void) {
    lines_buf = (uint8_t*)pvPortMalloc(N_LINE_BUF * LINE_SIZE);
    if (!lines_buf) return false;
    video_fill(lines_buf, NO_SYNC, N_LINE_BUF * LINE_SIZE);
    for (int i = 0; i < N_LINE_BUF; ++i) rd_addr_DMA_CTRL[i] = lines_buf + i * LINE_SIZE;

    SM_video = pio_claim_unused_sm(PIO_VIDEO, true);
    SM_conv = pio_claim_unused_sm(PIO_VIDEO, true);
    dma_chan_ctrl = dma_claim_unused_channel(true);
    dma_chan = dma_claim_unused_channel(true);
    dma_chan_pal_conv_ctrl = dma_claim_unused_channel(true);
    dma_chan_pal_conv = dma_claim_unused_channel(true);

    //заполнение палитры по умолчанию(ч.б.)
    for (int i = 0; i < 240; ++i) tv_set_palette(i, (i << 16) | (i << 8) | i);
    for (int i = 0; i < 16; ++i) tv_set_palette(200 + i, video_text_colors[i]);
    video_bgcolor = 200;
    conv_color[NO_SYNC] = 0b1100000011000000; //нет синхры
    conv_color[SYNC] = 0b1000000010000000; //есть синхра

    offs_prg1 = pio_add_program(PIO_VIDEO, &pio_program_conv_addr_TV);
    offs_prg0 = pio_add_program(PIO_VIDEO, &program_pio_TV);
    video_pio_set_x(SM_conv, (uint32_t)conv_color >> 9);

    //настройка PIO SM для конвертации
    pio_sm_config c_c = pio_get_default_sm_config();
    sm_config_set_wrap(&c_c, offs_prg1, offs_prg1 + (pio_program_conv_addr_TV.length - 1));
    sm_config_set_in_shift(&c_c, true, false, 32);
    pio_sm_init(PIO_VIDEO, SM_conv, offs_prg1, &c_c);
    pio_sm_set_enabled(PIO_VIDEO, SM_conv, true);

    //настройка PIO SM для вывода данных
    c_c = pio_get_default_sm_config();
    sm_config_set_wrap(&c_c, offs_prg0, offs_prg0 + (program_pio_TV.length - 1));
    for (int i = 0; i < 8; i++) {
        pio_gpio_init(PIO_VIDEO, TV_BASE_PIN + i);
        gpio_set_drive_strength(TV_BASE_PIN + i, GPIO_DRIVE_STRENGTH_12MA);
        gpio_set_slew_rate(TV_BASE_PIN + i, GPIO_SLEW_RATE_FAST);
    }
    pio_sm_set_consecutive_pindirs(PIO_VIDEO, SM_video, TV_BASE_PIN, 8, true); //конфигурация пинов на выход
    sm_config_set_out_pins(&c_c, TV_BASE_PIN, 8);
    sm_config_set_out_shift(&c_c, true, true, 16);
    sm_config_set_fifo_join(&c_c, PIO_FIFO_JOIN_TX);
    pio_sm_init(PIO_VIDEO, SM_video, offs_prg0, &c_c);
    tv_reclock();
    pio_sm_set_enabled(PIO_VIDEO, SM_video, true);

    //основной рабочий канал
    video_dma_setup(dma_chan, dma_chan_ctrl, DMA_SIZE_8, true, pio_get_dreq(PIO_VIDEO, SM_conv, true),
        &PIO_VIDEO->txf[SM_conv], lines_buf, LINE_SIZE);
    //контрольный канал для основного
    video_dma_setup(dma_chan_ctrl, dma_chan, DMA_SIZE_32, true, DREQ_FORCE,
        &dma_hw->ch[dma_chan].read_addr, rd_addr_DMA_CTRL, 1);
    dma_channel_config cfg = dma_get_channel_config(dma_chan_ctrl);
    channel_config_set_ring(&cfg, false, 2 + N_LINE_BUF_log2);
    dma_channel_set_config(dma_chan_ctrl, &cfg, false);
    //канал - конвертер палитры
    video_dma_setup(dma_chan_pal_conv, dma_chan_pal_conv_ctrl, DMA_SIZE_16, false, pio_get_dreq(PIO_VIDEO, SM_video, true),
        &PIO_VIDEO->txf[SM_video], conv_color, 1);
    //канал управления конвертером палитры
    video_dma_setup(dma_chan_pal_conv_ctrl, dma_chan_pal_conv, DMA_SIZE_32, false, pio_get_dreq(PIO_VIDEO, SM_conv, false),
        &dma_hw->ch[dma_chan_pal_conv].read_addr, &PIO_VIDEO->rxf[SM_conv], 1);
    dma_start_channel_mask(1u << dma_chan_pal_conv_ctrl);
    dma_start_channel_mask(1u << dma_chan_ctrl);

    return add_repeating_timer_us(20, video_timer_callbackTV, NULL, &video_timer);
}

void tv_stop(void) {
    if (!lines_buf) return; // it was not started
    cancel_repeating_timer(&video_timer);
    video_dma_stop((1u << dma_chan_ctrl) | (1u << dma_chan) | (1u << dma_chan_pal_conv_ctrl) | (1u << dma_chan_pal_conv), 0);
    pio_set_sm_mask_enabled(PIO_VIDEO, (1u << SM_video) | (1u << SM_conv), false);
    pio_remove_program(PIO_VIDEO, &pio_program_conv_addr_TV, offs_prg1);
    pio_remove_program(PIO_VIDEO, &program_pio_TV, offs_prg0);
    pio_sm_unclaim(PIO_VIDEO, SM_video);
    pio_sm_unclaim(PIO_VIDEO, SM_conv);
    SM_video = -1;
    vPortFree(lines_buf);
    lines_buf = 0;
}

void tv_reclock(void) {
    if (SM_video < 0) return;
    const uint32_t div = clock_get_hz(clk_sys) * 3 / 175000; // 44.8 / 3 MHz, 8 bits of the fraction
    pio_sm_set_clkdiv_int_frac(PIO_VIDEO, SM_video, div >> 8, div & 0xFF);
}
