/*
 * Update of M-OS from its .uf2 file.
 *
 * M-OS is executed from the flash that is replaced there, so the whole image is read and checked first,
 * then it is written by the code below, that is located in RAM and uses nothing but the ROM of the chip.
 * There is no way back from this point, the board is restarted at the end.
 *
 * Only the flash of M-OS is written: the first sector (boot2) of the current version already starts M-OS,
 * and the installed firmware (if any) stays in place.
 */
#include "m-os-api.h"
#include "m-os-api-sdtfn.h"

#define SECTOR_SIZE 4096u
#define PAGE_SIZE 256u
#define OS_BASE 0x10FE0000u
#define OS_SECTORS 32u
#define SYS_TABLE_SECTOR (OS_SECTORS - 1)
#ifndef XIP_BASE // may be replaced by tests
#define XIP_BASE 0x10000000u
#define RAM_BASE 0x20000000u
#define ROM_BASE 0u
#define REG(addr) (*(volatile uint32_t*)(addr))
#define IRQ_OFF() __asm volatile ("cpsid i" : : : "memory")
#endif

#define PSM_FRCE_OFF 0x40010004u
#define PSM_WDSEL 0x40010008u
#define PSM_PROC1 (1u << 16)
#define WATCHDOG_CTRL 0x40058000u
#define WATCHDOG_SCRATCH4 0x4005801Cu
#define SET_ALIAS 0x2000u

typedef struct {
    uint32_t magicStart0;
    uint32_t magicStart1;
    uint32_t flags;
    uint32_t targetAddr;
    uint32_t payloadSize;
    uint32_t blockNo;
    uint32_t numBlocks;
    uint32_t familyID;
    uint8_t data[476];
    uint32_t magicEnd;
} UF2_Block_t;

typedef struct { // functions of the ROM
    void (*connect_flash)(void);
    void (*exit_xip)(void);
    void (*erase)(uint32_t offset, size_t size, uint32_t block_size, uint8_t block_cmd);
    void (*program)(uint32_t offset, const uint8_t* data, size_t size);
    void (*flush_cache)(void);
    void (*usb_boot)(uint32_t led_mask, uint32_t disable_mask);
} rom_t;

static FIL file;
static UF2_Block_t uf2;
static uint32_t* sectors[OS_SECTORS]; // NULL - the sector is not used by the new version
static uint32_t boot2[PAGE_SIZE / 4];
static rom_t rom;

static void* rom_func(char c1, char c2) {
    typedef void* (*lookup_t)(const uint16_t* table, uint32_t code);
    const uint16_t* p = (const uint16_t*)(ROM_BASE + 0x14);
    return ((lookup_t)(uintptr_t)p[2])((const uint16_t*)(uintptr_t)p[0], (uint32_t)c1 | ((uint32_t)c2 << 8));
}

static bool find_rom_functions(void) {
    rom.connect_flash = rom_func('I', 'F');
    rom.exit_xip = rom_func('E', 'X');
    rom.erase = rom_func('R', 'E');
    rom.program = rom_func('R', 'P');
    rom.flush_cache = rom_func('F', 'C');
    rom.usb_boot = rom_func('U', 'B');
    return rom.connect_flash && rom.exit_xip && rom.erase && rom.program && rom.flush_cache && rom.usb_boot;
}

/// Read the whole file. Returns description of the issue or NULL
static const char* load(uint32_t size) {
    static const char damaged[] = "The file is damaged";
    const uint32_t blocks = size / sizeof(UF2_Block_t);
    if (!blocks || size % sizeof(UF2_Block_t)) return damaged;
    for (uint32_t i = 0; i < blocks; ++i) {
        UINT br;
        if (f_read(&file, &uf2, sizeof(uf2), &br) != FR_OK || br != sizeof(uf2)) return "Unable to read the file";
        if (uf2.magicStart0 != 0x0A324655u || uf2.magicStart1 != 0x9E5D5157u || uf2.magicEnd != 0x0AB16F30u
         || uf2.blockNo != i || uf2.numBlocks != blocks || uf2.payloadSize != PAGE_SIZE || uf2.targetAddr % PAGE_SIZE
        ) return damaged;
        if (!(uf2.flags & 0x2000u) || uf2.familyID != 0xE48BFF56u) return "The file is not for RP2040";
        const uint32_t offset = uf2.targetAddr - OS_BASE;
        if (uf2.targetAddr < OS_BASE) { // boot2 and the sector after it, they are not replaced
            if (uf2.targetAddr >= 0x10000000u && uf2.targetAddr < 0x10002000u) continue;
            return "It is not M-OS";
        }
        if (offset >= OS_SECTORS * SECTOR_SIZE) return "It is not M-OS";
        uint32_t** ps = &sectors[offset / SECTOR_SIZE];
        if (!*ps) {
            *ps = (uint32_t*)pvPortMalloc(SECTOR_SIZE);
            if (!*ps) return "Not enough memory";
            memset(*ps, 0xFF, SECTOR_SIZE);
        }
        memcpy((uint8_t*)*ps + offset % SECTOR_SIZE, uf2.data, PAGE_SIZE);
    }
    const uint32_t* v = sectors[0];
    const uint32_t* t = sectors[SYS_TABLE_SECTOR];
    // stack and reset handler, then the first function of the system table
    if (!v || !t || v[0] < 0x20000000u || v[0] > 0x20042000u || !(v[1] & 1) || v[1] - OS_BASE >= OS_SECTORS * SECTOR_SIZE
     || !(t[0] & 1) || t[0] - OS_BASE >= OS_SECTORS * SECTOR_SIZE
    ) return "It is not M-OS";
    return NULL;
}

/// Nothing from M-OS (memcpy, printf, ...) is available there
static void __attribute__((noinline)) write_and_reboot(void) {
    IRQ_OFF();
    REG(PSM_FRCE_OFF + SET_ALIAS) = PSM_PROC1; // core#1 is executed from the flash too
    while (!(REG(PSM_FRCE_OFF) & PSM_PROC1));
    for (uint32_t attempt = 0, failed = 1; failed; ++attempt) {
        if (attempt == 3) {
            rom.usb_boot(0, 0); // to install M-OS as usually
            while (true);
        }
        failed = 0;
        for (uint32_t i = 0; i < OS_SECTORS; ++i) {
            const uint32_t* s = sectors[i];
            if (!s) continue;
            const uint32_t offset = OS_BASE - 0x10000000u + i * SECTOR_SIZE;
            const volatile uint32_t* f = (const volatile uint32_t*)(XIP_BASE + offset);
            uint32_t n = 0;
            while (n < SECTOR_SIZE / 4 && f[n] == s[n]) ++n;
            if (n == SECTOR_SIZE / 4) continue; // the same content
            rom.connect_flash();
            rom.exit_xip();
            rom.erase(offset, SECTOR_SIZE, 1u << 16, 0xD8);
            rom.program(offset, (const uint8_t*)s, SECTOR_SIZE);
            rom.flush_cache();
            ((void (*)(void))((uintptr_t)boot2 | 1))(); // return to the normal mode of reading
            for (n = 0; n < SECTOR_SIZE / 4; ++n) {
                if (f[n] != s[n]) failed = 1;
            }
        }
    }
    REG(WATCHDOG_SCRATCH4) = 0; // usual start
    REG(PSM_WDSEL) = 0x0001FFFCu; // all, but oscillators
    REG(WATCHDOG_CTRL + SET_ALIAS) = 1u << 31;
    while (true);
}

int main(void) {
    cmd_ctx_t* ctx = get_cmd_ctx();
    if (ctx->argc != 2) {
        fprintf(ctx->std_err, "Usage: os_update [m1p1-murmulator-os-*.uf2]\n");
        return 1;
    }
    if (f_open(&file, ctx->argv[1], FA_READ) != FR_OK) {
        fprintf(ctx->std_err, "Unable to open `%s` file.\n", ctx->argv[1]);
        return 1;
    }
    printf("Checking `%s`\n", ctx->argv[1]);
    const char* err = load(f_size(&file));
    f_close(&file);
    if (!err && ((uintptr_t)write_and_reboot < RAM_BASE || !find_rom_functions())) {
        err = "os_update should be started from RAM"; // [ALT]+[Enter] in mc places it to the flash
    }
    if (err) {
        fprintf(ctx->std_err, "ERROR: %s. M-OS is not changed.\n", err);
        for (uint32_t i = 0; i < OS_SECTORS; ++i) vPortFree(sectors[i]);
        return 1;
    }
    memcpy(boot2, (const void*)XIP_BASE, sizeof(boot2));
    printf("Writing M-OS, do not switch the power off.\nThe screen goes out for several seconds, then the board is restarted...\n");
    vTaskDelay(500);
    write_and_reboot();
    return 0;
}
