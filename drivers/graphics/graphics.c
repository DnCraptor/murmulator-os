#include "graphics.h"
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include <stdarg.h>
#include <pico/stdlib.h>
#include "video.h"
#include "font6x8.h"
#include "fnt8x16.h"

#ifndef logMsg
   
#ifdef DEBUG_VGA
char vga_dbg_msg[1024] = { 0 };
#define DBG_PRINT(...) { sprintf(vga_dbg_msg + strlen(vga_dbg_msg), __VA_ARGS__); }
#else
#define DBG_PRINT(...)
#endif

#endif

static graphics_state_t __scratch_y("_driver_text") state = {
    .font_table = font_8x16,
    .bitness = 16,
    .font_width = 8,
    .font_height = 16,
    .color = 7,
    .cursor_color = 7
};
#define cur_x state.x
#define cur_y state.y
#define font_table state.font_table
#define font_width state.font_width
#define font_height state.font_height
#define con_color state.color
#define con_bgcolor state.bgcolor

static graphics_driver_t* volatile graphics_driver = 0;
static int builtin_type; // video output of the built-in driver
static int video_type = NO_DRV; // the current one
static vv_fn driver_reclock = 0;

graphics_state_t* get_graphics_state(void) {
    return &state;
}

int graphics_get_default_mode(void) {
    if (graphics_driver != 0  && graphics_driver->get_default_mode) {
        return graphics_driver->get_default_mode();
    }
    return 0;
}

uint8_t* graphics_get_font_table(void) {
    if (graphics_driver != 0  && graphics_driver->get_font_table) {
        return graphics_driver->get_font_table();
    }
    return 0;
}
uint8_t graphics_get_font_width(void) {
    if (graphics_driver != 0  && graphics_driver->get_font_width) {
        return graphics_driver->get_font_width();
    }
    return 0;
}
uint8_t graphics_get_font_height(void) {
    if (graphics_driver != 0  && graphics_driver->get_font_height) {
        return graphics_driver->get_font_height();
    }
    return 0;
}
bool graphics_set_font(uint8_t w, uint8_t h) {
    if (graphics_driver != 0  && graphics_driver->set_font) {
        return graphics_driver->set_font(w, h);
    }
    return false;
}
bool graphics_set_ext_font(uint8_t* t, uint8_t w, uint8_t h) {
    if (graphics_driver != 0  && graphics_driver->set_ext_font) {
        return graphics_driver->set_ext_font(t, w, h);
    }
    return false;
}


void set_cursor_color(uint8_t color) {
    if(graphics_driver && graphics_driver->set_cursor_color) {
        return graphics_driver->set_cursor_color(color);
    }
}

bool is_buffer_text(void) { // TODO: separate calls by supported or not
    if(graphics_driver && graphics_driver->is_text) {
        return graphics_driver->is_text();
    }
    return true;
}

uint32_t get_console_width() {
    if(graphics_driver && graphics_driver->console_width) {
        return graphics_driver->console_width();
    }
    return 0;
}
uint32_t get_console_height() {
    if(graphics_driver && graphics_driver->console_height) {
        return graphics_driver->console_height();
    }
    return 0;
}
uint32_t get_screen_width() {
    if(graphics_driver && graphics_driver->screen_width) {
        return graphics_driver->screen_width();
    }
    return 0;
}
uint32_t get_screen_height() {
    if(graphics_driver && graphics_driver->screen_height) {
        return graphics_driver->screen_height();
    }
    return 0;
}
uint8_t* get_buffer() {
    if(graphics_driver && graphics_driver->buffer) {
        return graphics_driver->buffer();
    }
    return 0;
}
void graphics_set_buffer(uint8_t* buffer) {
    if(graphics_driver && graphics_driver->set_buffer) {
        graphics_driver->set_buffer(buffer);
    }
}

void clrScr(const uint8_t color) {
    if(graphics_driver && graphics_driver->cls) {
        graphics_driver->cls(color);
    }
}

void draw_text(const char* string, int x, int y, uint8_t color, uint8_t bgcolor) {
    if(graphics_driver && graphics_driver->draw_text) {
        graphics_driver->draw_text(string, x, y, color, bgcolor);
    }
}

void draw_window(const char* title, uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    char line[width + 1];
    memset(line, 0, sizeof line);
    width--;
    height--;
    // Рисуем рамки
    memset(line, 0xCD, width); // ═══
    line[0] = 0xC9; // ╔
    line[width] = 0xBB; // ╗
    draw_text(line, x, y, 11, 1);
    line[0] = 0xC8; // ╚
    line[width] = 0xBC; //  ╝
    draw_text(line, x, height + y, 11, 1);
    memset(line, ' ', width);
    line[0] = line[width] = 0xBA;
    for (int i = 1; i < height; i++) {
        draw_text(line, x, y + i, 11, 1);
    }
    snprintf(line, width - 1, " %s ", title);
    draw_text(line, x + (width - strlen(line)) / 2, y, 14, 3);
}

void __putc(char c) {
    cmd_ctx_t* ctx = get_cmd_ctx();
    if (ctx && ctx->std_out) {
        UINT bw;
        f_write(ctx->std_out, &c, 1, &bw);
    } else {
        char t[2] = { c, 0 };
        gouta(t);
    }
}

void goutf(const char *__restrict str, ...) {
    FIL* f = get_stdout();
    va_list ap;
//#if DEBUG_HEAP_SIZE
    char buf[256];
//#else
//    char* buf = (char*)pvPortMalloc(512);
//#endif
    va_start(ap, str);
    vsnprintf(buf, 256, str, ap); // TODO: optimise (skip)
    va_end(ap);
    if (!f) {
        gouta(buf);
    } else {
        UINT bw;
        f_write(f, buf, strlen(buf), &bw); // TODO: error handling
    }
//#if !DEBUG_HEAP_SIZE
//    vPortFree(buf);
//#endif
}

void fgoutf(FIL *f, const char *__restrict str, ...) {
//    char* buf = (char*)pvPortMalloc(512);
    char buf[512];
    va_list ap;
    va_start(ap, str);
    vsnprintf(buf, 512, str, ap); // TODO: optimise (skip)
    va_end(ap);
    if (!f) {
        gouta(buf);
    } else {
        UINT bw;
        f_write(f, buf, strlen(buf), &bw); // TODO: error handling
    }
//    vPortFree(buf);
}

graphics_driver_t* get_graphics_driver() {
    DBG_PRINT("get_graphics_driver %ph\n", graphics_driver);
    return graphics_driver;
}

bool graphics_set_mode(int mode) {
    if(graphics_driver && graphics_driver->set_mode) {
        return graphics_driver->set_mode(mode);
    }
    return false;
}
bool graphics_is_mode_text(int mode) {
    if(graphics_driver && graphics_driver->is_mode_text) {
        return graphics_driver->is_mode_text(mode);
    }
    return false;
}

int graphics_get_mode(void) {
    if(graphics_driver && graphics_driver->get_mode) {
        return graphics_driver->get_mode();
    }
    return 0;
}

void cleanup_graphics(void) {
    if(graphics_driver && graphics_driver->cleanup) {
        graphics_driver->cleanup();
    }
}

uint8_t get_console_bitness() {
    if(graphics_driver && graphics_driver->console_bitness) {
        return graphics_driver->console_bitness();
    }
    return 0;
}

uint8_t get_screen_bitness() {
    if(graphics_driver && graphics_driver->screen_bitness) {
        return graphics_driver->screen_bitness();
    }
    return 0;
}

void graphics_set_offset(const int x, const int y) {
    if(graphics_driver && graphics_driver->set_offsets) {
        graphics_driver->set_offsets(x, y);
    }
}

void graphics_set_bgcolor(const uint32_t color888) {
    if(graphics_driver && graphics_driver->set_bgcolor) {
        graphics_driver->set_bgcolor(color888);
    }
}
void graphics_lock_buffer(bool b) {
    if(graphics_driver && graphics_driver->lock_buffer) {
        graphics_driver->lock_buffer(b);
    }
}

size_t get_buffer_size() {
    if(graphics_driver && graphics_driver->allocated) {
        return graphics_driver->allocated();
    }
    return 0;
}

void graphics_set_con_pos(int x, int y) {
    if(graphics_driver && graphics_driver->set_con_pos) {
        graphics_driver->set_con_pos(x, y);
    }
}

int graphics_con_x(void) {
    if(graphics_driver && graphics_driver->pos_x) {
        return graphics_driver->pos_x();
    }
    return 0;
}
int graphics_con_y(void) {
    if(graphics_driver && graphics_driver->pos_y) {
        return graphics_driver->pos_y();
    }
    return 0;
}

void graphics_set_con_color(uint8_t color, uint8_t bgcolor) {
    if(graphics_driver && graphics_driver->set_con_color) {
        graphics_driver->set_con_color(color, bgcolor);
    }
}

void gouta(char* buf) {
    if(graphics_driver && graphics_driver->print) {
        graphics_driver->print((uint8_t*)buf);
    }
}

void gbackspace() {
    if(graphics_driver && graphics_driver->backspace) {
        graphics_driver->backspace();
    }
}

// common part, it works with the state only

static uint8_t* common_get_font_table(void) {
    return font_table;
}

static bool common_set_ext_font(uint8_t* table, uint8_t width, uint8_t height) {
    if (font_height == 8  || font_height == 6) { // unsupported for now heights
        return false;
    }
    font_width = width;
    font_height = height;
    font_table = table;
    return true;
}

static bool common_set_font(uint8_t width, uint8_t height) {
    if (width == 8 && height == 16) {
        font_width = width;
        font_height = height;
        font_table = font_8x16;
        return true;
    }
    if (width == 6 && height == 8) {
        font_width = width;
        font_height = height;
        font_table = (uint8_t*)font_6x8;
        return true;
    }
    return false;
}
static uint8_t common_get_font_width(void) {
    return font_width;
}
static uint8_t common_get_font_height(void) {
    return font_height;
}

static void common_set_con_pos(int x, int y) {
    cur_x = x;
    cur_y = y;
}

static int common_con_x(void) {
    return cur_x;
}
static int common_con_y(void) {
    return cur_y;
}

static void common_set_con_color(uint8_t color, uint8_t bgcolor) {
    con_color = color;
    con_bgcolor = bgcolor;
}

static uint8_t* common_rollup(uint8_t* b, uint8_t* t_buf, uint32_t width, uint32_t height) {
    if (cur_y >= height - 1) {
        memmove(b, b + width * 2, width * (height - 2) * 2);
        t_buf = b + width * (height - 2) * 2;
        for(int i = 0; i < width; ++i) {
            *t_buf++ = ' ';
            *t_buf++ = (con_bgcolor << 4) | (con_color & 0xF);
        }
        cur_y = height - 2;
    }
    return b + width * 2 * cur_y + 2 * cur_x;
}

static void common_print_char(uint8_t* graphics_buffer, uint32_t width, uint32_t height, uint32_t x, uint32_t y, uint8_t color, uint8_t bgcolor, uint16_t c) {
    uint8_t bit = get_screen_bitness();
    uint8_t* pE = graphics_buffer + ((width * height * bit) >> 3);
    if (bit == 8) {
        uint8_t* p0 = graphics_buffer + width * y * font_height + x * font_width;
        uint8_t b = (color & 1) ? ((color >> 3) ? 3 : 2) : 0;
        uint8_t r = (color & 4) ? ((color >> 3) ? 3 : 2) : 0;
        uint8_t g = (color & 2) ? ((color >> 3) ? 3 : 2) : 0;
        uint8_t cf = (((r << 4) | (g << 2) | b) & 0x3f) | 0xc0;
        b = (bgcolor & 1) ? ((bgcolor >> 3) ? 3 : 2) : 0;
        r = (bgcolor & 4) ? ((bgcolor >> 3) ? 3 : 2) : 0;
        g = (bgcolor & 2) ? ((bgcolor >> 3) ? 3 : 2) : 0;
        uint8_t cb = (((r << 4) | (g << 2) | b) & 0x3f) | 0xc0;
        if (video_type == RGB_DRV || video_type == SOFTTV_DRV) { // the palette of TV has the text colors since 200
            cf = 200 + (color & 0xF);
            cb = 200 + (bgcolor & 0xF);
        }
        if (font_width == 6) {
            for (int glyph_line = 0; glyph_line < font_height; ++glyph_line) {
                uint8_t* p = p0 + width * glyph_line;
                if (p >= pE) return;
                uint8_t glyph_pixels = font_table[c * font_height + glyph_line];
                *p++ =  (glyph_pixels & 1)       ? cf : cb; if (p >= pE) return;
                *p++ = ((glyph_pixels >> 1) & 1) ? cf : cb; if (p >= pE) return;
                *p++ = ((glyph_pixels >> 2) & 1) ? cf : cb; if (p >= pE) return;
                *p++ = ((glyph_pixels >> 3) & 1) ? cf : cb; if (p >= pE) return;
                *p++ = ((glyph_pixels >> 4) & 1) ? cf : cb; if (p >= pE) return;
                *p   = ((glyph_pixels >> 5) & 1) ? cf : cb;
            }
            return;
        }
        for (int glyph_line = 0; glyph_line < font_height; ++glyph_line) {
            uint8_t* p = p0 + width * glyph_line;
            if (p >= pE) return;
            uint8_t glyph_pixels = font_table[c * font_height + glyph_line];
            *p++ =  (glyph_pixels & 1)       ? cf : cb; if (p >= pE) return;
            *p++ = ((glyph_pixels >> 1) & 1) ? cf : cb; if (p >= pE) return;
            *p++ = ((glyph_pixels >> 2) & 1) ? cf : cb; if (p >= pE) return;
            *p++ = ((glyph_pixels >> 3) & 1) ? cf : cb; if (p >= pE) return;
            *p++ = ((glyph_pixels >> 4) & 1) ? cf : cb; if (p >= pE) return;
            *p++ = ((glyph_pixels >> 5) & 1) ? cf : cb; if (p >= pE) return;
            *p++ = ((glyph_pixels >> 6) & 1) ? cf : cb; if (p >= pE) return;
            *p   =  (glyph_pixels >> 7)      ? cf : cb;
        }
        return;
    }
    if (bit == 4) {
        uint8_t* p0 = graphics_buffer + ((width * y * font_height) >> 1) + ((x * font_width) >> 1);
        uint8_t cf = color & 0x0F;
        uint8_t cb = bgcolor & 0x0F;
        if (font_width == 6) {
            for (int glyph_line = 0; glyph_line < font_height; ++glyph_line) {
                uint8_t* p = p0 + (width * glyph_line >> 1);
                if (p >= pE) return;
                uint8_t glyph_pixels = font_table[c * font_height + glyph_line];
                *p++ = (  (glyph_pixels & 1)       ? cf : cb ) | (( ((glyph_pixels >> 1) & 1) ? cf : cb ) << 4); if (p >= pE) return;
                *p++ = ( ((glyph_pixels >> 2) & 1) ? cf : cb ) | (( ((glyph_pixels >> 3) & 1) ? cf : cb ) << 4); if (p >= pE) return;
                *p   = ( ((glyph_pixels >> 4) & 1) ? cf : cb ) | (( ((glyph_pixels >> 5) & 1) ? cf : cb ) << 4);
            }
            return;
        }
        for (int glyph_line = 0; glyph_line < font_height; ++glyph_line) {
            uint8_t* p = p0 + (width * glyph_line >> 1);
            if (p >= pE) return;
            uint8_t glyph_pixels = font_table[c * font_height + glyph_line];
            *p++ = (  (glyph_pixels & 1)       ? cf : cb ) | (( ((glyph_pixels >> 1) & 1) ? cf : cb ) << 4); if (p >= pE) return;
            *p++ = ( ((glyph_pixels >> 2) & 1) ? cf : cb ) | (( ((glyph_pixels >> 3) & 1) ? cf : cb ) << 4); if (p >= pE) return;
            *p++ = ( ((glyph_pixels >> 4) & 1) ? cf : cb ) | (( ((glyph_pixels >> 5) & 1) ? cf : cb ) << 4); if (p >= pE) return;
            *p   = ( ((glyph_pixels >> 6) & 1) ? cf : cb ) | ((  (glyph_pixels >> 7)      ? cf : cb ) << 4);
        }
        return;
    }
    if (bit == 2) {
        uint8_t* p0 = graphics_buffer + ((width * y * font_height + x * font_width) >> 2);
//        uint8_t* pE = graphics_buffer + ((width * height) >> 2);
        uint8_t cf = color; // & 3; // TODO: mapping
        uint8_t cb = bgcolor; // & 3;
        if (font_width == 6) {
            for (int glyph_line = 0; glyph_line < font_height; ++glyph_line) {
                uint8_t* p = p0 + ((width * glyph_line) >> 2);
//                if (p >= pE) return;
                uint8_t glyph_pixels = font_table[c * font_height + glyph_line];
                *p = cb > cf ? ~glyph_pixels : glyph_pixels;
                if (p >= pE) return;
/*                uint8_t glyph_pixels = font_table[c * font_height + glyph_line];
                *p++ = (  (glyph_pixels & 1)       ? cf : cb ) | (( ((glyph_pixels >> 1) & 1) ? cf : cb ) << 2) |
                       (( ((glyph_pixels >> 2) & 1) ? cf : cb ) << 4 ) | (( ((glyph_pixels >> 3) & 1) ? cf : cb ) << 6);
                *p   = ( ((glyph_pixels >> 4) & 1) ? cf : cb ) | (( ((glyph_pixels >> 5) & 1) ? cf : cb ) << 2) | (*p & 0xF0);*/
            }
            return;
        }
        for (int glyph_line = 0; glyph_line < font_height; ++glyph_line) {
            uint8_t* p = p0 + ((width * glyph_line) >> 2);
            if (p >= pE) return;
//            if (p >= pE) return;
            uint8_t glyph_pixels = font_table[c * font_height + glyph_line];
            glyph_pixels = cb > cf ? ~glyph_pixels : glyph_pixels;
            *p = 0;
            *p   |= ((glyph_pixels    )  & 1) ? 0b00000011 : 0b00000001;
            *p   |= ((glyph_pixels >> 1) & 1) ? 0b00001100 : 0b00000100;
            *p   |= ((glyph_pixels >> 2) & 1) ? 0b00110000 : 0b00010000;
            *p++ |= ((glyph_pixels >> 3) & 1) ? 0b11000000 : 0b01000000; if (p >= pE) return;
            *p = 0;
            *p   |= ((glyph_pixels >> 4) & 1) ? 0b00000011 : 0b00000001;
            *p   |= ((glyph_pixels >> 5) & 1) ? 0b00001100 : 0b00000100;
            *p   |= ((glyph_pixels >> 6) & 1) ? 0b00110000 : 0b00010000;
            *p   |= ((glyph_pixels >> 7)    ) ? 0b11000000 : 0b01000000;
        }
        return;
    }
    if (bit == 1) {
        uint8_t* p0 = graphics_buffer + ((width * y * font_height + x * font_width) >> 3);
//        uint8_t* pE = graphics_buffer + ((width * height) >> 3);
        uint8_t cf = color; // & 1; // TODO: mapping
        uint8_t cb = bgcolor; // & 1;
        if (font_width == 6) {
            for (int glyph_line = 0; glyph_line < font_height; ++glyph_line) {
                uint8_t* p = p0 + ((width * glyph_line) >> 3);
//                if (p >= pE) return;
                uint8_t glyph_pixels = font_table[c * font_height + glyph_line];
                *p = cb > cf ? ~glyph_pixels : glyph_pixels;
                if (p >= pE) return;
                continue;
                *p = (   (glyph_pixels & 1)       ? cf : cb )
                   | (( ((glyph_pixels >> 1) & 1) ? cf : cb ) << 1)
                   | (( ((glyph_pixels >> 2) & 1) ? cf : cb ) << 2)
                   | (( ((glyph_pixels >> 3) & 1) ? cf : cb ) << 3)
                   | (( ((glyph_pixels >> 4) & 1) ? cf : cb ) << 4)
                   | (( ((glyph_pixels >> 5) & 1) ? cf : cb ) << 5)
                   | (*p & 0b1100000);
            }
            return;
        }
        for (int glyph_line = 0; glyph_line < font_height; ++glyph_line) {
            uint8_t* p = p0 + ((width * glyph_line) >> 3);
            if (p >= pE) return;
//            if (p >= pE) return;
            uint8_t glyph_pixels = font_table[c * font_height + glyph_line]; // TODO: ch = c * font_height;
            *p = cb > cf ? ~glyph_pixels : glyph_pixels;
            continue;
        }
        return;
    }
}

static void graphics_rollup(uint8_t* graphics_buffer, uint32_t width) {
    uint32_t height = get_screen_height();
    uint8_t bit = get_screen_bitness();
    uint32_t h = height / font_height;
    if (cur_y >= h - 1) {
        uint32_t sz = (width * (height - 2 * font_height) * bit) >> 3;
        memmove(graphics_buffer, graphics_buffer + (width * bit * font_height >> 3), sz);
        memset(graphics_buffer + sz, 0, width * bit * font_height >> 3);
        cur_y = h - 2;
    }
}

static void common_print(uint8_t* buf) {
    uint8_t* graphics_buffer = get_buffer();
    if (!graphics_buffer) {
        return;
    }
    uint32_t width = get_screen_width();
    uint32_t height = get_screen_height();
    char c;
    if (!is_buffer_text()) {
        while ((c = *buf++)) {
            if (c == '\r') continue; // ignore DOS stile \r\n, only \n to start new line
            if (c == '\n') {
                cur_x = 0;
                cur_y++;
                graphics_rollup(graphics_buffer, width);
                continue;
            }
            if (cur_x >= width / font_width) {
                cur_x = 0;
                cur_y++;
                graphics_rollup(graphics_buffer, width);
                common_print_char(graphics_buffer, width, height, cur_x, cur_y, con_color, con_bgcolor, c);
            } else {
                common_print_char(graphics_buffer, width, height, cur_x, cur_y, con_color, con_bgcolor, c);
            }
            cur_x++;
        }
        return;
    }
    uint8_t* t_buf = graphics_buffer + width * 2 * cur_y + 2 * cur_x;
    while ((c = *buf++)) {
        if (c == '\r') continue; // ignore DOS stile \r\n, only \n to start new line
        if (c == '\n') {
            cur_x = 0;
            cur_y++;
            t_buf = common_rollup(graphics_buffer, t_buf, width, height);
            continue;
        }
        cur_x++;
        if (cur_x >= width) {
            cur_x = 0;
            cur_y++;
            t_buf = common_rollup(graphics_buffer, t_buf, width, height);
            *t_buf++ = c;
            *t_buf++ = (con_bgcolor << 4) | (con_color & 0xF);
            cur_x++;
        } else {
            *t_buf++ = c;
            *t_buf++ = (con_bgcolor << 4) | (con_color & 0xF);
        }
    }
}

static void common_backspace(void) {
    uint8_t* graphics_buffer = get_buffer();
    if (!graphics_buffer) return;
    uint32_t width = get_screen_width();
    uint32_t height = get_screen_height();
    if (!is_buffer_text()) {
     //   common_print_char(graphics_buffer, width, cur_x, cur_y, ' ');
        cur_x--;
        if (cur_x < 0) {
            cur_x = width / font_width;
            common_print_char(graphics_buffer, width, height, cur_x, cur_y, con_color, con_bgcolor, ' ');
            --cur_y;
            --cur_x;
            if (cur_y < 0) {
                cur_y = 0;
            }
        }
        common_print_char(graphics_buffer, width, height, cur_x, cur_y, con_color, con_bgcolor, ' ');
        return;
    }
    cur_x--;
    if (cur_x < 0) {
        cur_x = width - 2;
        cur_y--;
        if (cur_y < 0) {
            cur_y = 0;
        }
    }
    uint8_t* t_buf = graphics_buffer + width * 2 * cur_y + 2 * cur_x;
    *t_buf++ = ' ';
    *t_buf++ = (con_bgcolor << 4) | (con_color & 0xF);
}

static void common_draw_text(const char* string, int x, int y, uint8_t color, uint8_t bgcolor) {
    uint8_t* graphics_buffer = get_buffer();
    if (!graphics_buffer) return;
    uint32_t width = get_screen_width();
    uint32_t height = get_screen_height();
    if (!is_buffer_text()) {
        for (int xi = x; xi < width * 2; ++xi) {
            if (!(*string)) break;
            common_print_char(graphics_buffer, width, height, xi, y, color, bgcolor, *string++);
        }
        return;
    }
    uint8_t* t_buf = graphics_buffer + width * 2 * y + 2 * x;
    uint8_t c = (bgcolor << 4) | (color & 0xF);
    for (int xi = x; xi < width * 2; ++xi) {
        if (!(*string)) break;
        *t_buf++ = *string++;
        *t_buf++ = c;
    }
}

static void common_lock_buffer(bool b) {
    state.lock_buffer = b;
}
static void common_set_cursor_color(uint8_t color) {
    state.cursor_color = color;
}
static uint8_t* common_buffer(void) {
    return state.buffer;
}
static void common_set_buffer(uint8_t* buffer) {
    state.buffer = buffer;
}
static uint8_t common_bitness(void) {
    return state.bitness;
}
static int common_get_mode(void) {
    return state.mode;
}
static bool common_is_text(void) {
    return state.bitness == 16;
}
static uint32_t common_screen_width(void) {
    return state.width;
}
static uint32_t common_screen_height(void) {
    return state.height;
}
static uint32_t common_console_width(void) {
    return common_is_text() ? state.width : state.width / font_width;
}
static uint32_t common_console_height(void) {
    return common_is_text() ? state.height : state.height / font_height;
}
static uint32_t common_buffer_size(void) {
    return state.lock_buffer || !state.buffer ? 0 : (state.width * state.height * state.bitness) >> 3;
}
static void common_cls(uint8_t color) {
    if (state.buffer) {
        memset(state.buffer, state.bitness == 8 ? 0 /* TODO: mapping fn */ : (color << 4) | (color & 0xF),
            (state.width * state.height * state.bitness) >> 3);
    }
    cur_x = 0;
    cur_y = 0;
    con_color = 7;
    con_bgcolor = color;
}
static void common_cleanup(void) {
    uint8_t* buffer = state.buffer;
    state.buffer = 0;
    if (!state.lock_buffer) vPortFree(buffer);
    state.lock_buffer = false;
}

// Built-in driver: one text mode for each of outputs, others are in the loadable drivers (see drvs)

const uint32_t video_text_colors[16] = {
    RGB888(0x00, 0x00, 0x00), // black
    RGB888(0x00, 0x00, 0xC4), // blue
    RGB888(0x00, 0xC4, 0x00), // green
    RGB888(0x00, 0xC4, 0xC4), // cyan
    RGB888(0xC4, 0x00, 0x00), // red
    RGB888(0xC4, 0x00, 0xC4), // magenta
    RGB888(0xC4, 0x7E, 0x00), // brown
    RGB888(0xC4, 0xC4, 0xC4), // light gray
    RGB888(0x4E, 0x4E, 0x4E), // dark gray
    RGB888(0x4E, 0x4E, 0xDC), // light blue
    RGB888(0x4E, 0xDC, 0x4E), // light green
    RGB888(0x4E, 0xF3, 0xF3), // light cyan
    RGB888(0xDC, 0x4E, 0x4E), // light red
    RGB888(0xF3, 0x4E, 0xF3), // light magenta
    RGB888(0xF3, 0xF3, 0x4E), // yellow
    RGB888(0xFF, 0xFF, 0xFF)  // white
};

volatile video_renderer_fn __scratch_y("_driver_text") video_renderer = 0;
uint8_t __scratch_y("_driver_text") video_bgcolor = 200;

void set_video_renderer(video_renderer_fn fn) {
    video_renderer = fn ? fn : video_text_renderer;
}

void __time_critical_func(video_fill)(uint8_t* p, uint8_t v, uint32_t n) {
    for (; n && ((uint32_t)p & 3); --n) *p++ = v;
    const uint32_t v32 = v * 0x01010101u;
    for (; n >= 4; n -= 4, p += 4) *(volatile uint32_t*)p = v32; // volatile - to do not be replaced by memset
    for (; n; --n) *(volatile uint8_t*)p++ = v;
}

// 53x30, characters are 6x8
bool __scratch_y("video_text") video_text_renderer(uint8_t* out, uint32_t y) {
    const uint8_t* text = state.buffer;
    if (!text) return false;
    text += (y >> 3) * (53 * 2);
    const uint8_t* font = font_table + (y & 7);
    *out++ = video_bgcolor;
    uint8_t* p = out;
    for (uint32_t x = 53; x--; ) {
        uint32_t glyph = font[*text++ << 3];
        const uint32_t color = *text++;
        const uint8_t colors[2] = { 200 + (color >> 4), 200 + (color & 0xF) };
        // no loop: there is not much time on 252 MHz
        p[0] = colors[glyph & 1]; glyph >>= 1;
        p[1] = colors[glyph & 1]; glyph >>= 1;
        p[2] = colors[glyph & 1]; glyph >>= 1;
        p[3] = colors[glyph & 1]; glyph >>= 1;
        p[4] = colors[glyph & 1]; glyph >>= 1;
        p[5] = colors[glyph & 1];
        p += 6;
    }
    *p = video_bgcolor;
    const uint32_t x = cur_x;
    if (y == (cur_y << 3) + 7 && x < 53) {
        video_fill(out + x * 6, 200 + (state.cursor_color & 0xF), 6);
    }
    return true;
}

void video_pio_set_x(int sm, uint32_t v) {
    for (int i = 0; i < 8; ++i, v >>= 4) {
        pio_sm_exec(PIO_VIDEO, sm, pio_encode_set(pio_x, v & 0xF));
        pio_sm_exec(PIO_VIDEO, sm, pio_encode_in(pio_x, 4));
    }
    pio_sm_exec(PIO_VIDEO, sm, pio_encode_mov(pio_x, pio_isr));
}

void video_dma_setup(uint ch, uint chain_to, enum dma_channel_transfer_size size, bool inc, uint dreq,
    volatile void* to, const volatile void* from, uint n
) {
    dma_channel_config c = dma_channel_get_default_config(ch);
    channel_config_set_transfer_data_size(&c, size);
    channel_config_set_chain_to(&c, chain_to);
    channel_config_set_read_increment(&c, inc);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, dreq);
    dma_channel_configure(ch, &c, to, from, n, false);
}

void video_dma_stop(uint32_t mask, void (*irq_handler)(void)) {
    hw_clear_bits(&dma_hw->inte0, mask);
    busy_wait_us(1000); // the last call of the handler on core#1 may be still in progress
    if (irq_handler) irq_remove_handler(VIDEO_DMA_IRQ, irq_handler);
    for (uint ch = 0; ch < NUM_DMA_CHANNELS; ++ch) { // the channels start each other
        if (mask & (1u << ch)) hw_clear_bits(&dma_hw->ch[ch].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    }
    dma_hw->abort = mask;
    while (dma_hw->abort & mask) tight_loop_contents();
    dma_hw->ints0 = mask;
    for (uint ch = 0; ch < NUM_DMA_CHANNELS; ++ch) {
        if (mask & (1u << ch)) dma_channel_unclaim(ch);
    }
}

// the same numbers of modes, as the loadable drivers have
static int builtin_get_default_mode(void) {
    return builtin_type == VGA_DRV ? 1 : 0;
}
static bool builtin_is_mode_text(int mode) {
    return mode == builtin_get_default_mode();
}

static void builtin_cleanup(void) {
    if (video_type == VGA_DRV) vga_text_stop();
    common_cleanup();
}

static bool builtin_set_mode(int mode) {
    if (!builtin_is_mode_text(mode)) return false;
    if (state.buffer && state.mode == mode) return true;
    const bool vga = builtin_type == VGA_DRV;
    uint8_t* buffer = pvPortCalloc(vga ? 80 * 30 : 53 * 30, 2);
    if (!buffer) return false;
    state.mode = mode;
    state.width = vga ? 80 : 53;
    state.height = 30;
    state.bitness = 16;
    common_set_font(vga ? 8 : 6, vga ? 16 : 8);
    cur_x = 0;
    cur_y = 0;
    state.buffer = buffer;
    if (!vga) {
        set_video_renderer(0);
    } else if (!vga_text_start()) {
        common_cleanup();
        return false;
    }
    return true;
}

static void common_set_bgcolor(uint32_t color888) {
    if (video_type == HDMI_DRV) hdmi_set_palette(video_bgcolor, color888);
}

static const graphics_driver_t builtin_driver = {
    0, // ctx
    0, // init
    builtin_cleanup,
    builtin_set_mode,
    common_is_text,
    common_console_width,
    common_console_height,
    common_screen_width,
    common_screen_height,
    common_buffer,
    common_set_buffer,
    common_cls,
    common_draw_text,
    common_bitness,
    common_bitness,
    0, // set_offsets
    common_set_bgcolor,
    common_buffer_size,
    common_set_con_pos,
    common_con_x,
    common_con_y,
    common_set_con_color,
    common_print,
    common_backspace,
    common_lock_buffer,
    common_get_mode,
    builtin_is_mode_text,
    common_set_cursor_color,
    builtin_get_default_mode,
    common_set_font,
    common_get_font_width,
    common_get_font_height,
    common_set_ext_font,
    common_get_font_table
};

static void video_stop(void) {
    switch (video_type) {
        case HDMI_DRV: hdmi_stop(); break;
        case VGA_DRV: vga_stop(); break;
        case RGB_DRV:
        case SOFTTV_DRV: tv_stop(); break;
    }
}

static bool video_start(void) {
    switch (video_type) {
        case HDMI_DRV: return hdmi_start();
        case VGA_DRV: vga_init(); break;
        case RGB_DRV:
        case SOFTTV_DRV: return tv_start(video_type == SOFTTV_DRV);
    }
    return true;
}

bool graphics_install_driver(graphics_driver_t* gd, int type, vv_fn reclock) {
    if (!gd) {
        gd = (graphics_driver_t*)&builtin_driver;
        type = builtin_type;
        reclock = 0;
    }
#ifdef HDMI_ONLY
    if (type != HDMI_DRV && type != NO_DRV) return false;
#endif
    video_renderer = 0;
    set_vga_dma_handler_impl(0);
    busy_wait_us(1000); // the code of the previous driver may be still executed on core#1
    if (type != video_type) video_stop();
    cleanup_graphics();
    graphics_driver = gd;
    if (gd->init) gd->init();
    driver_reclock = reclock;
    if (type == video_type) return true;
    video_type = type;
    return video_start();
}

void install_graphics_driver(graphics_driver_t* gd) {
    graphics_install_driver(gd, VGA_DRV, 0);
}

void graphics_init(int drv_type) {
    builtin_type = drv_type;
    graphics_install_driver(0, 0, 0);
}

int graphics_get_output(void) {
    return video_type;
}

void graphics_reclock(void) {
    switch (video_type) {
        case HDMI_DRV: hdmi_reclock(); break;
        case VGA_DRV: vga_reclock(); break;
        case RGB_DRV:
        case SOFTTV_DRV: tv_reclock(); break;
        default: if (driver_reclock) driver_reclock();
    }
}

void draw_label(color_schema_t* pcs, int left, int top, int width, char* txt, bool selected, bool highlighted) {
    char line[width + 2];
    bool fin = false;
    for (int i = 0; i < width; ++i) {
        if (!fin) {
            if (!txt[i]) {
                fin = true;
                line[i] = ' ';
            } else {
                line[i] = txt[i];
            }
        } else {
            line[i] = ' ';
        }
    }
    line[width] = 0;
    int fgc = selected ? pcs->FOREGROUND_SELECTED_COLOR : highlighted ? pcs->HIGHLIGHTED_FIELD_COLOR : pcs->FOREGROUND_FIELD_COLOR;
    int bgc = selected ? pcs->BACKGROUND_SELECTED_COLOR : pcs->BACKGROUND_FIELD_COLOR;
    draw_text(line, left, top, fgc, bgc);
}

void draw_box(color_schema_t* pcs, int left, int top, int width, int height, const char* title, const lines_t* plines) {
    draw_panel(pcs, left, top, width, height, title, 0);
    int y = top + 1;
    for (; y < top + height - 1; ++y) {
        draw_label(pcs, left + 1, y, width - 2, "", false, false);
    }
    for (int i = 0, y = top + 1 + plines->toff; i < plines->sz; ++i, ++y) {
        const line_t * pl = plines->plns + i;
        uint8_t off;
        if (pl->off < 0) {
            size_t len = strnlen(pl->txt, width);
            off = width - 2 > len ? (width - len) >> 1 : 0;
        } else {
            off = pl->off;
        }
        draw_label(pcs, left + 1 + off, y, width - 2 - off, pl->txt, false, false);
    }
}

void draw_panel(color_schema_t* pcs, int left, int top, int width, int height, const char* title, const char* bottom) {
    char line[width + 2];
    // top line
    for(int i = 1; i < width - 1; ++i) {
        line[i] = 0xCD; // ═
    }
    line[0]         = 0xC9; // ╔
    line[width - 1] = 0xBB; // ╗
    line[width]     = 0;
    draw_text(line, left, top, pcs->FOREGROUND_FIELD_COLOR, pcs->BACKGROUND_FIELD_COLOR); 
    if (title) {
        int sl = strlen(title);
        if (width - 4 < sl) {
            title += sl - (width - 4); // cut title, the tail is more useful
            sl = width - 4;
        }
        int title_left = left + (width - sl) / 2;
        snprintf(line, width, " %s ", title);
        draw_text(line, title_left, top, pcs->FOREGROUND_FIELD_COLOR, pcs->BACKGROUND_FIELD_COLOR);
    }
    // middle lines
    memset(line, ' ', width);
    line[0]         = 0xBA; // ║
    line[width - 1] = 0xBA;
    line[width]     = 0;
    for (int y = top + 1; y < top + height - 1; ++y) {
        draw_text(line, left, y, pcs->FOREGROUND_FIELD_COLOR, pcs->BACKGROUND_FIELD_COLOR);
    }
    // bottom line
    for(int i = 1; i < width - 1; ++i) {
        line[i] = 0xCD; // ═
    }
    line[0]         = 0xC8; // ╚
    line[width - 1] = 0xBC; // ╝
    line[width]     = 0;
    draw_text(line, left, top + height - 1, pcs->FOREGROUND_FIELD_COLOR, pcs->BACKGROUND_FIELD_COLOR);
    if (bottom) {
        int sl = strlen(bottom);
        if (width - 4 < sl) {
            bottom += sl - (width - 4); // cut bottom
            sl = width - 4;
        } 
        int bottom_left = left + (width - sl) / 2;
        snprintf(line, width, " %s ", bottom);
        draw_text(line, bottom_left, top + height - 1, pcs->FOREGROUND_FIELD_COLOR, pcs->BACKGROUND_FIELD_COLOR);
    }
}

void draw_button(color_schema_t* pcs, int left, int top, int width, const char* txt, bool selected) {
    int len = strlen(txt);
    if (len > 39) return;
    char tmp[40];
    int start = (width - len) / 2;
    for (int i = 0; i < start; ++i) {
        tmp[i] = ' ';
    }
    bool fin = false;
    int j = 0;
    for (int i = start; i < width; ++i) {
        if (!fin) {
            if (!txt[j]) {
                fin = true;
                tmp[i] = ' ';
            } else {
                tmp[i] = txt[j++];
            }
        } else {
            tmp[i] = ' ';
        }
    }
    tmp[width] = 0;
    draw_text(tmp, left, top, pcs->FOREGROUND_F_BTN_COLOR, selected ? pcs->BACKGROUND_SEL_BTN_COLOR : pcs->BACKGROUND_F_BTN_COLOR);
}
