#pragma once
// Internal part of the video outputs: common code of HDMI, RGB and VGA
#include <stdbool.h>
#include <stdint.h>
#include <hardware/dma.h>
#include <hardware/pio.h>
#include "graphics.h"

#define PIO_VIDEO pio0
#define VIDEO_DMA_IRQ DMA_IRQ_0 // it is always enabled on core#1 (see render_core), channels are enabled by the drivers

extern volatile video_renderer_fn video_renderer; // 0 - there is no picture
extern const uint32_t video_text_colors[16]; // R8G8B8
extern uint8_t video_bgcolor; // index in the palette

bool video_text_renderer(uint8_t* out, uint32_t y);
void video_fill(uint8_t* p, uint8_t v, uint32_t n);
void video_pio_set_x(int sm, uint32_t v);
void video_dma_setup(uint ch, uint chain_to, enum dma_channel_transfer_size size, bool inc, uint dreq,
    volatile void* to, const volatile void* from, uint n);
/// stops the channels, releases them and handler of the interrupt
void video_dma_stop(uint32_t mask, void (*irq_handler)(void));

bool vga_text_start(void); // text mode 80x30 of the built-in driver
void vga_text_stop(void);
void vga_stop(void);

bool hdmi_start(void);
void hdmi_stop(void);
void hdmi_reclock(void);
void hdmi_set_palette(uint8_t i, uint32_t color888);

bool tv_start(bool composite); // RGB or software composite
void tv_stop(void);
void tv_reclock(void);
