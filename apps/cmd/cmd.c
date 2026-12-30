#include "m-os-api.h"
#include "m-os-api-sdtfn.h"

// #define DEBUG

static string_t* s_cmd = NULL;
static int cmd_history_idx; // -1 - after the last line

inline static void cmd_backspace() {
    if (s_cmd->size == 0) {
        blimp(10, 5);
        return;
    }
    string_resize(s_cmd, s_cmd->size - 1);
    gbackspace();
}

inline static void type_char(char c) {
    putc(c);
    string_push_back_c(s_cmd, c);
}

inline static void prompt(cmd_ctx_t* ctx) {
    const char* cd = get_ctx_var(ctx, "CD");
    graphics_set_con_color(13, 0);
    printf("[%s]", cd);
    graphics_set_con_color(7, 0);
    printf("$ ");
    string_resize(s_cmd, 0);
    cmd_history_idx = -1;
}

inline static bool cmd_enter(cmd_ctx_t* ctx) {
    putc('\n');
    if ( cmd_enter_helper(ctx, s_cmd) ) {
        return true;
    }
    prompt(ctx);
    return false;
}

inline static void cancel_entered() {
    while(s_cmd->size) {
        string_resize(s_cmd, s_cmd->size - 1);
        gbackspace();
    }
}

static void cmd_history(cmd_ctx_t* ctx, int d) {
    cancel_entered();
    if (cmd_history_idx < 0) {
        cmd_history_idx = history_steps(ctx, -1, s_cmd); // count of lines
        string_resize(s_cmd, 0);
    }
    if (cmd_history_idx || d > 0) cmd_history_idx += d; // stay on the first line
    history_steps(ctx, cmd_history_idx, s_cmd);
    if (!s_cmd->size) cmd_history_idx = -1;
    gouta(s_cmd->p);
}

int main(void) {
    show_logo(false);
    cmd_ctx_t* ctx = get_cmd_ctx();
    cleanup_ctx(ctx);
/*
    if (ctx->vars_num && ctx->vars) {
        for (size_t i = 0; i < ctx->vars_num; ++i) {
            printf("[%s][%s]\n", ctx->vars[i].key, ctx->vars[i].value);
        }
    }
*/
    s_cmd = new_string_v();
    prompt(ctx);
    while(1) {
        char c = getch();
        if (c) {
            if (c == CHAR_CODE_BS) cmd_backspace();
            else if (c == CHAR_CODE_UP) cmd_history(ctx, -1);
            else if (c == CHAR_CODE_DOWN) cmd_history(ctx, 1);
            else if (c == CHAR_CODE_TAB) cmd_tab(ctx, s_cmd);
            else if (c == CHAR_CODE_ESC) {
                blimp(15, 1);
                printf("\n");
                prompt(ctx);
            }
            else if (c == CHAR_CODE_ENTER) {
                if ( cmd_enter(ctx) ) {
                    delete_string(s_cmd);
                    //goutf("[%s]EXIT to exec, stage: %d\n", ctx->curr_dir, ctx->stage);
                    return 0;
                }
            }
            else if (c != CHAR_CODE_EOF) type_char(c);
        }
    }
}
