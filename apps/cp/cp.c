#include "m-os-api.h"

#define BUF_SIZE 512

enum { OK, NO_ARGS, NO_SOURCE, NO_TARGET, READ_ERROR, WRITE_ERROR, INTERRUPTED, NO_MEMORY };

int main(void) {
    marked_to_exit = false;
    cmd_ctx_t* ctx = get_cmd_ctx();
    if (ctx->argc < 3) {
        fgoutf(ctx->std_err, "Usage: %s <file1> <file2>\n", ctx->argv[0]);
        return NO_ARGS;
    }
    const char* from = ctx->argv[1];
    const char* to = ctx->argv[2];
    FIL* f1 = (FIL*)malloc(sizeof(FIL) * 2 + BUF_SIZE);
    if (!f1) {
        fgoutf(ctx->std_err, "Not enough memory\n");
        return NO_MEMORY;
    }
    FIL* f2 = f1 + 1;
    char* buf = (char*)(f2 + 1);
    int res = OK;
    if (f_open(f1, from, FA_READ) != FR_OK) {
        fgoutf(ctx->std_err, "Unable to open file: '%s'\n", from);
        res = NO_SOURCE;
        goto e1;
    }
    if (f_open(f2, to, FA_CREATE_NEW | FA_WRITE) != FR_OK) {
        fgoutf(ctx->std_err, "Unable to open file to write: '%s'\n", to);
        res = NO_TARGET;
        goto e2;
    }
    UINT rb, wb;
    do {
        if (marked_to_exit) res = INTERRUPTED;
        else if (f_read(f1, buf, BUF_SIZE, &rb) != FR_OK) res = READ_ERROR;
        else if (f_write(f2, buf, rb, &wb) != FR_OK || wb != rb) res = WRITE_ERROR; // or no more space
    } while (res == OK && rb == BUF_SIZE);
    if (f_close(f2) != FR_OK && res == OK) res = WRITE_ERROR; // the last part of data is written there
    if (res != OK) {
        f_unlink(to); // do not leave a part of the file
        if (res == INTERRUPTED) fgoutf(ctx->std_err, "Copying is interrupted\n");
        else fgoutf(ctx->std_err, "Unable to %s file: '%s'\n", res == READ_ERROR ? "read" : "write to", res == READ_ERROR ? from : to);
    }
e2:
    f_close(f1);
e1:
    free(f1);
    return res;
}
