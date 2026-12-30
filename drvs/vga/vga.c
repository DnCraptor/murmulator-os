// VGA driver with all of modes, the hardware part is in M-OS
#include "drv.h"
#include "m-os-api-sdtfn.h"

typedef struct {
    uint32_t clock;
    uint16_t line_size;
    uint16_t hs_size;
    uint16_t image_shift;
    uint16_t image_size;
    uint16_t lines_total;
    uint16_t lines_visible;
    uint16_t vs_begin;
    uint16_t vs_end;
} timing_t;

static const timing_t timings[] = {
    { 25175000,  800,  96, 144,  640, 525, 480, 490, 491 }, //  640x480@60
    { 40000000, 1056,  88, 216,  800, 628, 592, 601, 607 }, //  800x600@60, 37 lines of the text
    { 65000000, 1344, 160, 296, 1024, 806, 768, 771, 777 }  // 1024x768@60
};

typedef struct {
    uint16_t width;
    uint16_t height;
    uint8_t bitness; // 16 - text
    uint8_t timing;
    uint8_t repeat; // lines of the screen for each line of the picture
    uint8_t small_font;
} video_mode_t;

static const video_mode_t modes[] = {
    {  53,  30, 16, 0, 1, 0 },
    {  80,  30, 16, 0, 1, 0 },
    { 100,  37, 16, 1, 1, 0 },
    { 128,  48, 16, 2, 1, 0 },
    { 256, 256,  2, 2, 3, 0 }, // BK-0010, 4 colors
    { 512, 256,  1, 2, 3, 0 }, // BK-0010, b/w
    { 320, 240,  4, 0, 2, 1 },
    { 320, 240,  8, 0, 2, 1 },
    { 640, 480,  4, 0, 1, 0 }
};
#define MODES_COUNT 9

// VHRRGGBB
static const uint8_t colors[16] = {
    0xC0, 0xC2, 0xC8, 0xCA, 0xE0, 0xE2, 0xE8, 0xEA, 0xC0, 0xC3, 0xCC, 0xCF, 0xF0, 0xF3, 0xFC, 0xFF
};
static const uint32_t bk_colors[4] = { 0xC0C0C0C0, 0xC3C3C3C3, 0xCCCCCCCC, 0xF0F0F0F0 };

static uint8_t* lines = 0;
static uint8_t* patterns[4]; // empty line, vertical sync, two lines with a picture
static uint16_t* palette = 0; // pairs of pixels for text modes: [attribute * 4 + two bits of the glyph]
static const video_mode_t* volatile cur_mode = 0;
static timing_t cur; // copy of the timing
static int32_t shift_x = 0;
static int32_t shift_y = 0;
static uint32_t bgcolor = 0xC0C0C0C0;

static void text_line(uint16_t* p, uint32_t line) {
    const uint32_t width = st->width;
    const uint32_t row = line >> 4;
    const uint32_t glyph_line = line & 15;
    const uint8_t* text = st->buffer + row * width * 2;
    const uint8_t* font = st->font_table + glyph_line;
    uint16_t* const out = p;
    for (uint32_t x = width; x--; ) {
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
    const uint32_t x = st->x;
    if (glyph_line >= 13 && row == st->y && x < width) {
        fill((uint8_t*)(out + x * 4), colors[st->cursor_color & 15] * 0x01010101u, 8);
    }
}

static void graphics_line(uint8_t* p, int32_t y) {
    const video_mode_t* const m = cur_mode;
    const uint32_t bitness = m->bitness;
    y -= shift_y;
    const bool visible = y >= 0 && y < m->height;
    if (!visible || shift_x) fill(p, bgcolor, cur.image_size);
    if (!visible) return;
    uint8_t* const out = p;
    int32_t n = (m->width * bitness) >> 3;
    const uint8_t* src = st->buffer + y * n;
    // horizontal shift by whole bytes of the buffer
    const int32_t sx = bitness == 8 ? shift_x : bitness == 4 ? shift_x >> 1 : bitness == 2 ? shift_x >> 2 : shift_x >> 3;
    if (sx > 0) {
        n -= sx;
        p += sx * (bitness < 4 ? 16 : bitness == 4 && m->repeat == 2 ? 4 : 2);
    } else {
        n += sx;
        src -= sx;
    }
    if (bitness == 8) {
        uint16_t* p16 = (uint16_t*)p;
        for (; n > 0; --n) {
            const uint32_t c = 0xC0 | *src++;
            *p16++ = c | c << 8;
        }
    } else if (bitness == 4) {
        const uint8_t* const pal = colors;
        if (m->repeat == 1) {
            uint16_t* p16 = (uint16_t*)p;
            for (; n > 0; --n) {
                const uint32_t c = *src++;
                *p16++ = pal[c & 15] | pal[c >> 4] << 8;
            }
        } else {
            for (; n > 0; --n) {
                const uint32_t c = *src++;
                const uint32_t c0 = pal[c & 15];
                *p++ = c0;
                *p++ = c0;
                const uint32_t c1 = pal[c >> 4];
                *p++ = c1;
                *p++ = c1;
            }
        }
    } else if (bitness == 2) {
        uint32_t* p32 = (uint32_t*)p;
        for (; n > 0; --n) {
            const uint32_t c = *src++;
            *p32++ = bk_colors[c & 3];
            *p32++ = bk_colors[(c >> 2) & 3];
            *p32++ = bk_colors[(c >> 4) & 3];
            *p32++ = bk_colors[c >> 6];
        }
        return; // there is no cursor
    } else {
        uint16_t* p16 = (uint16_t*)p;
        for (; n > 0; --n) {
            uint32_t c = *src++;
            for (uint32_t i = 8; i--; c >>= 1) {
                *p16++ = c & 1 ? 0xFFFF : 0xC0C0;
            }
        }
    }
    const uint32_t fw = st->font_width;
    const uint32_t fh = st->font_height;
    const uint32_t glyph_line = y - st->y * fh;
    const uint32_t x = st->x * fw;
    if (!sx && glyph_line < fh && glyph_line + (bitness == 1 ? 1 : 2) >= fh && x + fw <= m->width) {
        const uint32_t c = bitness == 1 ? 0xFF : colors[st->cursor_color & 15];
        const uint32_t scale = m->repeat == 1 ? 1 : 2;
        fill(out + x * scale, c * 0x01010101u, fw * scale);
    }
}

// It is called from an interrupt on core#1 for each of lines
static uint8_t* line_handler(void) {
    static uint32_t line = 0;
    static uint32_t y = 0;
    static uint32_t repeat = 0; // rest of lines with the same picture
    static uint32_t buf = 2;
    if (++line >= cur.lines_total) {
        line = 0;
        y = 0;
        repeat = 0;
    }
    if (line >= cur.lines_visible) {
        return (uint8_t*)&patterns[line >= cur.vs_begin && line <= cur.vs_end];
    }
    if (repeat) {
        --repeat;
        return (uint8_t*)&patterns[buf];
    }
    if (!st->buffer) return (uint8_t*)&patterns[0];
    buf ^= 1;
    repeat = cur_mode->repeat - 1;
    uint8_t* const p = patterns[buf] + cur.image_shift;
    if (palette) {
        text_line((uint16_t*)p, line);
    } else {
        graphics_line(p, y++);
    }
    return (uint8_t*)&patterns[buf];
}

static void free_lines(void) {
    free(lines);
    lines = 0;
    free(palette);
    palette = 0;
}

static void vga_cleanup(void) { // the handler is already turned off by M-OS
    cur_mode = 0;
    base.cleanup();
    free_lines();
}

static bool vga_set_mode(int mode) {
    if (mode < 0 || mode >= MODES_COUNT) return false;
    if (cur_mode && st->buffer && st->mode == mode) return true;
    const video_mode_t* const m = &modes[mode];
    const timing_t* const t = &timings[m->timing];
    const bool text = m->bitness == 16;
    if (xPortGetFreeHeapSize() < 8192 + 1024) return false;
    uint8_t* const new_lines = (uint8_t*)malloc(t->line_size * 4);
    uint16_t* const new_palette = text ? (uint16_t*)malloc(256 * 4 * sizeof(uint16_t)) : 0;
    set_vga_dma_handler_impl(0);
    wait_us(200);
    if (!new_lines || (text && !new_palette) || !set_screen(m->width, m->height, m->bitness)) {
        free(new_lines);
        free(new_palette);
        if (cur_mode) set_vga_dma_handler_impl(line_handler);
        return false;
    }
    if (m->small_font) {
        base.set_font(6, 8);
    } else {
        base.set_font(8, 16);
    }
    st->mode = mode;
    uint8_t* const old_lines = lines;
    uint16_t* const old_palette = palette;
    lines = new_lines;
    palette = new_palette;
    cur_mode = m;
    cur = *t;
    for (uint32_t i = 0; i < 4; ++i) {
        uint8_t* const line = new_lines + i * cur.line_size;
        patterns[i] = line;
        const uint8_t v_sync = i == 1 ? 0x80 : 0;
        memset(line, 0xC0 ^ v_sync, cur.line_size);
        memset(line, 0x80 ^ v_sync, cur.hs_size);
    }
    if (text) {
        for (uint32_t i = 0; i < 256 * 4; ++i) {
            const uint32_t fg = colors[(i >> 2) & 15];
            const uint32_t bg = colors[i >> 6];
            new_palette[i] = (i & 1 ? fg : bg) | (i & 2 ? fg : bg) << 8;
        }
    }
    set_graphics_clkdiv(cur.clock, cur.line_size);
    set_vga_dma_handler_impl(line_handler);
    vga_dma_channel_set_read_addr(&patterns[0]);
    wait_us(100); // the old line may be still in use
    free(old_lines);
    free(old_palette);
    return true;
}

static bool vga_is_mode_text(int mode) {
    return mode < 4;
}
static int vga_get_default_mode(void) {
    return 2;
}
static void vga_set_offsets(const int x, const int y) {
    shift_x = x;
    shift_y = y;
}
static void vga_set_bgcolor(const uint32_t color888) {
    const uint32_t c = 0xC0 | (color888 >> 18 & 0x30) | (color888 >> 12 & 0x0C) | (color888 >> 6 & 3);
    bgcolor = c * 0x01010101u;
}

static void init_table(void) {
    drv.cleanup = vga_cleanup;
    drv.set_mode = vga_set_mode;
    drv.is_mode_text = vga_is_mode_text;
    drv.get_default_mode = vga_get_default_mode;
    drv.set_offsets = vga_set_offsets;
    drv.set_bgcolor = vga_set_bgcolor;
}

int main(void) {
    return install(VGA_DRV);
}
