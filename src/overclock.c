#include "overclock.h"
#include "graphics.h"
#include "cmd.h"
#include "nespad.h"
#include "psram_spi.h"
#include "sound.h"
#include "FreeRTOS.h"
#include "task.h"
#include <pico/stdlib.h>
#include <hardware/clocks.h>
#include <hardware/pll.h>
#include <hardware/structs/systick.h>

static uint32_t overclocking_khz = OVERCLOCKING * 1000; // requested
static uint32_t current_khz = 0;
static uint32_t vco = 0;
static uint32_t postdiv1 = 0;
static uint32_t postdiv2 = 0;

void set_overclocking(uint32_t khz) {
    overclocking_khz = khz;
}

uint32_t get_overclocking_khz() {
    return current_khz;
}

bool overclocking_pll(uint32_t _vco, uint32_t _postdiv1, uint32_t _postdiv2) {
    _vco -= _vco % (XOSC_KHZ * KHZ); // it is what PLL really does
    if (_vco < PICO_PLL_VCO_MIN_FREQ_KHZ * KHZ || _vco > PICO_PLL_VCO_MAX_FREQ_KHZ * KHZ ||
        _postdiv1 - 1 > 6 || _postdiv2 - 1 > 6
    ) {
        return false; // PLL is not started with such settings, it is a hang
    }
    psram_reclock(CPU_MAX_MHZ * 1000); // the slowest divider, an asynchronous write may be still in progress
    set_sys_clock_pll(_vco, _postdiv1, _postdiv2);
    vco = _vco;
    postdiv1 = _postdiv1;
    postdiv2 = _postdiv2;
    overclocking_khz = current_khz = _vco / (_postdiv1 * _postdiv2) / KHZ;
    // everything started on the old frequency should follow the new one
    graphics_reclock();
    sound_reclock();
    psram_reclock(current_khz);
    nespad_reclock(current_khz);
    if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) {
        systick_hw->rvr = clock_get_hz(clk_sys) / configTICK_RATE_HZ - 1;
        systick_hw->cvr = 0;
    }
    return true;
}

static bool set_khz(uint32_t khz) {
    uint v, pd1, pd2;
    return check_sys_clock_khz(khz, &v, &pd1, &pd2) && overclocking_pll(v, pd1, pd2);
}

/// Whole MHz PLL is able to provide: the closest to khz (dir = 0), the next (1) or the previous one (-1).
/// 0 - there is no such a frequency
static uint32_t find_khz(uint32_t khz, int dir) {
    uint32_t res = 0;
    uint32_t min_d = dir ? CPU_MAX_MHZ * 1000 : 5000;
    for (uint32_t pd = 2; pd <= 12; ++pd) { // postdiv1 * postdiv2
        if (pd == 11) continue;
        for (uint32_t v = 756; v <= 1596; v += 12) {
            const uint32_t mhz = v / pd;
            if (mhz * pd != v || mhz < CPU_MIN_MHZ || mhz > CPU_MAX_MHZ) continue;
            const int32_t diff = mhz * 1000 - khz;
            if (dir && diff * dir <= 0) continue;
            const uint32_t d = diff < 0 ? -diff : diff;
            if (d < min_d || (d == min_d && mhz * 1000 < res)) {
                min_d = d;
                res = mhz * 1000;
            }
        }
    }
    return res;
}

bool overclocking_apply(void) {
    const uint32_t khz = overclocking_khz;
    if (khz == current_khz || set_khz(khz) || set_khz(find_khz(khz, 0))) {
        return true;
    }
    overclocking_khz = current_khz;
    return false;
}

void overclocking_step(int dir) {
    set_khz(find_khz(current_khz, dir));
}

static void show_clock(void) {
    goutf("CPU: %lu.%lu MHz (vco: %lu MHz, pd1: %lu, pd2: %lu)\n",
          current_khz / 1000, current_khz / 100 % 10, vco / MHZ, postdiv1, postdiv2);
}

void overclocking_ex(uint32_t _vco, uint32_t _postdiv1, uint32_t _postdiv2) {
    if (overclocking_pll(_vco, _postdiv1, _postdiv2)) {
        show_clock();
    } else {
        fgoutf(get_stderr(), "Wrong PLL settings: vco: %lu MHz, pd1: %lu, pd2: %lu\n", _vco / MHZ, _postdiv1, _postdiv2);
    }
}

void overclocking() {
    const uint32_t khz = overclocking_khz;
    if (overclocking_apply()) {
        show_clock();
    } else {
        fgoutf(get_stderr(), "System clock of %lu kHz cannot be achieved\n", khz);
    }
}
