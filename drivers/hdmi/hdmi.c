#include <hardware/clocks.h>
#include <hardware/irq.h>
#include <hardware/structs/bus_ctrl.h>
#include "FreeRTOS.h"
#include "task.h"
#include "video.h"

#ifndef HDMI_BASE_PIN
#define HDMI_BASE_PIN (6)
#endif

#define HDMI_PIN_invert_diffpairs (1)
#define HDMI_PIN_RGB_notBGR (1)
#define beginHDMI_PIN_data (HDMI_BASE_PIN+2)
#define beginHDMI_PIN_clk (HDMI_BASE_PIN)

#define LINE_SIZE 400
#define IMAGE_SHIFT 72

//PIO параметры
static uint offs_prg0 = 0;
static uint offs_prg1 = 0;

//SM
static int SM_video = -1;
static int SM_conv = -1;

//DMA каналы
//каналы работы с первичным графическим буфером
static int dma_chan_ctrl;
static int dma_chan;
//каналы работы с конвертацией палитры
static int dma_chan_pal_conv_ctrl;
static int dma_chan_pal_conv;

//ДМА палитра для конвертации (выровнена на 4096), в хвосте этой памяти - две строки
#define CONV_COLOR_SIZE (4096 + 2 * LINE_SIZE)
static uint64_t* conv_color = 0;
static void* conv_color_mem = 0;
static uint8_t* __scratch_y("hdmi_driver_data") dma_lines[2];

#define BASE_HDMI_CTRL_INX (240)

//программа конвертации адреса
static const uint16_t pio_program_instructions_conv_HDMI[] = {
    //         //     .wrap_target
    0x80a0, //  0: pull   block
    0x40e8, //  1: in     osr, 8
    0x4034, //  2: in     x, 20
    0x8020, //  3: push   block
    //     .wrap
};

static const struct pio_program pio_program_conv_addr_HDMI = {
    .instructions = pio_program_instructions_conv_HDMI,
    .length = 4,
    .origin = -1,
};

//программа видеовывода
static const uint16_t instructions_PIO_HDMI[] = {
    0x7006, //  0: out    pins, 6         side 2
    0x7006, //  1: out    pins, 6         side 2
    0x7006, //  2: out    pins, 6         side 2
    0x7006, //  3: out    pins, 6         side 2
    0x7006, //  4: out    pins, 6         side 2
    0x6806, //  5: out    pins, 6         side 1
    0x6806, //  6: out    pins, 6         side 1
    0x6806, //  7: out    pins, 6         side 1
    0x6806, //  8: out    pins, 6         side 1
    0x6806, //  9: out    pins, 6         side 1
};

static const struct pio_program program_PIO_HDMI = {
    .instructions = instructions_PIO_HDMI,
    .length = 10,
    .origin = -1,
};

static uint64_t get_ser_diff_data(const uint16_t dataR, const uint16_t dataG, const uint16_t dataB) {
    uint64_t out64 = 0;
    for (int i = 0; i < 10; i++) {
        out64 <<= 6;
        if (i == 5) out64 <<= 2;
        uint8_t bR = (dataR >> (9 - i)) & 1;
        uint8_t bG = (dataG >> (9 - i)) & 1;
        uint8_t bB = (dataB >> (9 - i)) & 1;

        bR |= (bR ^ 1) << 1;
        bG |= (bG ^ 1) << 1;
        bB |= (bB ^ 1) << 1;

        if (HDMI_PIN_invert_diffpairs) {
            bR ^= 0b11;
            bG ^= 0b11;
            bB ^= 0b11;
        }
        uint8_t d6;
#ifdef PICO_PC
        // Olimex RP2040-PICO-PC: TMDS0/1/2 are on GP14/18/16, so the pairs are B, R, G
        d6 = (bG << 4) | (bR << 2) | (bB << 0);
#else
        if (HDMI_PIN_RGB_notBGR) {
            d6 = (bR << 4) | (bG << 2) | (bB << 0);
        }
        else {
            d6 = (bB << 4) | (bG << 2) | (bR << 0);
        }
#endif

        out64 |= d6;
    }
    return out64;
}

//конвертор TMDS
static uint tmds_encoder(const uint8_t d8) {
    int s1 = 0;
    for (int i = 0; i < 8; i++) s1 += (d8 & (1 << i)) ? 1 : 0;
    bool is_xnor = false;
    if ((s1 > 4) || ((s1 == 4) && ((d8 & 1) == 0))) is_xnor = true;
    uint16_t d_out = d8 & 1;
    uint16_t qi = d_out;
    for (int i = 1; i < 8; i++) {
        d_out |= ((qi << 1) ^ (d8 & (1 << i))) ^ (is_xnor << i);
        qi = d_out & (1 << i);
    }

    if (is_xnor) d_out |= 1 << 9;
    else d_out |= 1 << 8;

    return d_out;
}

static void __scratch_y("hdmi_driver") dma_handler_HDMI(void) {
    static uint32_t inx_buf_dma = 0;
    static uint32_t line = 0;

    dma_hw->ints0 = 1u << dma_chan_ctrl;
    dma_channel_set_read_addr(dma_chan_ctrl, &dma_lines[inx_buf_dma & 1], false);

    if (++line >= 525) line = 0;
    if ((line & 1) == 0) return;

    uint8_t* const buf = dma_lines[++inx_buf_dma & 1];
    //для выравнивания синхры
    // --|_|---|_|---|_|----
    //---|___________|-----
    const uint32_t ctrl = line == 491 ? BASE_HDMI_CTRL_INX + 2 : BASE_HDMI_CTRL_INX; //кадровый синхроимпульс
    video_fill(buf, ctrl + 1, 48);
    const video_renderer_fn renderer = video_renderer;
    if (line < 480 && renderer && renderer(buf + IMAGE_SHIFT, line >> 1)) {
        video_fill(buf + 48, ctrl, IMAGE_SHIFT - 48);
        video_fill(buf + IMAGE_SHIFT + 320, ctrl, LINE_SIZE - IMAGE_SHIFT - 320);
    } else {
        video_fill(buf + 48, ctrl, LINE_SIZE - 48);
    }
}

void hdmi_set_palette(uint8_t i, uint32_t color888) {
    if (!conv_color || (i >= BASE_HDMI_CTRL_INX && i != 255)) return; //не записываем "служебные" цвета
    const uint8_t R = (color888 >> 16) & 0xff;
    const uint8_t G = (color888 >> 8) & 0xff;
    const uint8_t B = (color888 >> 0) & 0xff;
    const uint64_t v = get_ser_diff_data(tmds_encoder(R), tmds_encoder(G), tmds_encoder(B));
    conv_color[i * 2] = v;
    conv_color[i * 2 + 1] = v ^ 0x0003ffffffffffffl;
}

// The table should be aligned by 4096. The gap before it is returned to the heap, if it is possible
static bool alloc_conv_color(void) {
    uint8_t* p = (uint8_t*)pvPortMalloc(CONV_COLOR_SIZE + 4096 + 16);
    if (!p) return false;
    uint32_t gap = -(uint32_t)p & 4095;
    if (gap && gap < 16) gap += 4096; // there is no such small block in the heap
    conv_color = (uint64_t*)(p + gap);
    vPortFree(p);
    void** fillers = 0;
    for (int i = 0; gap && i < 16; ++i) { // smaller free blocks may be used before the required one
        void** filler = (void**)pvPortMalloc(gap - 8 /* header of the next block */);
        if (!filler) break;
        *filler = fillers;
        fillers = filler;
        if ((uint8_t*)filler == p) break;
    }
    conv_color_mem = pvPortMalloc(CONV_COLOR_SIZE);
    while (fillers) {
        void** next = (void**)*fillers;
        vPortFree(fillers);
        fillers = next;
    }
    if (conv_color_mem == conv_color) return true;
    vPortFree(conv_color_mem); // the blocks were taken from another place
    p = (uint8_t*)pvPortMalloc(CONV_COLOR_SIZE + 4095);
    conv_color_mem = p;
    conv_color = (uint64_t*)(((uint32_t)p + 4095) & ~4095);
    return p != 0;
}

//выделение и настройка общих ресурсов - 4 DMA канала, PIO программ и 2 SM
bool hdmi_start(void) {
    if (!alloc_conv_color()) {
        conv_color = 0;
        return false;
    }
    SM_video = pio_claim_unused_sm(PIO_VIDEO, true);
    SM_conv = pio_claim_unused_sm(PIO_VIDEO, true);
    dma_chan_ctrl = dma_claim_unused_channel(true);
    dma_chan = dma_claim_unused_channel(true);
    dma_chan_pal_conv_ctrl = dma_claim_unused_channel(true);
    dma_chan_pal_conv = dma_claim_unused_channel(true);

    offs_prg1 = pio_add_program(PIO_VIDEO, &pio_program_conv_addr_HDMI);
    offs_prg0 = pio_add_program(PIO_VIDEO, &program_PIO_HDMI);
    video_pio_set_x(SM_conv, (uint32_t)conv_color >> 12);

    //255 - цвет фона
    for (int i = 0; i < 256; ++i) hdmi_set_palette(i, 0);
    for (int i = 0; i < 16; ++i) hdmi_set_palette(200 + i, video_text_colors[i]);
    video_bgcolor = 255;

    //240-243 служебные данные(синхра) напрямую вносим в массив -конвертер
    static const uint16_t sync[] = { 0b1010101011, 0b0101010100, 0b0010101011, 0b1101010100 };
    for (int i = 0; i < 4; ++i) {
        const uint64_t v = get_ser_diff_data(sync[3], sync[3], sync[i]);
        conv_color[2 * (BASE_HDMI_CTRL_INX + i)] = v;
        conv_color[2 * (BASE_HDMI_CTRL_INX + i) + 1] = v;
    }

    //настройка PIO SM для конвертации
    pio_sm_config c_c = pio_get_default_sm_config();
    sm_config_set_wrap(&c_c, offs_prg1, offs_prg1 + (pio_program_conv_addr_HDMI.length - 1));
    sm_config_set_in_shift(&c_c, true, false, 32);
    pio_sm_init(PIO_VIDEO, SM_conv, offs_prg1, &c_c);
    pio_sm_set_enabled(PIO_VIDEO, SM_conv, true);

    //настройка PIO SM для вывода данных
    c_c = pio_get_default_sm_config();
    sm_config_set_wrap(&c_c, offs_prg0, offs_prg0 + (program_PIO_HDMI.length - 1));
    sm_config_set_sideset_pins(&c_c, beginHDMI_PIN_clk);
    sm_config_set_sideset(&c_c, 2, false, false);
    for (int i = 0; i < 8; i++) { // 2 - clk, 6 - data
        pio_gpio_init(PIO_VIDEO, HDMI_BASE_PIN + i);
        gpio_set_drive_strength(HDMI_BASE_PIN + i, GPIO_DRIVE_STRENGTH_12MA);
        gpio_set_slew_rate(HDMI_BASE_PIN + i, GPIO_SLEW_RATE_FAST);
    }
    pio_sm_set_pins_with_mask(PIO_VIDEO, SM_video, 3u << beginHDMI_PIN_clk, 3u << beginHDMI_PIN_clk);
    pio_sm_set_pindirs_with_mask(PIO_VIDEO, SM_video, 3u << beginHDMI_PIN_clk, 3u << beginHDMI_PIN_clk);
    pio_sm_set_consecutive_pindirs(PIO_VIDEO, SM_video, beginHDMI_PIN_data, 6, true);
    sm_config_set_out_pins(&c_c, beginHDMI_PIN_data, 6);
    sm_config_set_out_shift(&c_c, true, true, 30);
    sm_config_set_fifo_join(&c_c, PIO_FIFO_JOIN_TX);
    pio_sm_init(PIO_VIDEO, SM_video, offs_prg0, &c_c);
    hdmi_reclock();
    pio_sm_set_enabled(PIO_VIDEO, SM_video, true);

    //настройки DMA
    for (int i = 0; i < 2; ++i) {
        dma_lines[i] = (uint8_t*)conv_color + 4096 + i * LINE_SIZE;
        video_fill(dma_lines[i], BASE_HDMI_CTRL_INX, LINE_SIZE);
    }
    //основной рабочий канал
    video_dma_setup(dma_chan, dma_chan_ctrl, DMA_SIZE_8, true, pio_get_dreq(PIO_VIDEO, SM_conv, true),
        &PIO_VIDEO->txf[SM_conv], dma_lines[0], LINE_SIZE);
    //контрольный канал для основного
    video_dma_setup(dma_chan_ctrl, dma_chan, DMA_SIZE_32, false, DREQ_FORCE,
        &dma_hw->ch[dma_chan].read_addr, &dma_lines[0], 1);
    //канал - конвертер палитры
    video_dma_setup(dma_chan_pal_conv, dma_chan_pal_conv_ctrl, DMA_SIZE_32, true, pio_get_dreq(PIO_VIDEO, SM_video, true),
        &PIO_VIDEO->txf[SM_video], conv_color, 4);
    //канал управления конвертером палитры
    video_dma_setup(dma_chan_pal_conv_ctrl, dma_chan_pal_conv, DMA_SIZE_32, false, pio_get_dreq(PIO_VIDEO, SM_conv, false),
        &dma_hw->ch[dma_chan_pal_conv].read_addr, &PIO_VIDEO->rxf[SM_conv], 1);
    dma_start_channel_mask(1u << dma_chan_pal_conv_ctrl);

    // 6 transfers for each pair of pixels should be in time, whatever the cores do
    bus_ctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_R_BITS | BUSCTRL_BUS_PRIORITY_DMA_W_BITS;

    //стартуем прерывание и канал
    irq_set_exclusive_handler(VIDEO_DMA_IRQ, dma_handler_HDMI);
    dma_channel_acknowledge_irq0(dma_chan_ctrl);
    dma_channel_set_irq0_enabled(dma_chan_ctrl, true);
    dma_start_channel_mask(1u << dma_chan_ctrl);
    return true;
}

void hdmi_stop(void) {
    if (!conv_color) return; // it was not started
    video_dma_stop((1u << dma_chan_ctrl) | (1u << dma_chan) | (1u << dma_chan_pal_conv_ctrl) | (1u << dma_chan_pal_conv),
        dma_handler_HDMI);
    bus_ctrl_hw->priority = 0;
    pio_set_sm_mask_enabled(PIO_VIDEO, (1u << SM_video) | (1u << SM_conv), false);
    pio_remove_program(PIO_VIDEO, &pio_program_conv_addr_HDMI, offs_prg1);
    pio_remove_program(PIO_VIDEO, &program_PIO_HDMI, offs_prg0);
    pio_sm_unclaim(PIO_VIDEO, SM_video);
    pio_sm_unclaim(PIO_VIDEO, SM_conv);
    SM_video = -1;
    conv_color = 0;
    vPortFree(conv_color_mem);
}

// 252 Mbit/s per lane. PIO is not able to work faster than CPU: the picture is just slower below 252 MHz
void hdmi_reclock(void) {
    if (SM_video < 0) return;
    uint32_t div = clock_get_hz(clk_sys) / (252000000 / 256); // 8 bits of the fraction
    if (div < 256) div = 256;
    pio_sm_set_clkdiv_int_frac(PIO_VIDEO, SM_video, div >> 8, div & 0xFF);
}
