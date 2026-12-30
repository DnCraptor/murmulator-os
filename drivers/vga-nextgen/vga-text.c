// Text mode of the built-in VGA driver: 80x30, characters are 8x16, 640x480@60
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "video.h"

#define LINE_SIZE 800
#define HS_SIZE 96
#define IMAGE_SHIFT 144
#define LINES_TOTAL 525
#define LINES_VISIBLE 480
#define VS_BEGIN 490
#define VS_END 491
#define COLS 80

static uint8_t* lines_data = 0;
static uint32_t* lines_pattern[4]; // empty line, vertical sync, two lines with a picture
static uint16_t* palette = 0; // pairs of pixels: [attribute * 4 + two bits of the glyph]
static graphics_state_t* state;

static uint8_t* __time_critical_func(vga_text_handler)(void) {
    static uint32_t screen_line = 0;
    if (++screen_line >= LINES_TOTAL) screen_line = 0;
    if (screen_line >= LINES_VISIBLE) {
        return (uint8_t*)&lines_pattern[screen_line >= VS_BEGIN && screen_line <= VS_END];
    }
    const uint8_t* text = state->buffer;
    if (!text) {
        return (uint8_t*)&lines_pattern[0];
    }
    const uint32_t row = screen_line >> 4;
    const uint32_t glyph_line = screen_line & 15;
    text += row * (COLS * 2);
    const uint8_t* font = state->font_table + glyph_line;
    uint32_t** res = &lines_pattern[2 + (screen_line & 1)];
    uint16_t* const out = (uint16_t*)((uint8_t*)*res + IMAGE_SHIFT);
    uint16_t* p = out;
    for (uint32_t x = COLS; x--; ) {
        uint32_t glyph = font[*text++ << 4];
        const uint16_t* color = palette + 4 * *text++;
        *p++ = color[glyph & 3];
        glyph >>= 2;
        *p++ = color[glyph & 3];
        glyph >>= 2;
        *p++ = color[glyph & 3];
        glyph >>= 2;
        *p++ = color[glyph];
    }
    const uint32_t x = state->x;
    if (glyph_line >= 13 && row == state->y && x < COLS) {
        const uint16_t c = palette[4 * (state->cursor_color & 15) + 3];
        p = out + x * 4;
        *p++ = c;
        *p++ = c;
        *p++ = c;
        *p = c;
    }
    return (uint8_t*)res;
}

void vga_text_stop(void) {
    vPortFree(lines_data);
    lines_data = 0;
    vPortFree(palette);
    palette = 0;
}

bool vga_text_start(void) {
    state = get_graphics_state();
    lines_data = (uint8_t*)pvPortMalloc(LINE_SIZE * 4);
    palette = (uint16_t*)pvPortMalloc(256 * 4 * sizeof(uint16_t));
    if (!lines_data || !palette) {
        vga_text_stop();
        return false;
    }
    for (int i = 0; i < 4; ++i) {
        uint8_t* line = lines_data + i * LINE_SIZE;
        lines_pattern[i] = (uint32_t*)line;
        const uint8_t v_sync = i == 1 ? 0x80 : 0;
        memset(line, 0xC0 ^ v_sync, LINE_SIZE);
        memset(line, 0x80 ^ v_sync, HS_SIZE);
    }
    uint8_t colors[16]; // VHRRGGBB
    for (int i = 0; i < 16; ++i) {
        const uint8_t c = i >> 3 ? 3 : 2;
        colors[i] = 0xC0 | (i & 4 ? c << 4 : 0) | (i & 2 ? c << 2 : 0) | (i & 1 ? c : 0);
    }
    for (int i = 0; i < 256 * 4; ++i) {
        const uint8_t fg = colors[(i >> 2) & 15];
        const uint8_t bg = colors[i >> 6];
        palette[i] = (i & 1 ? fg : bg) | (i & 2 ? fg : bg) << 8;
    }
    set_vga_clkdiv(25175000, LINE_SIZE);
    set_vga_dma_handler_impl(vga_text_handler);
    vga_dma_channel_set_read_addr(&lines_pattern[0]);
    return true;
}
