#include "m-os-api.h"

// Text viewer. The file is never loaded (nor scanned) as a whole: there is only one block of it in RAM,
// long lines are wrapped, so position on the screen is described by an offset of the first visible row.

#define BLOCK_SIZE 512 // SD-card sector, FatFs reads it directly to the target buffer
#define MAX_ROW_WIDTH 255

// scan codes
#define KEY_CTRL  0x1D
#define KEY_F1    0x3B
#define KEY_F10   0x44
#define KEY_HOME  0x47
#define KEY_PG_UP 0x49
#define KEY_END   0x4F
#define KEY_PG_DN 0x51
#define KEY_RELEASED 0x80

// W/A: the content of .bss is not guaranteed on start, all of these to be set in main()
static FIL file;
static uint32_t file_size;
static uint8_t block[BLOCK_SIZE];
static uint32_t block_pos;
static UINT block_len;

static uint32_t MAX_HEIGHT, MAX_WIDTH;
static uint32_t rows, cols; // size of the text area
static uint32_t top_pos, top_row; // offset and number of the first visible row
static uint32_t end_pos; // offset of the first row below the visible ones
static char row[MAX_ROW_WIDTH + 1];
static char* title;
static bool hidePannels;

static scancode_handler_t scancode_handler;
static volatile uint8_t pressed_fn; // F-key waiting for the release
static volatile uint8_t key; // last not processed key, that has no char code
static volatile bool ctrlPressed;

static const color_schema_t cs = {
    .BACKGROUND_FIELD_COLOR = 1, // Blue
    .FOREGROUND_FIELD_COLOR = 7, // White
    .HIGHLIGHTED_FIELD_COLOR = 15, // LightWhite
    .BACKGROUND_F1_12_COLOR = 0, // Black
    .FOREGROUND_F1_12_COLOR = 7, // White
    .BACKGROUND_F_BTN_COLOR = 3, // Green
    .FOREGROUND_F_BTN_COLOR = 0, // Black
    .BACKGROUND_CMD_COLOR = 0, // Black
    .FOREGROUND_CMD_COLOR = 7, // White
    .BACKGROUND_SEL_BTN_COLOR = 11, // Light Blue
    .FOREGROUND_SELECTED_COLOR = 0, // Black
    .BACKGROUND_SELECTED_COLOR = 11 // Light Blue
};
#define pcs ((color_schema_t*)&cs)

// returns -1 out of the file (or in case it can't be read)
static int byte_at(uint32_t pos) {
    if (pos >= file_size) return -1;
    if (pos < block_pos || pos - block_pos >= block_len) {
        block_pos = pos & ~(BLOCK_SIZE - 1);
        if (f_lseek(&file, block_pos) != FR_OK || f_read(&file, block, BLOCK_SIZE, &block_len) != FR_OK) {
            block_len = 0;
        }
        if (pos - block_pos >= block_len) return -1;
    }
    return block[pos - block_pos];
}

// put the row to the buffer (if any), returns offset of the next one (the same offset, if there is nothing to read)
static uint32_t next_row(uint32_t pos, char* out) {
    uint32_t n = 0;
    for (;; ++pos) {
        int c = byte_at(pos);
        if (c < 0) break;
        if (c == '\r' && byte_at(pos + 1) == '\n') {
            c = '\n';
            ++pos;
        }
        if (c == '\n') {
            ++pos;
            break;
        }
        if (n == cols) break; // to be continued in the next row
        if (out) out[n] = c ? c : ' ';
        ++n;
    }
    if (out) out[n] = 0;
    return pos;
}

// pos - start of some row, not the first one
static uint32_t prev_row(uint32_t pos) {
    if (byte_at(--pos) != '\n') { // it was a tail of the long line, so previous row is a full one
        return pos + 1 - cols;
    }
    if (pos && byte_at(pos - 1) == '\r') --pos;
    uint32_t n = 0; // width of the last row in the previous line
    uint32_t start = pos;
    while (start && byte_at(start - 1) != '\n') {
        --start;
        if (++n > cols) n = 1;
    }
    return pos - n;
}

static void go_up(uint32_t n) {
    while (n-- && top_pos) {
        top_pos = prev_row(top_pos);
        --top_row;
    }
}

static void go_down(uint32_t n) {
    uint32_t steps = 0;
    for (uint32_t pos = end_pos; steps < n && pos < file_size; ++steps) { // do not leave the last page
        uint32_t next = next_row(pos, 0);
        if (next == pos) break;
        pos = next;
    }
    top_row += steps;
    while (steps--) {
        top_pos = next_row(top_pos, 0);
    }
}

static void go_end() {
    uint32_t pos = top_pos;
    uint32_t n = top_row;
    for (;;) {
        uint32_t next = next_row(pos, 0);
        if (next == pos || next >= file_size) break;
        if (marked_to_exit || getch_now() == CHAR_CODE_ESC) return; // the file may be a huge one
        pos = next;
        ++n;
    }
    top_pos = pos;
    top_row = n;
    go_up(rows - 1);
}

static void draw_rows() {
    if (hidePannels) return;
    uint32_t n = 0;
    end_pos = top_pos;
    for (uint32_t y = 1; y <= rows; ++y) {
        uint32_t next = next_row(end_pos, row);
        if (next != end_pos) {
            end_pos = next;
            ++n;
        }
        draw_label(pcs, 1, y, cols, row, false, false);
    }
    size_t len = snprintf(
        row, cols + 1, " Lines: %u-%u  Bytes: %u of %u ", (unsigned)(n ? top_row + 1 : 0), (unsigned)(top_row + n), (unsigned)end_pos, (unsigned)file_size
    );
    if (len < cols) __memset(row + len, 0xCD, cols - len); // ═
    row[cols] = 0;
    draw_text(row, 1, rows + 1, cs.FOREGROUND_FIELD_COLOR, cs.BACKGROUND_FIELD_COLOR);
}

static void draw_btn(uint32_t n) { // F1 is 0
    char mark[3] = { n < 9 ? ' ' : '1', n < 9 ? '1' + n : '0' + n - 9, 0 };
    draw_text(mark, n * 8, MAX_HEIGHT - 1, cs.FOREGROUND_F1_12_COLOR, cs.BACKGROUND_F1_12_COLOR);
    draw_text(
        n == 0 ? " Info " : n == 9 ? " Exit " : "      ",
        n * 8 + 2, MAX_HEIGHT - 1, cs.FOREGROUND_F_BTN_COLOR, cs.BACKGROUND_F_BTN_COLOR
    );
}

static void redraw_window() {
    draw_panel(pcs, 0, 0, MAX_WIDTH, MAX_HEIGHT - 1, title, 0);
    draw_rows();
    uint32_t n = 0;
    for (; n < 12 && (n + 1) * 8 < MAX_WIDTH; ++n) {
        draw_btn(n);
    }
    for (n *= 8; n < MAX_WIDTH; ++n) {
        draw_text(" ", n, MAX_HEIGHT - 1, cs.FOREGROUND_F1_12_COLOR, cs.BACKGROUND_F1_12_COLOR);
    }
}

static void m_info() {
    static const line_t lns[] = {
        { 1, "It is Murmulator Viewer" },
        { 1, "" },
        { 1, "Up, Down, PgUp, PgDn, Home, End" },
        { 1, "Ctrl+O - show/hide console" },
        { 1, "Esc or F10 - exit" }
    };
    const lines_t lines = { sizeof(lns) / sizeof(lns[0]), 1, (line_t*)lns };
    draw_box(pcs, 5, 2, MAX_WIDTH - 10, MAX_HEIGHT - 6, "Help", &lines);
    char c;
    do {
        vTaskDelay(1);
        c = getch_now();
    } while (c != CHAR_CODE_ENTER && c != CHAR_CODE_ESC && !marked_to_exit);
    key = 0;
    redraw_window();
}

static bool scancode_handler_impl(const uint32_t ps2scancode) {
    uint8_t c = ps2scancode & 0xFF;
    if ((c & ~KEY_RELEASED) == KEY_CTRL) {
        ctrlPressed = c == KEY_CTRL;
    } else if (c == KEY_F1 || c == KEY_F10) {
        pressed_fn = c;
    } else if (pressed_fn && c == (pressed_fn | KEY_RELEASED)) { // do not leave a pressed key for the next application
        key = pressed_fn;
        pressed_fn = 0;
    } else if (c == KEY_HOME || c == KEY_END || c == KEY_PG_UP || c == KEY_PG_DN) {
        if ((ps2scancode >> 8) == 0xE0 || !(get_leds_stat() & PS2_LED_NUM_LOCK)) key = c;
    }
    return scancode_handler ? scancode_handler(ps2scancode) : false;
}

static void work_cycle(cmd_ctx_t* ctx) {
    for (;;) {
        char c = getch_now();
        uint8_t k = key;
        if (k) key = 0;
        if (marked_to_exit || c == CHAR_CODE_ESC || k == KEY_F10) return;
        if (!c && !k) {
            vTaskDelay(1);
            continue;
        }
        if (ctrlPressed && (c == 'o' || c == 'O' || c == 0x99 /*Щ*/ || c == 0xE9 /*щ*/)) {
            hidePannels = !hidePannels;
            if (hidePannels) op_console(ctx, f_read, FA_READ);
            else redraw_window();
            continue;
        }
        if (hidePannels) continue;
        if (k == KEY_F1) {
            m_info();
            continue;
        }
        uint32_t prev = top_pos;
        if (c == CHAR_CODE_UP) go_up(1);
        else if (c == CHAR_CODE_DOWN || c == CHAR_CODE_ENTER) go_down(1);
        else if (k == KEY_PG_UP) go_up(rows - 1);
        else if (k == KEY_PG_DN) go_down(rows - 1);
        else if (k == KEY_HOME) top_pos = top_row = 0;
        else if (k == KEY_END) go_end();
        if (prev != top_pos) draw_rows();
    }
}

int main(void) {
    cmd_ctx_t* ctx = get_cmd_ctx();
    if (ctx->argc != 2) {
        fprintf(ctx->std_err, "Usage: mcview [file]\n");
        return 1;
    }
    title = ctx->argv[1];
    if (f_open(&file, title, FA_READ) != FR_OK) {
        fprintf(ctx->std_err, "Unable to open file: '%s'\n", title);
        return 1;
    }
    file_size = file.obj.objsize >> 32 ? 0xFFFFFFFF : (uint32_t)file.obj.objsize;
    block_pos = block_len = 0;
    top_pos = top_row = 0;
    marked_to_exit = hidePannels = ctrlPressed = false;
    pressed_fn = key = 0;

    graphics_set_con_pos(-1, 0);
    MAX_WIDTH = get_console_width();
    MAX_HEIGHT = get_console_height();
    rows = MAX_HEIGHT - 3; // panel borders and buttons
    cols = MIN(MAX_WIDTH - 2, MAX_ROW_WIDTH);
    size_t len = strlen(title);
    if (len > MAX_WIDTH - 4) title += len - (MAX_WIDTH - 4); // the tail is more useful
    op_console(ctx, (FRFpvUpU_ptr_t)f_write, FA_CREATE_ALWAYS | FA_WRITE);

    scancode_handler = get_scancode_handler();
    set_scancode_handler(scancode_handler_impl);
    redraw_window();
    work_cycle(ctx);
    set_scancode_handler(scancode_handler);

    f_close(&file);
    op_console(ctx, f_read, FA_READ);
    graphics_set_con_pos(0, MAX_HEIGHT - 2);
    return 0;
}
