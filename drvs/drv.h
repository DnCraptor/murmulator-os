#pragma once
// Common part of the loadable video drivers.
// A driver is an application: `main` installs it and returns 0, after that it stays in RAM till reboot.
#include "m-os-api.h"

static graphics_state_t* st;
static graphics_driver_t base; // functions of the built-in driver
static graphics_driver_t drv; // the installed table

/// fills by words, it is not replaced by memset, so may be called from an interrupt
static void fill(uint8_t* p, uint32_t v32, uint32_t n) {
    for (; n && ((uint32_t)p & 3); --n) *p++ = v32;
    for (; n >= 4; n -= 4, p += 4) *(volatile uint32_t*)p = v32;
    for (; n; --n) *(volatile uint8_t*)p++ = v32;
}

/// for the code on the other core: time to leave the old handler
static void wait_us(uint32_t us) {
    volatile uint32_t* const timer = (volatile uint32_t*)0x40054028; // TIMERAWL
    const uint32_t start = *timer;
    while (*timer - start < us);
}

/// Changes size of the screen, false - there is not enough RAM, the old size is kept in this case (the picture is lost).
/// The picture should be turned off before the call
static bool set_screen(uint32_t width, uint32_t height, uint8_t bitness) {
    uint8_t* buffer = st->buffer;
    if (!st->lock_buffer) {
        const uint32_t size = (width * height * bitness) >> 3;
        const uint32_t old_size = (st->width * st->height * st->bitness) >> 3;
        uint8_t* const old = buffer;
        st->buffer = 0;
        buffer = xPortGetFreeHeapSize() > size + 1024 ? (uint8_t*)pvPortCalloc(size, 1) : 0;
        free(old);
        if (!buffer && xPortGetFreeHeapSize() > size + 1024) {
            buffer = (uint8_t*)pvPortCalloc(size, 1);
        }
        if (!buffer) {
            if (old) st->buffer = (uint8_t*)pvPortCalloc(old_size, 1);
            return false;
        }
    }
    st->width = width;
    st->height = height;
    st->bitness = bitness;
    st->x = 0;
    st->y = 0;
    st->buffer = buffer;
    return true;
}

static void init_table(void);

static int install(int type) {
    if (get_cmd_ctx()) { // the code will be removed from RAM on exit
        gouta("It is a video driver. Set DRIVER in config.sys or name it vga.drv, hdmi.drv or rgb.drv to start with M-OS\n");
        return -1;
    }
    st = get_graphics_state();
    base = *get_graphics_driver();
    drv = base;
    init_table();
    return graphics_install_driver(&drv, type, 0) ? 0 : -2;
}
