#include "hardfault.h"

#include <hardware/flash.h>
#include <pico/multicore.h>

uint32_t get_cpu_ram_size(void) {
    return 264u << 10; // RP2040
}

uint32_t get_cpu_flash_size(void) {
    uint8_t rx[4] = {0};
    get_cpu_flash_jedec_id(rx);
    return 1u << rx[3];
}

void get_cpu_flash_jedec_id(uint8_t _rx[4]) {
    static uint8_t rx[4] = {0};
    if (rx[0] == 0) {
        uint8_t tx[4] = {0x9f};
        multicore_lockout_start_blocking();
        const uint32_t ints = save_and_disable_interrupts();
        flash_do_cmd(tx, rx, 4);
        restore_interrupts(ints);
        multicore_lockout_end_blocking();
    }
    *(unsigned*)_rx = *(unsigned*)rx;
}
