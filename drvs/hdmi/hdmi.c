// HDMI, RGB (RGB_OUTPUT) and software composite TV (SOFTTV_OUTPUT) drivers with all of modes, the hardware part is in M-OS
#include "drv.h"
#include "m-os-api-sdtfn.h"

#if defined(RGB_OUTPUT) || defined(SOFTTV_OUTPUT)
#ifdef RGB_OUTPUT
#define OUTPUT RGB_DRV
#else
#define OUTPUT SOFTTV_DRV
#endif
#define GRAPHICS_MODE 1 // 320x240, 8 bits
#define BITNESS 8
#define MODES_COUNT 2
#define BACKGROUND 200
#else
#define OUTPUT HDMI_DRV
#define TEXT_80x30 1
#define GRAPHICS_MODE 2 // 320x240, 4 bits
#define BITNESS 4
#define MODES_COUNT 3
#define BACKGROUND 255
#endif

static bool started = false;
static int32_t shift_x = 0;
static int32_t shift_y = 0;

#ifdef TEXT_80x30
// 80x30, characters are 4x8: the left part of 6x8 font
static bool text_renderer(uint8_t* out, uint32_t y) {
    const uint8_t* text = st->buffer;
    if (!text) return false;
    text += (y >> 3) * (80 * 2);
    const uint8_t* const font = st->font_table + (y & 7);
    uint8_t* p = out;
    for (uint32_t x = 80; x--; ) {
        const uint32_t glyph = font[*text++ << 3];
        const uint32_t color = *text++;
        const uint32_t fg = 200 + (color & 15);
        const uint32_t bg = 200 + (color >> 4);
        *p++ = glyph & 1 ? fg : bg;
        *p++ = glyph & 2 ? fg : bg;
        *p++ = glyph & 4 ? fg : bg;
        *p++ = glyph & 8 ? fg : bg;
    }
    const uint32_t x = st->x;
    if (y == (st->y << 3) + 7 && x < 80) {
        fill(out + x * 4, (200 + (st->cursor_color & 15)) * 0x01010101u, 4);
    }
    return true;
}
#endif

static bool graphics_renderer(uint8_t* out, uint32_t line) {
    const uint8_t* src = st->buffer;
    if (!src) return false;
    const int32_t y = line - shift_y;
    const bool visible = y >= 0 && y < 240;
    if (!visible || shift_x) fill(out, BACKGROUND * 0x01010101u, 320);
    if (!visible) return true;
    uint8_t* p = out;
#if BITNESS == 8
    const int32_t sx = shift_x;
    int32_t n = 320;
    src += y * 320;
#else
    const int32_t sx = shift_x >> 1; // whole bytes only
    int32_t n = 160;
    src += y * 160;
#endif
    if (sx > 0) {
        n -= sx;
        p += sx * (8 / BITNESS);
    } else {
        n += sx;
        src -= sx;
    }
    for (; n > 0; --n) {
        const uint32_t c = *src++;
#if BITNESS == 8
        *p++ = c < 240 ? c : 0;
#else
        *p++ = 200 + (c & 15);
        *p++ = 200 + (c >> 4);
#endif
    }
#if BITNESS == 4
    const uint32_t fw = st->font_width;
    const uint32_t fh = st->font_height;
    const uint32_t glyph_line = y - st->y * fh;
    const uint32_t x = st->x * fw;
    if (!sx && glyph_line < fh && glyph_line + 2 >= fh && x + fw <= 320) {
        fill(out + x, (200 + (st->cursor_color & 15)) * 0x01010101u, fw);
    }
#endif
    return true;
}

static bool blank_renderer(uint8_t* out, uint32_t line) {
    return false;
}

static void drv_cleanup(void) { // the renderer is already turned off by M-OS
    started = false;
    base.cleanup();
}

static bool drv_set_mode(int mode) {
    if (mode < 0 || mode >= MODES_COUNT) return false;
    if (started && st->buffer && st->mode == mode) return true;
    const video_renderer_fn old = started ? (st->mode == GRAPHICS_MODE ? graphics_renderer :
#ifdef TEXT_80x30
        st->mode == TEXT_80x30 ? text_renderer :
#endif
        0) : blank_renderer;
    set_video_renderer(blank_renderer);
    wait_us(200);
    if (!(mode == GRAPHICS_MODE ? set_screen(320, 240, BITNESS) :
#ifdef TEXT_80x30
        mode == TEXT_80x30 ? set_screen(80, 30, 16) :
#endif
        set_screen(53, 30, 16))
    ) {
        set_video_renderer(old);
        return false;
    }
    st->mode = mode;
    started = true;
    base.set_font(6, 8);
    set_video_renderer(mode == GRAPHICS_MODE ? graphics_renderer :
#ifdef TEXT_80x30
        mode == TEXT_80x30 ? text_renderer :
#endif
        0);
    return true;
}

static bool drv_is_mode_text(int mode) {
    return mode < GRAPHICS_MODE;
}
static int drv_get_default_mode(void) {
    return 0;
}
static void drv_set_offsets(const int x, const int y) {
    shift_x = x;
    shift_y = y;
}

static void init_table(void) {
    drv.cleanup = drv_cleanup;
    drv.set_mode = drv_set_mode;
    drv.is_mode_text = drv_is_mode_text;
    drv.get_default_mode = drv_get_default_mode;
    drv.set_offsets = drv_set_offsets;
}

int main(void) {
    return install(OUTPUT);
}
