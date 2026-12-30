#include "m-os-api.h"

/// Decimal number, 0 - it is not a number, or it is too long
static uint32_t number(const char* s) {
    uint32_t res = 0;
    for (int i = 0; s[i]; ++i) {
        const uint32_t d = s[i] - '0';
        if (d > 9 || i > 3) return 0;
        res = res * 10 + d;
    }
    return res;
}

int main() {
    cmd_ctx_t* ctx = get_cmd_ctx();
    if (ctx->argc == 1) {
        overclocking();
        return 0;
    }
    const uint32_t mhz = number(ctx->argv[1]);
    if (ctx->argc == 2 && mhz >= 124 && mhz < 450) {
        set_overclocking(mhz * 1000);
        overclocking();
        if (get_overclocking_khz() != mhz * 1000) {
            printf("%d MHz cannot be achieved, the closest freq. is set\n", mhz);
        }
        return 0;
    }
    if (ctx->argc == 4) {
        const uint32_t div1 = number(ctx->argv[2]);
        const uint32_t div2 = number(ctx->argv[3]);
        const uint32_t div = div1 * div2;
        if (mhz >= 756 && mhz <= 1600 && div1 < 8 && div2 < 8 && mhz >= 124 * div && mhz < 450 * div) {
            overclocking_ex(mhz * 1000000, div1, div2);
            return 0;
        }
    }
    fgoutf(get_stderr(),
           "Unsupported options set. Use:\n"
           " - 'cpu' - show current settings;\n"
           " - 'cpu NNN' - set freq., NNN = 124 - 449 MHz;\n"
           " - 'cpu NNN1 N2 N3' - the same by PLL settings,\n"
           "    NNN1 - VCO freq., 756 - 1596 MHz, step 12 MHz,\n"
           "    N2, N3 - dividers, 1 - 7, like 'cpu 1512 4 1'\n");
    return 1;
}
