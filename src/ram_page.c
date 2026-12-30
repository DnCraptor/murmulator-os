#include "ram_page.h"
#include "ff.h"
#include <pico.h>
#include <pico/stdlib.h>
#include <hardware/sync.h>
#include "FreeRTOS.h"
#include "task.h"
#include "graphics.h"
#include <string.h>

#define DIRTY 0x8000 // the page has changes, that are not in the file

static FIL file;
static char* path = 0;
static uint32_t _swap_size = 0; // 0 - swap is off
static uint32_t _swap_base_size = 0;
static uint32_t _swap_page_size = 0;
static uint32_t _swap_page_mask = 0;
static uint32_t _swap_pages = 0;
static uint8_t _swap_page_div = 0;

static uint8_t* RAM = 0;
static uint16_t* RAM_PAGES = 0; // DIRTY flag and number of the page in the file + 1, 0 - nothing is loaded

static uint32_t oldest_ram_page = 0;
static uint32_t last_ram_page = 0;
static uint32_t last_lba_page = 0; // number of the page in the file + 1, 0 - unknown

uint32_t swap_size() { return _swap_size; }
uint32_t swap_base_size() { return _swap_base_size; }
uint32_t swap_page_size() { return _swap_page_size; }
uint8_t* swap_base() { return RAM; }
uint32_t swap_pages() { return _swap_pages; }
uint16_t* swap_pages_base() { return RAM_PAGES; }

static void release_vram(void) {
    _swap_size = 0;
    swap_sclust = 0;
    last_lba_page = 0;
    f_close(&file);
    if (path) vPortFree(path);
    if (RAM) vPortFree(RAM);
    path = 0;
    RAM = 0;
    RAM_PAGES = 0;
    _swap_base_size = 0;
    _swap_page_size = 0;
    _swap_page_mask = 0;
    _swap_pages = 0;
}

static FRESULT open_vram(BYTE mode) {
    swap_sclust = 0;
    return f_open(&file, path, FA_READ | FA_WRITE | mode);
}

static FRESULT vram_block(uint32_t ram_page, uint32_t lba_page, bool write) {
    uint8_t* ram = RAM + (ram_page << _swap_page_div);
    FRESULT res;
    gpio_put(PICO_DEFAULT_LED_PIN, true);
    for (int i = 0;; ++i) {
        UINT done = 0;
        res = f_lseek(&file, (lba_page - 1) << _swap_page_div);
        if (res == FR_OK) {
            res = write ? f_write(&file, ram, _swap_page_size, &done) : f_read(&file, ram, _swap_page_size, &done);
            if (res == FR_OK && done != _swap_page_size) res = FR_INT_ERR;
        }
        if (res == FR_OK || i) break;
        // one more attempt: a file with an error should be opened again
        f_close(&file);
        if (open_vram(0) != FR_OK) break;
        swap_sclust = file.obj.sclust;
    }
    gpio_put(PICO_DEFAULT_LED_PIN, false);
    return res;
}

// Other tasks are stopped, to do not get two pages at the same place
static bool load_page(uint32_t addr32) {
    FRESULT res = FR_OK;
    vTaskSuspendAll();
    bool on = addr32 < _swap_size; // it can be switched off by the other task
    if (on) {
        const uint32_t lba_page = (addr32 >> _swap_page_div) + 1;
        uint32_t ram_page = 0;
        while (ram_page < _swap_pages && (RAM_PAGES[ram_page] & ~DIRTY) != lba_page) ++ram_page;
        if (ram_page == _swap_pages) { // rolling page usage
            ram_page = oldest_ram_page;
            const uint32_t old = RAM_PAGES[ram_page];
            if (old & DIRTY) res = vram_block(ram_page, old & ~DIRTY, true);
            if (res == FR_OK) res = vram_block(ram_page, lba_page, false);
            if (res == FR_OK) {
                RAM_PAGES[ram_page] = lba_page;
                oldest_ram_page = ram_page + 1 < _swap_pages ? ram_page + 1 : 0;
            } else {
                on = false;
                release_vram();
            }
        }
        if (on) {
            last_ram_page = ram_page;
            last_lba_page = lba_page;
        }
    }
    xTaskResumeAll();
    if (res != FR_OK) goutf("\nSD-card error, swap is off: FRESULT = %d\n", res);
    return on;
}

// Place of the address in SRAM, 0 - there is no such address.
// The page is not changed by other tasks till unlock_page(), so it should be fast.
static uint8_t* lock_page(uint32_t addr32, uint32_t size, uint32_t dirty, uint32_t* ints) {
    do {
        *ints = save_and_disable_interrupts();
        __compiler_memory_barrier();
        if (size > _swap_size || addr32 > _swap_size - size) {
            restore_interrupts(*ints);
            return 0;
        }
        if (last_lba_page == (addr32 >> _swap_page_div) + 1) {
            if (dirty) RAM_PAGES[last_ram_page] |= dirty;
            return RAM + (last_ram_page << _swap_page_div) + (addr32 & _swap_page_mask);
        }
        restore_interrupts(*ints);
    } while (load_page(addr32));
    return 0;
}

inline static void unlock_page(uint32_t ints) {
    __compiler_memory_barrier();
    restore_interrupts(ints);
}

inline static bool cross_page(uint32_t addr32, uint32_t size) {
    return (addr32 & _swap_page_mask) + size > _swap_page_size && size <= _swap_size && addr32 <= _swap_size - size;
}

uint8_t ram_page_read(uint32_t addr32) {
    uint32_t ints;
    const uint8_t* p = lock_page(addr32, 1, 0, &ints);
    if (!p) return 0;
    const uint32_t res = *p;
    unlock_page(ints);
    return res;
}

static uint32_t read_bytes(uint32_t addr32, uint32_t size) {
    uint32_t res = 0;
    while (size--) res = (res << 8) | ram_page_read(addr32 + size);
    return res;
}

uint16_t ram_page_read16(uint32_t addr32) {
    uint32_t ints;
    if (cross_page(addr32, 2)) return read_bytes(addr32, 2);
    const uint8_t* p = lock_page(addr32, 2, 0, &ints);
    if (!p) return 0;
    const uint32_t res = p[0] | (p[1] << 8);
    unlock_page(ints);
    return res;
}

uint32_t ram_page_read32(uint32_t addr32) {
    uint32_t ints;
    if (cross_page(addr32, 4)) return read_bytes(addr32, 4);
    const uint8_t* p = lock_page(addr32, 4, 0, &ints);
    if (!p) return 0;
    const uint32_t res = p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
    unlock_page(ints);
    return res;
}

void ram_page_write(uint32_t addr32, uint8_t value) {
    uint32_t ints;
    uint8_t* p = lock_page(addr32, 1, DIRTY, &ints);
    if (!p) return;
    *p = value;
    unlock_page(ints);
}

static void write_bytes(uint32_t addr32, uint32_t value, uint32_t size) {
    for (; size--; value >>= 8) ram_page_write(addr32++, value);
}

void ram_page_write16(uint32_t addr32, uint16_t value) {
    uint32_t ints;
    if (cross_page(addr32, 2)) {
        write_bytes(addr32, value, 2);
        return;
    }
    uint8_t* p = lock_page(addr32, 2, DIRTY, &ints);
    if (!p) return;
    p[0] = value;
    p[1] = value >> 8;
    unlock_page(ints);
}

void ram_page_write32(uint32_t addr32, uint32_t value) {
    uint32_t ints;
    if (cross_page(addr32, 4)) {
        write_bytes(addr32, value, 4);
        return;
    }
    uint8_t* p = lock_page(addr32, 4, DIRTY, &ints);
    if (!p) return;
    p[0] = value;
    p[1] = value >> 8;
    p[2] = value >> 16;
    p[3] = value >> 24;
    unlock_page(ints);
}

// A number with optional K or M, `def` - in case there is nothing, 0 - it is wrong
static uint32_t get_size(const char** s, uint32_t def) {
    const char* p = *s;
    while (*p == ' ') ++p;
    if (!*p) return def;
    uint32_t res = 0, shift = 0;
    for (; *p >= '0' && *p <= '9' && res < 100000000; ++p) res = res * 10 + *p - '0';
    if (*p == 'K' || *p == 'k') shift = 10;
    if (*p == 'M' || *p == 'm') shift = 20;
    if (shift) ++p;
    *s = p;
    return (*p && *p != ' ') || res > (0xFFFFFFFF >> shift) ? 0 : res << shift;
}

// "/tmp/pagefile.sys 1M 16K 4K": the file, its size, size of its part in SRAM and size of the page.
// The sizes can be omitted. "NO" - without swap.
uint32_t init_vram(const char* cfg) {
    release_vram();
    const char* s = cfg;
    while (*s && *s != ' ') ++s;
    const uint32_t len = s - cfg;
    if (len == 2 && (cfg[0] | 0x20) == 'n' && (cfg[1] | 0x20) == 'o') return 0;
    const uint32_t size = get_size(&s, 1 << 20);
    const uint32_t base = get_size(&s, 16 << 10);
    const uint32_t page = get_size(&s, 4 << 10);
    uint32_t div = 9;
    while (div < 15 && (1u << div) < page) ++div;
    while (*s == ' ') ++s;
    if (!len || *s || (1u << div) != page || !base || base > size || ((size | base) & (page - 1)) || (size >> div) >= DIRTY) {
        goutf("Wrong SWAP=%s\n", cfg);
        return 0;
    }
    path = (char*)pvPortMalloc(len + 1);
    RAM = (uint8_t*)pvPortMalloc(base + ((base >> div) << 1));
    if (!path || !RAM) {
        release_vram();
        return 0;
    }
    memcpy(path, cfg, len);
    path[len] = 0;
    RAM_PAGES = (uint16_t*)(RAM + base);
    memset(RAM_PAGES, 0, (base >> div) << 1);
    oldest_ram_page = 0;

    FRESULT res = open_vram(FA_CREATE_ALWAYS);
    if (res == FR_OK) {
        res = f_lseek(&file, size);
        if (res == FR_OK && f_tell(&file) != size) res = FR_DENIED; // no space
        if (res == FR_OK) res = f_sync(&file);
        if (res != FR_OK) {
            f_close(&file);
            f_unlink(path);
        }
    }
    if (res != FR_OK) {
        goutf("Unable to create %s: FRESULT = %d\n", path, res);
        release_vram();
        return 0;
    }
    swap_sclust = file.obj.sclust;
    _swap_base_size = base;
    _swap_page_size = page;
    _swap_page_mask = page - 1;
    _swap_page_div = div;
    _swap_pages = base >> div;
    _swap_size = size;
    return size;
}
