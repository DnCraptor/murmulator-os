#include "m-os-api.h"

int main() {
    cmd_ctx_t* ctx = get_cmd_ctx();
    if (ctx->argc == 1) {
        fgoutf(ctx->std_err, "Unable to change directoy to nothing\n");
        return 1;
    }
    if (ctx->argc > 2) {
        fgoutf(ctx->std_err, "Unable to change directoy to more than one target\n");
        return 1;
    }
    char* d = ctx->argv[1];
    DIR* dir = (DIR*)malloc(sizeof(DIR));
    FRESULT res = f_opendir(dir, d); // f_stat is not applicable to the root
    f_closedir(dir);
    free(dir);
    if (res != FR_OK) {
        fgoutf(ctx->std_err, "Unable to find directory: '%s'\n", d);
        return 1;
    }
    set_ctx_var(ctx, "CD", d);
    return 0;
}
