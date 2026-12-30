// Common part of psram, sram and swap: speed and errors of 8, 16 and 32-bit access
#pragma once
#include "m-os-api.h"
#include "m-os-api-timer.h"

enum { OK, NO_MEMORY, FAILED, INTERRUPTED };

typedef void (*wr_t)(uint32_t addr, uint32_t v);
typedef uint32_t (*rd_t)(uint32_t addr);

// `sz` should be a multiple of 512.
// The value depends on all of the bits of the address, so access to a wrong address is found too.
inline static __attribute__((always_inline)) int test(uint32_t base, uint32_t sz, uint32_t bits, wr_t wr, rd_t rd) {
    const uint32_t step = bits >> 3, shift = 32 - bits, dv = 0x9E3779B1 * step;
    printf("%2d-bit:", bits);
    for (int read = 0; read < 2; ++read) {
        uint32_t a = base, v = 0;
        const uint32_t begin = time_us_32();
        while (a - base < sz) {
            if (marked_to_exit) {
                printf("\nInterrupted\n");
                return INTERRUPTED;
            }
            const uint32_t end = a + 512;
            if (!read) {
                for (; a != end; a += step, v += dv) wr(a, v >> shift);
            } else for (; a != end; a += step, v += dv) {
                const uint32_t r = rd(a);
                if (r != v >> shift) {
                    printf("\nError at %Xh: %Xh instead of %Xh\n", a, r, v >> shift);
                    return FAILED;
                }
            }
        }
        const uint32_t us = time_us_32() - begin;
        printf(read ? ", read %.2f MBps\n" : " write %.2f", __ddu32_div(__ddu32_mul(1.0, sz), us));
    }
    return OK;
}

// `wr` and `rd` are the indexes of 8-bit functions in the system table, 16 and 32-bit ones are the next
inline static int test_api(uint32_t sz, uint32_t wr, uint32_t rd) {
    int res = OK;
    for (uint32_t i = 0; i < 3 && res == OK; ++i) {
        res = test(0, sz, 8 << i, (wr_t)_sys_table_ptrs[wr + i], (rd_t)_sys_table_ptrs[rd + i]);
    }
    return res;
}
