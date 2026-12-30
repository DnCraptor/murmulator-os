#include "app.h"
#include "launcher.h"
#include <string.h>
#include <pico/stdlib.h>
#include <hardware/flash.h>
#include "FreeRTOS.h"
#include "task.h"
#include "ff.h"
#include "graphics.h"
#include "hardfault.h"

#define UF2_MAGIC_START0 0x0A324655u
#define UF2_MAGIC_START1 0x9E5D5157u
#define UF2_MAGIC_END 0x0AB16F30u
#define UF2_FLAG_NOT_MAIN_FLASH 0x00000001u
#define UF2_FLAG_FAMILY_ID 0x00002000u
#define UF2_FAMILY_RP2040 0xE48BFF56u

#define BOOT2_SIZE 256u
#define XIP_WINDOW_SIZE (16u << 20)

typedef struct {
    // 32 byte header
    uint32_t magicStart0;
    uint32_t magicStart1;
    uint32_t flags;
    uint32_t targetAddr;
    uint32_t payloadSize;
    uint32_t blockNo;
    uint32_t numBlocks;
    uint32_t fileSize; // or familyID;
    uint8_t data[476];
    uint32_t magicEnd;
} UF2_Block_t;

typedef struct {
    uint32_t blocks;
    uint32_t end; // offset after the last page
    bool standalone; // has own first sector, otherwise it is a "demo" M-OS application
    bool vectors;
    bool owner_handoff; // is able to work with an owner of the boot (see launcher.h)
} uf2_info_t;

extern uint32_t flash_size;
extern volatile bool reboot_is_requested;
extern int get_video_driver(void); // main.cpp

inline static uint32_t word_at(const uint8_t* p, uint32_t offset) {
    return *(const uint32_t*)(p + offset);
}

static bool read_block(FIL* pf, UF2_Block_t* uf2) {
    UINT br;
    return f_read(pf, uf2, sizeof(UF2_Block_t), &br) == FR_OK && br == sizeof(UF2_Block_t);
}

/// Check the whole file before the first erase. Returns description of the issue or NULL
static const char* check_uf2(FIL* pf, UF2_Block_t* uf2, uf2_info_t* info) {
    const FSIZE_t size = f_size(pf);
    const uint32_t limit = flash_size - (OS_FLASH_SIZE << 10); // M-OS itself
    memset(info, 0, sizeof(uf2_info_t));
    if (!size || (size % sizeof(UF2_Block_t)) || size > (FSIZE_t)flash_size * 2) {
        return "Unexpected size of the file";
    }
    info->blocks = size / sizeof(UF2_Block_t);
    for (uint32_t i = 0; i < info->blocks; ++i) {
        if (!read_block(pf, uf2)) {
            return "Unable to read the file";
        }
        if (uf2->magicStart0 != UF2_MAGIC_START0 || uf2->magicStart1 != UF2_MAGIC_START1 || uf2->magicEnd != UF2_MAGIC_END) {
            return "It is not an UF2 file";
        }
        if ((uf2->flags & UF2_FLAG_FAMILY_ID) && uf2->fileSize != UF2_FAMILY_RP2040) {
            return "It is not a firmware for RP2040";
        }
        if (uf2->blockNo != i || uf2->numBlocks != info->blocks ||
            uf2->payloadSize != FLASH_PAGE_SIZE || (uf2->flags & UF2_FLAG_NOT_MAIN_FLASH)
        ) {
            return "The UF2 file is damaged or not supported";
        }
        const uint32_t offset = uf2->targetAddr - XIP_BASE;
        if (uf2->targetAddr < XIP_BASE || offset >= XIP_WINDOW_SIZE || (offset % FLASH_PAGE_SIZE) || offset < info->end) {
            return "Unexpected address in the UF2 file";
        }
        if (offset >= limit) {
            return "The firmware occupies the flash of M-OS";
        }
        info->end = offset + FLASH_PAGE_SIZE;
        if (offset < FLASH_SECTOR_SIZE) {
            info->standalone = true;
        }
        if (offset == BOOT2_SIZE) {
            const uint32_t msp = word_at(uf2->data, 0);
            const uint32_t reset = word_at(uf2->data, 4);
            info->vectors = msp > SRAM_BASE && msp <= SRAM_END && (reset & 1) &&
                            reset > XIP_BASE && reset < XIP_BASE + limit;
        }
    }
    if (info->standalone && !info->vectors) {
        return "The firmware has no valid vectors table";
    }
    return NULL;
}

/// The first sector of a firmware: archive for the launcher, and own boot2 of M-OS in place
static bool flash_first_sector(uint8_t* buffer, uf2_info_t* info) {
    info->owner_handoff = info->end <= flash_size - LAUNCHER_RESERVED_SIZE && launcher_is_supported(buffer);
    if (info->owner_handoff) {
        uint32_t* last = (uint32_t*)(buffer + FLASH_SECTOR_SIZE - 4);
        const uint32_t original = *last;
        *last = LAUNCHER_ARCHIVE_MARKER;
        if (!flash_sector(buffer, flash_size - LAUNCHER_RESERVED_SIZE)) {
            return false;
        }
        *last = original;
    }
    //подмена загрузчика boot2 прошивки на записанный ранее
    memcpy(buffer, (const uint8_t*)XIP_BASE, BOOT2_SIZE);
    goutf("Replace loader @ offset 0\n");
    return flash_sector(buffer, 0);
}

static bool flash_uf2_sector(uint8_t* buffer, uint32_t offset, uint32_t pcts, uf2_info_t* info) {
    goutf("Erase and write to flash, offset: %ph (%d%%)\n", (void*)(uintptr_t)offset, (int)pcts);
    if (offset == 0) {
        return flash_first_sector(buffer, info);
    }
    if (info->standalone) {
        return flash_sector(buffer, offset);
    }
    flash_block(buffer, offset); // to be registered as used by application
    return memcmp((const void*)(XIP_BASE + offset), buffer, FLASH_SECTOR_SIZE) == 0;
}

static bool flash_uf2(FIL* pf, UF2_Block_t* uf2, uint8_t* buffer, uf2_info_t* info) {
    uint32_t sector = 0;
    for (uint32_t i = 0; i < info->blocks; ++i) {
        if (!read_block(pf, uf2)) {
            return false;
        }
        const uint32_t offset = uf2->targetAddr - XIP_BASE;
        const uint32_t next = offset & ~(FLASH_SECTOR_SIZE - 1);
        if (i == 0 || next != sector) {
            if (i != 0 && !flash_uf2_sector(buffer, sector, i * 100 / info->blocks, info)) {
                return false;
            }
            sector = next;
            memset(buffer, 0xFF, FLASH_SECTOR_SIZE);
        }
        memcpy(buffer + (offset - sector), uf2->data, FLASH_PAGE_SIZE);
    }
    if (!flash_uf2_sector(buffer, sector, 100, info)) {
        return false;
    }
    if (info->owner_handoff) {
        launcher_fill_manifest(buffer, get_video_driver());
        return flash_sector(buffer, flash_size - LAUNCHER_RESERVED_SIZE + FLASH_SECTOR_SIZE);
    }
    return true;
}

bool flash_firmware(const char* pathname, bool standalone_only) {
    FIL* pf = (FIL*)pvPortMalloc(sizeof(FIL));
    if (FR_OK != f_open(pf, pathname, FA_READ)) {
        goutf("ERROR: Unable to open file: '%s'\n", pathname);
        vPortFree(pf);
        return false;
    }
    flash_size = get_cpu_flash_size();
    goutf("Checking firmware: '%s'\n", pathname);
    UF2_Block_t* uf2 = (UF2_Block_t*)pvPortMalloc(sizeof(UF2_Block_t));
    uf2_info_t info;
    const char* err = check_uf2(pf, uf2, &info);
    if (!err && standalone_only && !info.standalone) {
        err = "It is an M-OS application, not a firmware";
    }
    if (!err && f_lseek(pf, 0) != FR_OK) {
        err = "Unable to read the file";
    }
    if (err) {
        goutf("ERROR: %s. Canceled!\n", err);
    } else {
        // since this moment previous firmware is not valid
        const FRESULT fr = f_unlink(FIRMWARE_MARKER_FN);
        if (fr != FR_OK && fr != FR_NO_FILE) {
            err = "SD card is not writable";
            goutf("ERROR: %s. Canceled!\n", err);
        }
    }
    bool res = false;
    if (!err) {
        reset_flash_blocks();
        uint8_t* buffer = (uint8_t*)pvPortMalloc(FLASH_SECTOR_SIZE);
        goutf("Loading firmware: '%s'\n", pathname);
        res = flash_uf2(pf, uf2, buffer, &info);
        vPortFree(buffer);
        if (!res) {
            goutf("ERROR: The firmware is not written, try it again\n");
        }
    }
    f_close(pf);
    vPortFree(uf2);
    if (res && info.standalone) {
        goutf("Write FIRMWARE MARKER '%s' to '%s'\n", pathname, FIRMWARE_MARKER_FN);
        link_firmware(pf, pathname);
        if (launcher_firmware_ready()) {
            launcher_pass_ownership();
        }
        goutf("Reboot is required!\n");
        reboot_is_requested = true;
        while(true) ;
    }
    vPortFree(pf);
    return res;
}

bool load_firmware(char* pathname) {
    return flash_firmware(pathname, false);
}

/// Started instead of cmd, when the firmware asks to flash another one
void vFlashRequestTask(void *pv) {
    (void)pv;
    char* path = (char*)pvPortMalloc(256);
    if (launcher_read_request(path)) {
        flash_firmware(path, true); // it does not return on success
    } else {
        goutf("ERROR: Unexpected request to flash a firmware\n");
    }
    vPortFree(path);
    FILINFO* pfi = (FILINFO*)pvPortMalloc(sizeof(FILINFO));
    // the marker is still here, when the flash was not changed
    if (f_stat(FIRMWARE_MARKER_FN, pfi) == FR_OK && launcher_firmware_ready()) {
        goutf("Return to the previous firmware...\n");
        launcher_pass_ownership();
    }
    vPortFree(pfi);
    vTaskDelay(pdMS_TO_TICKS(5000));
    reboot_me();
    while(true) ;
}
