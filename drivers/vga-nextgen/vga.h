#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define PIO_VGA (pio0)
#ifndef VGA_BASE_PIN
#define VGA_BASE_PIN (6)
#endif
#define VGA_DMA_IRQ (DMA_IRQ_0)

#define RGB888(r, g, b) ((r<<16) | (g << 8 ) | b )

// Hardware
void vga_init(void);
typedef uint8_t* (*dma_handler_impl_fn)(void);
void set_vga_dma_handler_impl(dma_handler_impl_fn impl);
void set_vga_clkdiv(uint32_t pixel_clock, uint32_t line_size);
void vga_reclock(void);
void vga_dma_channel_set_read_addr(const volatile void* addr);
