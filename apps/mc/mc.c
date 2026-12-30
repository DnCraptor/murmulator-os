#include "m-os-api.h"
#include "m-os-api-timer.h"

// W/A: m-os-api-c-string.h uses it, the whole m-os-api-sdtfn.h is too big for that
void* memcpy(void* dst, const void* src, size_t sz) {
    typedef void* (*fn)(void*, const void*, size_t);
    return ((fn)_sys_table_ptrs[167])(dst, src, sz);
}

static const char CD[] = "CD";
static const char MC_CD[] = "MC_CD"; // CD on the last exit from mc (not defined after reboot)
static const char TEMP[] = "TEMP";
static const char _mc_rc[] = ".mc.rc";
#define MC_RC_MAGIC 0x3152434D // MCR1

#define FIRST_FILE_LINE_ON_PANEL_Y 1
#define SCROLL_STEP 5
#define MIN_FREE_HEAP (8 << 10) // to be left free, when the list of files is loaded
#define MAX_PATH_LEN 511

// scan codes
#define KEY_CTRL  0x1D
#define KEY_LSHFT 0x2A
#define KEY_RSHFT 0x36
#define KEY_ALT   0x38
#define KEY_F1    0x3B
#define KEY_F10   0x44
#define KEY_HOME  0x47
#define KEY_PG_UP 0x49
#define KEY_LEFT  0x4B
#define KEY_RIGHT 0x4D
#define KEY_END   0x4F
#define KEY_PG_DN 0x51
#define KEY_INS   0x52
#define KEY_RELEASED 0x80

typedef enum sort_type {
    BY_NAME_ASC = 0,
    BY_NAME_DESC,
    BY_EXT_ASC,
    BY_EXT_DESC,
    BY_SIZE_ASC,
    BY_SIZE_DESC,
    BY_DATE_ASC,
    BY_DATE_DESC,
    BY_NOTHING
} sort_type_t;

typedef struct {
    FSIZE_t fsize;  /* File size */
    WORD    fdate;  /* Modified date */
    WORD    ftime;  /* Modified time */
    BYTE    fattr;  /* File attribute */
    char    name[];
} file_info_t;

typedef struct file_panel_desc {
    int left;
    int width; // 0 - not visible
    string_t* s_path;
    int sel; // selected item, item #0 is ".." (except the root folder)
    int top; // first visible item
    sort_type_t sort_type;
    list_t* marked; // file_info_t*
} file_panel_desc_t;

// W/A: the content of .bss is not guaranteed on start, all of these to be set in main()
static cmd_ctx_t* ctx;
static uint32_t MAX_HEIGHT, MAX_WIDTH;
static uint8_t PANEL_LAST_Y, F_BTN_Y_POS, CMD_Y_POS, LAST_FILE_LINE_ON_PANEL_Y;
static char* line;
static string_t* s_cmd;
static int cmd_history_idx;
static uint32_t cmd_rows; // number of lines used by the command line
static bool hidePannels;
static bool mark_to_exit_flag;
static bool reboot_requested;

static file_panel_desc_t panels[2];
#define left_panel (&panels[0])
#define right_panel (&panels[1])
static file_panel_desc_t* psp;
static uint8_t active_width; // width of the active panel, 1/4 of the screen

// there is only one list of files in RAM, so the owner of it should be the active panel, if possible
static file_panel_desc_t* files_owner;
static file_info_t** files;
static int files_num, files_alloc;
static bool files_truncated;

static int name_off, name_max_off; // scrolling of the selected long name
static uint32_t name_tick;
static uint32_t cursor_tick;
static bool cursor_hidden;

static scancode_handler_t scancode_handler;
static volatile uint8_t pressed_fn; // F-key waiting for the release
static volatile uint8_t key; // last not processed key, that has no char code
#define MOD_ALT   1
#define MOD_CTRL  2
#define MOD_SHIFT 4
static volatile uint8_t mods;
static uint8_t drawn_mods;
static bool usb_attached;
#define DPAD_STATE_DELAY 200
static int nespad_state_delay;

static color_schema_t cs = {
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
#define pcs (&cs)

static void redraw_window();
static void bottom_line();
static void draw_cmd_line();

// ---------------------------------------- strings ----------------------------------------

// the last part of the string is more useful for a long path
static char* tail(char* s, int max) {
    int len = strlen(s);
    return len > max ? s + len - max : s;
}

static bool is_slash(char c) {
    return c == '/' || c == '\\';
}

static bool ends_with_slash(const string_t* s) {
    return s->size && is_slash(s->p[s->size - 1]);
}

static void add_name(string_t* s_path, const char* name) {
    if (!ends_with_slash(s_path)) string_push_back_c(s_path, '/');
    string_push_back_cc(s_path, name);
}

static void construct_full_name(string_t* dst, const char* folder, const char* file) {
    string_replace_cs(dst, folder);
    add_name(dst, file);
}

static const char* name_only(const string_t* s_path) {
    int i = s_path->size;
    while (i > 0 && !is_slash(s_path->p[i - 1])) --i;
    return s_path->p + i;
}

// go to the parent folder, returns false for the root one
static bool cut_name(string_t* s_path) {
    if (s_path->size <= 1) return false;
    int i = name_only(s_path) - s_path->p;
    string_resize(s_path, i > 1 ? i - 1 : 1);
    return true;
}

static bool has_ext(const char* name, const char* ext) { // ext - in lower case
    name = tail((char*)name, 4);
    for (; *ext; ++ext, ++name) {
        if (*ext != (*name | (*ext > '9' ? 0x20 : 0))) return false;
    }
    return true;
}

static bool needs_quotes(const char* s) {
    for (; *s; ++s) {
        if (*s == ' ' || *s == '\t' || *s == '&' || *s == '|' || *s == '<' || *s == '>') return true;
    }
    return false;
}

static void set_var(const char* key, char* val) {
    // W/A: the key is not copied by the kernel, but it should be available after exit from this application
    set_ctx_var(ctx, get_ctx_var(ctx, key) ? key : copy_str(key), val);
}

// ---------------------------------------- keyboard ----------------------------------------

static bool scancode_handler_impl(const uint32_t ps2scancode) {
    uint8_t c = ps2scancode & 0xFF;
    uint8_t k = c & ~KEY_RELEASED;
    uint8_t mod = k == KEY_ALT ? MOD_ALT : k == KEY_CTRL ? MOD_CTRL
        : (ps2scancode < 0x100 && (k == KEY_LSHFT || k == KEY_RSHFT)) ? MOD_SHIFT : 0; // E02A/E0AA are not about Shift
    if (mod) {
        if (c == k) mods |= mod;
        else mods &= ~mod;
    } else if (k >= KEY_F1 && k <= KEY_F10) {
        if (c == k) {
            pressed_fn = k;
        } else if (pressed_fn == k) { // do not leave a pressed key for the next application
            key = k;
            pressed_fn = 0;
        }
    } else if (
        c == KEY_HOME || c == KEY_PG_UP || c == KEY_LEFT || c == KEY_RIGHT || c == KEY_END || c == KEY_PG_DN || c == KEY_INS
    ) {
        if (ps2scancode >= 0x100 || !(get_leds_stat() & PS2_LED_NUM_LOCK)) key = c;
    }
    return scancode_handler ? scancode_handler(ps2scancode) : false;
}

static void blink_cursor() {
    uint32_t now = time_us_32();
    if (now - cursor_tick >= 500000) {
        cursor_tick = now;
        cursor_hidden = !cursor_hidden;
        set_cursor_color(cursor_hidden ? 0 : 15);
    }
}

// returns state of joystick's buttons, if it is a time to process it
static uint8_t nespad_read() {
    uint8_t state = 0, state2 = 0;
    nespad_stat(&state, &state2);
    if (nespad_state_delay > 0) {
        if (state) --nespad_state_delay;
        else nespad_state_delay = 0;
        return 0;
    }
    if (state) nespad_state_delay = DPAD_STATE_DELAY;
    return state;
}

// for dialogs: returns char code, TAB - for an attempt to move left/right
static char wait_key() {
    key = 0;
    for (;;) {
        char c = getch_now();
        if (c) return c == CHAR_CODE_EOF ? CHAR_CODE_ESC : c;
        uint8_t k = key;
        key = 0;
        uint8_t pad = nespad_read();
        if (pad & DPAD_A) return CHAR_CODE_ENTER;
        if (pad & DPAD_B) return CHAR_CODE_ESC;
        if (k == KEY_LEFT || k == KEY_RIGHT || (pad & (DPAD_LEFT | DPAD_RIGHT | DPAD_SELECT))) return CHAR_CODE_TAB;
        blink_cursor();
        vTaskDelay(1);
    }
}

// ---------------------------------------- dialogs ----------------------------------------

static void m_box(const char* title, const line_t* lns, uint8_t n) {
    int width = MAX_WIDTH > 60 ? 60 : 40;
    const lines_t lines = { n, 2, (line_t*)lns };
    draw_box(pcs, (MAX_WIDTH - width) >> 1, 7, width, 10, title, &lines);
}

static void m_error(const char* txt, char* path, FRESULT res) {
    char t[16];
    snprintf(t, sizeof(t), "FRESULT: %d", res);
    const line_t lns[3] = {
        { -1, (char*)txt },
        { -1, tail(path, 38) },
        { -1, res == FR_TIMEOUT ? "Cancelled" : t }
    };
    m_box("Error", lns, 3);
    sleep_ms(2500);
}

static bool m_prompt(char* txt) {
    const line_t lns[1] = {
        { -1, txt },
    };
    m_box("Are you sure?", lns, 1);
    int x = (MAX_WIDTH >> 1) - 14;
    bool yes = true;
    for (;;) {
        draw_button(pcs, x, 12, 11, "Yes", yes);
        draw_button(pcs, x + 19, 12, 10, "No", !yes);
        char c = wait_key();
        if (c == CHAR_CODE_ENTER) return yes;
        if (c == CHAR_CODE_ESC) return false;
        if (c == CHAR_CODE_TAB) yes = !yes;
    }
}

static bool edit_name(const char* title, string_t* s_name) {
    int width = MAX_WIDTH - 8;
    int y = MAX_HEIGHT / 2 - 1;
    draw_panel(pcs, 2, y - 2, width + 4, 5, (char*)title, 0);
    for (;;) {
        char* visible = tail(s_name->p, width - 1);
        draw_label(pcs, 4, y, width, visible, true, true);
        graphics_set_con_pos(4 + strlen(visible), y);
        uint8_t c = wait_key();
        if (c == CHAR_CODE_ENTER) return s_name->size > 0;
        if (c == CHAR_CODE_ESC) return false;
        if (c == CHAR_CODE_BS && s_name->size) {
            string_resize(s_name, s_name->size - 1);
        } else if (c >= ' ' && s_name->size < MAX_PATH_LEN) {
            string_push_back_c(s_name, c);
        } else {
            blimp(10, 5);
        }
    }
}

static void no_selected_file() {
    static const line_t lns[1] = {
        { -1, "Pls. select some file for this action" },
    };
    m_box("Info", lns, 1);
    sleep_ms(1500);
    redraw_window();
}

static void m_info(uint8_t cmd) {
    static const line_t lns[] = {
        { 1, "It is Murmulator OS Commander" },
        { 1, "" },
        { 1, "Tab - other panel, Ins - mark" },
        { 1, "Left, Right - width of panels" },
        { 1, "Shift+F4 - new file" },
        { 1, "Shift+F5, F6 - in the same folder" },
        { 1, "Ctrl+Enter - insert file name" },
        { 1, "Alt+Enter - run from flash" },
        { 1, "Ctrl+O - show/hide console" },
        { 1, "Ctrl+R - reread folders" },
        { 1, "Alt+F10 - USB-drive on/off" }
    };
    const lines_t lines = { sizeof(lns) / sizeof(lns[0]), 1, (line_t*)lns };
    draw_box(pcs, 5, 2, MAX_WIDTH - 10, MAX_HEIGHT - 6, "Help", &lines);
    char c;
    do {
        c = wait_key();
    } while (c != CHAR_CODE_ENTER && c != CHAR_CODE_ESC);
    redraw_window();
}

// ---------------------------------------- files list ----------------------------------------

static file_info_t* new_file_info(const char* name, BYTE fattr) {
    size_t sz = strlen(name) + 1;
    file_info_t* res = (file_info_t*)malloc(sizeof(file_info_t) + sz);
    if (res) {
        strncpy(res->name, name, sz);
        res->fattr = fattr;
    }
    return res;
}

static void m_cleanup() {
    while (files_num) {
        free(files[--files_num]);
    }
    files_owner = 0;
    files_truncated = false;
}

static bool m_add_file(FILINFO* fi) {
    if (xPortGetFreeHeapSize() < MIN_FREE_HEAP + files_alloc * sizeof(file_info_t*)) return false;
    if (files_num == files_alloc) {
        file_info_t** p = (file_info_t**)malloc((files_alloc + 64) * sizeof(file_info_t*));
        if (!p) return false;
        if (files) {
            memcpy(p, files, files_num * sizeof(file_info_t*));
            free(files);
        }
        files = p;
        files_alloc += 64;
    }
    file_info_t* f = new_file_info(fi->fname, fi->fattrib);
    if (!f) return false;
    f->fsize = fi->fsize;
    f->fdate = fi->fdate;
    f->ftime = fi->ftime;
    files[files_num++] = f;
    return true;
}

static const char* ext(const char* s) {
    const char* res = "";
    for (const char* p = s; *p; ++p) {
        if (*p == '.' && p != s) res = p + 1;
    }
    return res;
}

static int m_comp(const void* pe1, const void* pe2) {
    const file_info_t* e1 = *((const file_info_t**)pe1);
    const file_info_t* e2 = *((const file_info_t**)pe2);
    int d = (e2->fattr & AM_DIR) - (e1->fattr & AM_DIR);
    if (d) return d; // folders first
    int by_name = strcmp(e1->name, e2->name);
    sort_type_t t = files_owner->sort_type;
    if (t <= BY_NAME_DESC) {
        d = by_name;
    } else if (t <= BY_EXT_DESC) {
        d = strcmp(ext(e1->name), ext(e2->name));
    } else if (t <= BY_SIZE_DESC) {
        if (!(e1->fattr & AM_DIR)) d = e1->fsize < e2->fsize ? 1 : e1->fsize > e2->fsize ? -1 : 0;
    } else {
        d = e1->fdate - e2->fdate;
        if (!d) d = e1->ftime - e2->ftime;
    }
    if (t & 1) d = -d; // _DESC
    return d ? d : by_name;
}

/// TODO: use swap/psram
// TODO: associations
static void collect_files(file_panel_desc_t* p) {
    if (files_owner == p) return; // already in RAM
    m_cleanup();
    DIR* pdir;
    while (!(pdir = opendir(p->s_path->p))) { // the folder may be removed, use the nearest existing one
        list_cleanup(p->marked);
        if (!cut_name(p->s_path)) break;
    }
    files_owner = p;
    if (!pdir) return;
    FILINFO* fi = (FILINFO*)malloc(sizeof(FILINFO));
    while (fi && f_readdir(pdir, fi) == FR_OK && fi->fname[0]) {
        if (!m_add_file(fi)) {
            files_truncated = true;
            break;
        }
    }
    free(fi);
    closedir(pdir);
    if (p->sort_type != BY_NOTHING && files_num > 1) {
        qsort(files, files_num, sizeof(file_info_t*), m_comp);
    }
}

static int parent_items(file_panel_desc_t* p) {
    return p->s_path->size > 1 ? 1 : 0; // ".."
}

// returns 0 for ".." or for an item out of the list
static file_info_t* get_item(file_panel_desc_t* p, int n) {
    n -= parent_items(p);
    return n >= 0 && n < files_num ? files[n] : 0;
}

static file_info_t* selected_file() {
    collect_files(psp);
    return get_item(psp, psp->sel);
}

// keep selected item in the list and on the screen
static void normalize(file_panel_desc_t* p) {
    int items = files_num + parent_items(p);
    int rows = LAST_FILE_LINE_ON_PANEL_Y;
    if (p->sel >= items) p->sel = items - 1;
    if (p->sel < 0) p->sel = 0;
    if (p->sel < p->top) p->top = p->sel - SCROLL_STEP + 1;
    if (p->sel >= p->top + rows) p->top = p->sel - rows + SCROLL_STEP;
    if (p->top > items - rows) p->top = items - rows;
    if (p->top < 0) p->top = 0;
}

static void select_name(const char* name) {
    collect_files(psp);
    for (int i = 0; i < files_num; ++i) {
        if (strcmp(files[i]->name, name) == 0) {
            psp->sel = i + parent_items(psp);
            return;
        }
    }
}

static node_t* find_marked(file_panel_desc_t* p, file_info_t* fp) {
    node_t* i = p->marked->first;
    while (i && strcmp(((file_info_t*)i->data)->name, fp->name)) i = i->next;
    return i;
}

static void draw_item(file_panel_desc_t* p, int n) {
    int width = p->width - 2;
    file_info_t* fp = get_item(p, n);
    char* name = fp ? fp->name : n < parent_items(p) ? ".." : "";
    bool selected = p == psp && n == p->sel && *name;
    if (selected) {
        name_max_off = strlen(name) - width;
        if (name_off > name_max_off) name_off = name_max_off;
        if (name_off < 0) name_off = 0;
        name += name_off;
    }
    bool is_marked = fp && find_marked(p, fp);
    if (is_marked) {
        cs.FOREGROUND_SELECTED_COLOR = 3;
        cs.FOREGROUND_FIELD_COLOR = 6;
        cs.HIGHLIGHTED_FIELD_COLOR = 14;
    }
    draw_label(pcs, p->left + 1, FIRST_FILE_LINE_ON_PANEL_Y + n - p->top, width, name, selected, !fp || (fp->fattr & AM_DIR));
    if (is_marked) {
        cs.FOREGROUND_SELECTED_COLOR = 0;
        cs.FOREGROUND_FIELD_COLOR = 7;
        cs.HIGHLIGHTED_FIELD_COLOR = 15;
    }
}

static void draw_field(const char* txt, int x, int y) {
    draw_text(txt, x, y, cs.FOREGROUND_FIELD_COLOR, cs.BACKGROUND_FIELD_COLOR);
}

static void draw_panel_bottom(file_panel_desc_t* p) {
    int width = p->width;
    __memset(line, 0xCD, width); // ═
    line[0]         = 0xC8; // ╚
    line[width - 1] = 0xBC; // ╝
    line[width]     = 0;
    draw_field(line, p->left, PANEL_LAST_Y);
    file_info_t* fp = get_item(p, p->sel);
    line[0] = 0;
    if (files_truncated) {
        snprintf(line, width - 1, " Low RAM: %d+ ", files_num);
    } else if (p->marked->size) {
        snprintf(line, width - 1, " Selected: %d ", (int)p->marked->size);
    } else if (!fp) {
        // nothing to show for ".."
    } else if (fp->fattr & AM_DIR) {
        snprintf(line, width - 1, " <DIR> ");
    } else {
        bool mb = fp->fsize > 100*1024*1024;
        bool kb = !mb && fp->fsize > 100*1024;
        unsigned sz = mb ? fp->fsize >> 20 : kb ? fp->fsize >> 10 : fp->fsize; // no __aeabi_llsr in API
        snprintf(line, width - 1, " %u %c ", sz, mb ? 'M' : kb ? 'K' : 'B');
    }
    draw_field(line, p->left + ((width - (int)strlen(line)) >> 1), PANEL_LAST_Y);
    int x = p->left + width - 1;
    draw_field(p->top ? "^" : "\xBA", x, FIRST_FILE_LINE_ON_PANEL_Y);
    draw_field(
        p->top + LAST_FILE_LINE_ON_PANEL_Y < files_num + parent_items(p) ? "v" : "\xBA", x, LAST_FILE_LINE_ON_PANEL_Y
    );
}

static void fill_panel(file_panel_desc_t* p) {
    if (hidePannels || !p->width) return;
    collect_files(p);
    normalize(p);
    snprintf(line, p->width - 3, "SD:%s", tail(p->s_path->p, p->width - 7));
    draw_panel(pcs, p->left, 0, p->width, PANEL_LAST_Y + 1, line, 0);
    for (int i = 0; i < LAST_FILE_LINE_ON_PANEL_Y; ++i) {
        draw_item(p, p->top + i);
    }
    draw_panel_bottom(p);
    if (p == psp) {
        set_var(CD, psp->s_path->p);
        draw_cmd_line();
    }
}

static void redraw_panels() {
    int left_width = (MAX_WIDTH * (psp == left_panel ? active_width : 4 - active_width)) >> 2;
    left_panel->width = left_width;
    right_panel->left = left_width;
    right_panel->width = MAX_WIDTH - left_width;
    fill_panel(psp == left_panel ? right_panel : left_panel);
    fill_panel(psp); // should be the last one, to keep its list of files in RAM
}

static void reread_folders() {
    m_cleanup();
    redraw_panels();
}

static void redraw_window() {
    reread_folders();
    bottom_line();
}

// ---------------------------------------- navigation ----------------------------------------

static void reset_long_name() {
    name_tick = time_us_32() + 2000000;
    if (name_off) {
        name_off = 0;
        draw_item(psp, psp->sel);
    }
}

static void scroll_long_name() {
    if (hidePannels || files_owner != psp || name_max_off <= 0) return;
    uint32_t now = time_us_32();
    if ((int32_t)(now - name_tick) < 0) return;
    if (name_off >= name_max_off) {
        reset_long_name();
        return;
    }
    ++name_off;
    name_tick = now + (name_off == name_max_off ? 3000000 : 150000);
    draw_item(psp, psp->sel);
}

static void move_selection(int d) {
    collect_files(psp);
    int prev = psp->sel;
    int top = psp->top;
    psp->sel += d;
    normalize(psp);
    if (top != psp->top) {
        fill_panel(psp);
        return;
    }
    draw_item(psp, prev);
    draw_item(psp, psp->sel);
    draw_panel_bottom(psp);
}

static void folder_changed() {
    list_cleanup(psp->marked);
    m_cleanup();
    psp->sel = psp->top = 0;
}

static void go_to_parent() {
    string_t* s_name = new_string_cc(name_only(psp->s_path));
    cut_name(psp->s_path);
    folder_changed();
    select_name(s_name->p);
    delete_string(s_name);
    fill_panel(psp);
}

static void switch_panel() {
    psp = psp == left_panel ? right_panel : left_panel;
    redraw_panels();
}

static void change_panel_width(uint8_t k) {
    bool wider = (psp == left_panel) == (k == KEY_RIGHT);
    if (wider) active_width = active_width == 4 ? 2 : active_width + 1;
    else active_width = active_width == 1 ? 2 : active_width - 1;
    redraw_panels();
}

static void m_mark() {
    file_info_t* fp = selected_file();
    if (fp) {
        node_t* i = find_marked(psp, fp);
        if (i) list_erase_node(psp->marked, i);
        else if ((fp = new_file_info(fp->name, fp->fattr))) list_push_back(psp->marked, fp);
    }
    move_selection(1);
}

static void m_sort(uint8_t cmd) {
    static const uint8_t types[] = { BY_NAME_ASC, BY_EXT_ASC, 0, BY_SIZE_ASC, BY_NOTHING, BY_DATE_ASC }; // F3 - F8
    uint8_t t = types[cmd - 2];
    file_info_t* fp = selected_file();
    string_t* s_name = new_string_cc(fp ? fp->name : "");
    psp->sort_type = psp->sort_type != t ? t : t == BY_NOTHING ? BY_NAME_ASC : t + 1; // second time - _DESC
    m_cleanup();
    select_name(s_name->p);
    delete_string(s_name);
    fill_panel(psp);
}

// ---------------------------------------- files operations ----------------------------------------

typedef FRESULT (*file_op_t)(const char* path, const char* dest, bool is_dir);

// returns true if user wants to cancel the operation
static bool progress(const char* path) {
    draw_label(pcs, 0, CMD_Y_POS, MAX_WIDTH, tail((char*)path, MAX_WIDTH), false, false);
    return getch_now() == CHAR_CODE_ESC;
}

static FRESULT for_each_file(const char* path, const char* dest, file_op_t op) {
    DIR* pdir = opendir(path);
    if (!pdir) return FR_NO_PATH;
    FRESULT res = FR_NOT_ENOUGH_CORE;
    FILINFO* fi = (FILINFO*)malloc(sizeof(FILINFO));
    string_t* s_path = new_string_v();
    string_t* s_dest = new_string_v();
    while (fi && (res = f_readdir(pdir, fi)) == FR_OK && fi->fname[0]) {
        construct_full_name(s_path, path, fi->fname);
        construct_full_name(s_dest, dest, fi->fname);
        res = op(s_path->p, s_dest->p, fi->fattrib & AM_DIR);
        if (res != FR_OK) break;
    }
    delete_string(s_dest);
    delete_string(s_path);
    free(fi);
    closedir(pdir);
    return res;
}

static FRESULT m_delete(const char* path, const char* dest, bool is_dir) {
    if (progress(path)) return FR_TIMEOUT;
    FRESULT res = is_dir ? for_each_file(path, dest, m_delete) : FR_OK;
    return res == FR_OK ? f_unlink(path) : res;
}

static FRESULT m_copy(const char* path, const char* dest, bool is_dir) {
    if (progress(path)) return FR_TIMEOUT;
    if (is_dir) {
        FRESULT res = f_mkdir(dest);
        return res == FR_OK ? for_each_file(path, dest, m_copy) : res;
    }
    UINT sz = xPortGetFreeHeapSize() > MIN_FREE_HEAP * 2 ? 4096 : 512;
    FIL* f1 = (FIL*)malloc(sizeof(FIL) * 2 + sz);
    if (!f1) return FR_NOT_ENOUGH_CORE;
    FIL* f2 = f1 + 1;
    uint8_t* buff = (uint8_t*)(f2 + 1);
    FRESULT res = f_open(f1, path, FA_READ);
    if (res != FR_OK) goto e1;
    if (f_open(f2, dest, FA_READ) == FR_OK) { // the same file may have several names, so compare its clusters
        bool same = f1->obj.sclust && f1->obj.sclust == f2->obj.sclust;
        f_close(f2);
        if (same) {
            res = FR_EXIST;
            goto e2;
        }
    }
    res = f_open(f2, dest, FA_WRITE | FA_CREATE_ALWAYS);
    if (res != FR_OK) goto e2;
    UINT br, bw;
    do {
        res = f_read(f1, buff, sz, &br);
        if (res != FR_OK) break;
        res = f_write(f2, buff, br, &bw);
        if (res == FR_OK && bw != br) res = FR_DENIED; // no more space
        if (res == FR_OK && getch_now() == CHAR_CODE_ESC) res = FR_TIMEOUT;
    } while (res == FR_OK && br == sz);
    {
        FRESULT r = f_close(f2);
        if (res == FR_OK) res = r;
    }
    if (res != FR_OK) f_unlink(dest); // do not leave a part of the file
e2:
    f_close(f1);
e1:
    free(f1);
    return res;
}

static FRESULT m_move(const char* path, const char* dest, bool is_dir) {
    return f_rename(path, dest);
}

static bool is_dir(const char* path) {
    DIR* d = opendir(path);
    closedir(d);
    return d;
}

// is the path placed somewhere in the folder (or the same)?
static bool is_inside(const char* path, const char* folder) {
    DIR* d = opendir(folder);
    if (!d) return false;
    DWORD sclust = d->obj.sclust;
    closedir(d);
    bool res = false;
    string_t* s = new_string_cc(path);
    do {
        d = opendir(s->p);
        if (d) {
            res = d->obj.sclust == sclust;
            closedir(d);
        }
    } while (!res && cut_name(s));
    delete_string(s);
    return res;
}

// apply the operation to all of marked files, or to the selected one (if nothing is marked)
static void process_files(file_op_t op, const char* title, file_panel_desc_t* dsp) {
    if (hidePannels) return;
    size_t cnt = psp->marked->size;
    file_info_t* fp = selected_file();
    if (!cnt && !fp) {
        no_selected_file();
        return;
    }
    string_t* s_path = new_string_v();
    string_t* s_to = new_string_v();
    string_t* s_dest = new_string_cc(dsp ? dsp->s_path->p : "");
    char t[48];
    bool confirmed;
    if (cnt) snprintf(t, sizeof(t), "%s %d files%s", title, (int)cnt, dsp ? " to" : "?");
    else snprintf(t, sizeof(t), "%s %s%s", title, fp->fattr & AM_DIR ? "folder" : "file", dsp ? " to" : ":");
    if (dsp) {
        if (!cnt) add_name(s_dest, fp->name);
        confirmed = edit_name(t, s_dest);
    } else {
        string_replace_cs(s_path, t);
        if (!cnt) {
            string_push_back_c(s_path, ' ');
            string_push_back_cc(s_path, fp->name);
        }
        confirmed = m_prompt(s_path->p);
    }
    if (confirmed) {
        bool to_folder = cnt || ends_with_slash(s_dest) || (dsp && !(fp->fattr & AM_DIR) && is_dir(s_dest->p));
        node_t* i = psp->marked->first;
        do {
            if (i) fp = (file_info_t*)i->data;
            construct_full_name(s_path, psp->s_path->p, fp->name);
            string_replace_ss(s_to, s_dest);
            if (to_folder) add_name(s_to, fp->name);
            bool folder = fp->fattr & AM_DIR;
            FRESULT res = dsp && folder && is_inside(s_to->p, s_path->p) ? FR_INVALID_NAME : op(s_path->p, s_to->p, folder);
            if (res != FR_OK) {
                snprintf(t, sizeof(t), "%s - failed:", title);
                m_error(t, s_path->p, res);
                break;
            }
            if (i) {
                node_t* next = i->next;
                list_erase_node(psp->marked, i);
                i = next;
            }
        } while (i);
        m_cleanup();
        if (dsp == psp) select_name(name_only(s_to));
    }
    delete_string(s_dest);
    delete_string(s_to);
    delete_string(s_path);
    redraw_window();
}

static file_panel_desc_t* other_panel() {
    return psp == left_panel ? right_panel : left_panel;
}

static void m_delete_file(uint8_t cmd) {
    process_files(m_delete, "Remove", 0);
}

static void m_copy_file(uint8_t cmd) {
    process_files(m_copy, "Copy", (mods & MOD_SHIFT) ? psp : other_panel());
}

static void m_move_file(uint8_t cmd) {
    process_files(m_move, "Move", (mods & MOD_SHIFT) ? psp : other_panel());
}

static void m_mk_dir(uint8_t cmd) {
    if (hidePannels) return;
    string_t* s_dir = new_string_v();
    construct_full_name(s_dir, psp->s_path->p, "");
    if (edit_name("DIR NAME", s_dir)) {
        FRESULT res = f_mkdir(s_dir->p);
        if (res != FR_OK) m_error("Unable to create folder:", s_dir->p, res);
        m_cleanup();
        select_name(name_only(s_dir));
    }
    delete_string(s_dir);
    redraw_window();
}

// ---------------------------------------- commands ----------------------------------------

static void restore_console() {
    op_console(ctx, f_read, FA_READ);
    cmd_rows = 0;
}

// It is drawn over the screen (not printed to the console), so it is not a part of the saved console.
// There is one line for it under the panels, but it may use more lines, when panels are hidden.
static void draw_cmd_line() {
    char* cd = get_ctx_var(ctx, CD);
    if (!cd) cd = "NULL";
    uint32_t cdl = strlen(cd) + 2;
    uint32_t total = cdl + 2 + s_cmd->size; // [cd]> cmd
    uint32_t rows = 1;
    while (hidePannels && rows * MAX_WIDTH <= total && rows <= CMD_Y_POS) ++rows;
    if (rows < cmd_rows) {
        restore_console(); // some lines are not required for now
        bottom_line(); // it will return there
        return;
    }
    cmd_rows = rows;
    uint32_t y = CMD_Y_POS - rows + 1;
    uint32_t x = 0;
    uint32_t cells = rows * MAX_WIDTH;
    uint32_t n = total < cells ? 0 : total - cells + 1; // the end of line and cursor should be visible
    uint8_t color = 13;
    char t[2] = { n ? '<' : '[', 0 };
    for (; cells; --cells) {
        draw_text(t, x, y, color, cs.BACKGROUND_CMD_COLOR);
        if (n == total) graphics_set_con_pos(x, y);
        ++n;
        t[0] = n < cdl - 1 ? cd[n - 1] : n < cdl ? ']' : n == cdl ? '>' : n < cdl + 2 || n >= total ? ' ' : s_cmd->p[n - cdl - 2];
        if (n >= cdl) color = cs.FOREGROUND_CMD_COLOR;
        if (++x == MAX_WIDTH) {
            x = 0;
            ++y;
        }
    }
    graphics_set_con_color(cs.FOREGROUND_CMD_COLOR, cs.BACKGROUND_CMD_COLOR);
}

// print it to the console
static void echo_cmd_line() {
    for (uint32_t i = 0; i < MAX_WIDTH; ++i) {
        draw_text(" ", i, CMD_Y_POS, cs.FOREGROUND_CMD_COLOR, cs.BACKGROUND_CMD_COLOR);
    }
    graphics_set_con_pos(0, CMD_Y_POS);
    graphics_set_con_color(13, 0);
    FIL* e = get_stderr(); // TODO: direct draw?
    char* cd = get_ctx_var(ctx, CD);
    fprintf(e, "[%s]", cd ? cd : "NULL");
    graphics_set_con_color(cs.FOREGROUND_CMD_COLOR, cs.BACKGROUND_CMD_COLOR);
    fprintf(e, "> %s\n", s_cmd->p);
}

static void cmd_enter() {
    bool ff = mods & MOD_ALT;
    if (cmd_enter_helper(ctx, s_cmd)) {
        ctx->forse_flash = ff; // Alt+Enter was pressed
        mark_to_exit_flag = true;
        return;
    }
    string_resize(s_cmd, 0);
    draw_cmd_line();
}

static void add_file_to_cmd(const char* name) {
    string_t* s = new_string_v();
    construct_full_name(s, psp->s_path->p, name);
    bool q = needs_quotes(s->p);
    if (q) string_push_back_c(s_cmd, '"');
    string_push_back_cs(s_cmd, s);
    if (q) string_push_back_c(s_cmd, '"');
    delete_string(s);
}

static void run_with(const char* app, const char* name) {
    string_replace_cs(s_cmd, app);
    add_file_to_cmd(name);
    cmd_enter();
}

static void enter_pressed() {
    bool ctrl = mods & MOD_CTRL;
    if (s_cmd->size && !ctrl) {
        cmd_enter();
        return;
    }
    if (hidePannels) return;
    file_info_t* fp = selected_file();
    if (!fp) {
        if (parent_items(psp)) go_to_parent();
        return;
    }
    if (fp->fattr & AM_DIR) {
        add_name(psp->s_path, fp->name);
        folder_changed();
        fill_panel(psp);
        return;
    }
    if (ctrl) {
        add_file_to_cmd(fp->name);
        string_push_back_c(s_cmd, ' ');
        draw_cmd_line();
        return;
    }
    const char* os = fp->name;
    if (strlen(os) > 5 && os[4] == '-') os += 5; // <board>-, like m1p1-
    bool is_os = strncmp(os, "murmulator-os-", 14) == 0 && has_ext(fp->name, ".uf2");
    run_with(is_os ? "os_update " : has_ext(fp->name, ".wav") ? "wav " : has_ext(fp->name, ".bas") ? "basic " : "", fp->name);
}

static void run_for_selected(const char* app) {
    if (hidePannels) return;
    file_info_t* fp = selected_file();
    if (!fp) no_selected_file();
    else if (fp->fattr & AM_DIR) enter_pressed();
    else run_with(app, fp->name);
}

static void m_view(uint8_t cmd) {
    run_for_selected("mcview ");
}

static void m_edit(uint8_t cmd) {
    run_for_selected("mcedit ");
}

static void m_new(uint8_t cmd) {
    if (hidePannels) return;
    string_t* s_file = new_string_v();
    file_info_t* fp = selected_file();
    construct_full_name(s_file, psp->s_path->p, fp && !(fp->fattr & AM_DIR) ? fp->name : "");
    if (edit_name("FILE NAME", s_file) && !ends_with_slash(s_file)) {
        string_replace_cs(s_cmd, "mcedit \"");
        string_push_back_cs(s_cmd, s_file);
        string_push_back_c(s_cmd, '"');
        cmd_enter();
    }
    delete_string(s_file);
    redraw_window();
}

static void cmd_history(int d) {
    if (cmd_history_idx == -2 && d > 0) cmd_history_idx = -1;
    int idx = 0;
    for (int i = 0; i < 2; ++i) { // the line after the last one is empty, skip it
        cmd_history_idx += d;
        string_resize(s_cmd, 0);
        idx = history_steps(ctx, cmd_history_idx, s_cmd);
        if (cmd_history_idx < 0 || cmd_history_idx > idx) cmd_history_idx = idx;
        if (s_cmd->size || d > 0) break;
    }
    draw_cmd_line();
}

static void cmd_backspace() {
    if (s_cmd->size) {
        string_resize(s_cmd, s_cmd->size - 1);
        draw_cmd_line();
    } else if (hidePannels || !parent_items(psp)) {
        blimp(10, 5);
    } else {
        go_to_parent();
    }
}

static void handle_tab_pressed() {
    if (hidePannels) {
        // cmd_tab prints to the console, keep it inside of the area of the command line
        cmd_tab(ctx, s_cmd);
        bottom_line();
        return;
    }
    switch_panel();
}

static void hide_pannels() {
    hidePannels = !hidePannels;
    if (hidePannels) {
        restore_console();
        bottom_line();
    } else {
        cmd_rows = 0;
        redraw_window();
    }
}

static void turn_usb(uint8_t cmd) {
    usb_driver(tud_msc_ejected());
}

static void mark_to_exit(uint8_t cmd) {
    FIL* f = (FIL*)malloc(sizeof(FIL));
    if (f && f_open(f, "/.firmware", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
        UINT bw;
        f_write(f, "F10", 3, &bw);
        f_close(f);
    }
    free(f);
    mark_to_exit_flag = true;
    reboot_requested = true;
}

// ---------------------------------------- F1 - F10 ----------------------------------------

typedef struct fn_btn {
    char name[7];
    void (*action)(uint8_t);
} fn_btn_t;

#define BTNS_COUNT 10
static const fn_btn_t fn_btns[4][BTNS_COUNT] = {
    {
        { " Help ", m_info },
        { "      ", 0 },
        { " View ", m_view },
        { " Edit ", m_edit },
        { " Copy ", m_copy_file },
        { " Move ", m_move_file },
        { " MkDir", m_mk_dir },
        { " Del  ", m_delete_file },
        { "      ", 0 },
        { " Exit ", mark_to_exit }
    }, { // Alt
        { "      ", 0 },
        { "      ", 0 },
        { " View ", m_view },
        { " Edit ", m_edit },
        { " Copy ", m_copy_file },
        { " Move ", m_move_file },
        { "      ", 0 },
        { " Del  ", m_delete_file },
        { "      ", 0 },
        { " USB  ", turn_usb }
    }, { // Ctrl
        { "      ", 0 },
        { "      ", 0 },
        { " Name ", m_sort },
        { " Ext  ", m_sort },
        { "      ", 0 },
        { " Size ", m_sort },
        { " Usrot", m_sort },
        { " Date ", m_sort },
        { "      ", 0 },
        { "      ", 0 }
    }, { // Shift
        { " Help ", m_info },
        { "      ", 0 },
        { " View ", m_view },
        { " Edit.", m_new },
        { " Copy.", m_copy_file },
        { " Move.", m_move_file },
        { " MkDir", m_mk_dir },
        { " Del  ", m_delete_file },
        { "      ", 0 },
        { " Exit ", mark_to_exit }
    }
};

static const fn_btn_t* actual_fn_btns() {
    return fn_btns[(mods & MOD_ALT) ? 1 : (mods & MOD_CTRL) ? 2 : (mods & MOD_SHIFT) ? 3 : 0];
}

static void bottom_line() {
    drawn_mods = mods;
    const fn_btn_t* btn = actual_fn_btns();
    bool narrow = MAX_WIDTH < 80;
    uint32_t width = narrow ? 5 : MAX_WIDTH < 100 ? 7 : 8;
    uint32_t x = 0;
    for (uint32_t i = 0; i < 12 && x + width < MAX_WIDTH; ++i, x += width) {
        char mark[3] = { i < 9 ? ' ' : '1', i < 9 ? '1' + i : '0' + i - 9, 0 };
        draw_text(mark + narrow, x, F_BTN_Y_POS, cs.FOREGROUND_F1_12_COLOR, cs.BACKGROUND_F1_12_COLOR);
        const char* name = i >= BTNS_COUNT ? "      " : btn[i].action == turn_usb && !tud_msc_ejected() ? " UnUSB" : btn[i].name;
        draw_text(
            name + (MAX_WIDTH < 100), x + (narrow ? 1 : 2), F_BTN_Y_POS, cs.FOREGROUND_F_BTN_COLOR, cs.BACKGROUND_F_BTN_COLOR
        );
    }
    for (; x < MAX_WIDTH; ++x) {
        draw_text(" ", x, F_BTN_Y_POS, cs.FOREGROUND_F1_12_COLOR, cs.BACKGROUND_F1_12_COLOR);
    }
    draw_cmd_line();
}

// ---------------------------------------- main ----------------------------------------

typedef struct {
    uint32_t magic;
    struct {
        int sel;
        int top;
        sort_type_t sort_type;
        uint32_t path_len;
    } p[2];
    bool right;
    bool hidden;
    uint8_t active_width;
} mc_rc_t;

// save state (or restore it)
static void op_rc(bool save) {
    char* tmp = get_ctx_var(ctx, TEMP);
    char* mc_rc_file = concat(tmp ? tmp : "", _mc_rc);
    FIL* f = (FIL*)malloc(sizeof(FIL));
    mc_rc_t rc;
    UINT b;
    if (!f || f_open(f, mc_rc_file, save ? FA_CREATE_ALWAYS | FA_WRITE : FA_READ) != FR_OK) goto r;
    if (save) {
        rc.magic = MC_RC_MAGIC;
        rc.right = psp == right_panel;
        rc.hidden = hidePannels;
        rc.active_width = active_width;
    } else if (f_read(f, &rc, sizeof(rc), &b) != FR_OK || b != sizeof(rc) || rc.magic != MC_RC_MAGIC) {
        goto e;
    }
    for (int i = 0; i < 2; ++i) {
        file_panel_desc_t* p = &panels[i];
        if (save) {
            rc.p[i].sel = p->sel;
            rc.p[i].top = p->top;
            rc.p[i].sort_type = p->sort_type;
            rc.p[i].path_len = p->s_path->size;
        } else {
            uint32_t len = rc.p[i].path_len;
            if (!len || len > MAX_PATH_LEN) goto e;
            string_resize(p->s_path, len);
            if (f_read(f, p->s_path->p, len, &b) != FR_OK || b != len) {
                string_replace_cs(p->s_path, "/");
                goto e;
            }
            p->sel = rc.p[i].sel;
            p->top = rc.p[i].top;
            if (rc.p[i].sort_type <= BY_NOTHING) p->sort_type = rc.p[i].sort_type;
        }
    }
    if (save) {
        f_write(f, &rc, sizeof(rc), &b);
        for (int i = 0; i < 2; ++i) {
            f_write(f, panels[i].s_path->p, panels[i].s_path->size, &b);
        }
    } else {
        if (rc.right) psp = right_panel;
        hidePannels = rc.hidden;
        if (rc.active_width >= 1 && rc.active_width <= 4) active_width = rc.active_width;
    }
e:
    f_close(f);
r:
    free(f);
    free(mc_rc_file);
}

// current directory may be changed by a command, while mc was not in RAM
static void apply_changed_cd() {
    char* cd = get_ctx_var(ctx, CD);
    char* prev = get_ctx_var(ctx, MC_CD);
    if (!cd || !prev || strcmp(cd, prev) == 0) return;
    string_t* s = psp->s_path;
    string_replace_cs(s, "/");
    string_push_back_cc(s, is_slash(*cd) ? cd + 1 : cd);
    for (uint32_t i = 0; i < s->size; ++i) {
        if (s->p[i] == '\\') s->p[i] = '/';
    }
    while (s->size > 1 && ends_with_slash(s)) string_resize(s, s->size - 1);
    psp->sel = psp->top = 0;
}

static void process_key(char c, uint8_t k) {
    if (k >= KEY_F1 && k <= KEY_F10) {
        uint8_t n = k - KEY_F1;
        const fn_btn_t* btn = &actual_fn_btns()[n];
        if (btn->action) btn->action(n);
    } else if (k && !hidePannels) {
        int page = LAST_FILE_LINE_ON_PANEL_Y - 1;
        if (k == KEY_LEFT || k == KEY_RIGHT) change_panel_width(k);
        else if (k == KEY_INS) m_mark();
        else if (k == KEY_PG_UP) move_selection(-page);
        else if (k == KEY_PG_DN) move_selection(page);
        else if (k == KEY_HOME) move_selection(-0x10000);
        else if (k == KEY_END) move_selection(0x10000);
    }
    if (!c || mark_to_exit_flag) return;
    if (c == CHAR_CODE_UP || c == CHAR_CODE_DOWN) {
        int d = c == CHAR_CODE_UP ? -1 : 1;
        if (hidePannels) cmd_history(d);
        else move_selection(d);
    }
    else if (c == CHAR_CODE_BS) cmd_backspace();
    else if (c == CHAR_CODE_TAB) handle_tab_pressed();
    else if (c == CHAR_CODE_ENTER) enter_pressed();
    else if (c == CHAR_CODE_ESC) {
        string_resize(s_cmd, 0);
        draw_cmd_line();
    }
    else if (mods & MOD_CTRL) {
        if (c == 'o' || c == 'O' || c == 0x99 /*Щ*/ || c == 0xE9 /*щ*/) hide_pannels();
        else if (c == 'r' || c == 'R' || c == 0x8A /*К*/ || c == 0xAA /*к*/) redraw_window();
    }
    else if ((uint8_t)c >= ' ' && c != CHAR_CODE_EOF) {
        string_push_back_c(s_cmd, c);
        draw_cmd_line();
    }
}

static void work_cycle() {
    while (!mark_to_exit_flag) {
        char c = getch_now();
        uint8_t k = key;
        if (k) key = 0;
        uint8_t pad = nespad_read();
        if ((pad & DPAD_START) && (pad & DPAD_SELECT)) {
            mark_to_exit(0);
            return;
        }
        if (pad & DPAD_UP) c = CHAR_CODE_UP;
        else if (pad & DPAD_DOWN) c = CHAR_CODE_DOWN;
        else if (pad & DPAD_B) {
            if ((pad & DPAD_SELECT) && tud_msc_ejected()) turn_usb(0);
        }
        else if (pad & DPAD_A) {
            if (pad & DPAD_SELECT) mods |= MOD_CTRL;
            c = CHAR_CODE_ENTER;
        }
        else if (pad & (DPAD_LEFT | DPAD_RIGHT)) c = CHAR_CODE_TAB;

        if (c || k) {
            reset_long_name();
            process_key(c, k);
            if (pad & DPAD_SELECT) mods &= ~MOD_CTRL;
            continue;
        }
        bool attached = !tud_msc_ejected();
        if (attached != usb_attached) {
            usb_attached = attached;
            if (!attached) {
                sleep_ms(50); // let the USB task to finish its work with SD-card
                redraw_window();
            }
            bottom_line();
        }
        if (drawn_mods != mods) bottom_line();
        scroll_long_name();
        blink_cursor();
        vTaskDelay(1);
    }
}

int main(void) {
    ctx = get_cmd_ctx();
    MAX_WIDTH = get_console_width();
    MAX_HEIGHT = get_console_height();
    F_BTN_Y_POS = MAX_HEIGHT - 1;
    CMD_Y_POS = F_BTN_Y_POS - 1;
    PANEL_LAST_Y = CMD_Y_POS - 1;
    LAST_FILE_LINE_ON_PANEL_Y = PANEL_LAST_Y - 1;
    line = malloc(MAX_WIDTH + 2);
    s_cmd = new_string_v();
    cmd_history_idx = -2;
    cmd_rows = 0;
    hidePannels = mark_to_exit_flag = reboot_requested = false;
    files_owner = 0;
    files = 0;
    files_num = files_alloc = 0;
    files_truncated = false;
    name_off = name_max_off = 0;
    name_tick = cursor_tick = time_us_32();
    cursor_hidden = false;
    pressed_fn = key = mods = drawn_mods = 0;
    usb_attached = !tud_msc_ejected();
    nespad_state_delay = DPAD_STATE_DELAY;
    active_width = 2;
    psp = left_panel;
    for (int i = 0; i < 2; ++i) {
        __memset(&panels[i], 0, sizeof(file_panel_desc_t));
        panels[i].s_path = new_string_cc("/");
        panels[i].marked = new_list_v(0, 0, 0);
    }
    op_console(ctx, (FRFpvUpU_ptr_t)f_write, FA_CREATE_ALWAYS | FA_WRITE);
    op_rc(false);
    apply_changed_cd();

    scancode_handler = get_scancode_handler();
    set_scancode_handler(scancode_handler_impl);
    redraw_window();
    work_cycle();
    set_scancode_handler(scancode_handler);

    op_rc(true);
    restore_console();
    show_logo(false);
    echo_cmd_line();
    set_cursor_color(7);
    set_var(MC_CD, get_ctx_var(ctx, CD));

    m_cleanup();
    free(files);
    for (int i = 0; i < 2; ++i) {
        delete_list(panels[i].marked);
        delete_string(panels[i].s_path);
    }
    delete_string(s_cmd);
    free(line);
    if (reboot_requested) {
        reboot_me();
    }
    return 0;
}
