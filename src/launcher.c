#include "launcher.h"
#include <string.h>
#include <hardware/watchdog.h>
#include <hardware/structs/watchdog.h>
#include "FreeRTOS.h"
#include "ff.h"

/*
 * Reset handoff: watchdog scratch 0..3 - signature, command, argument, check.
 * (launcher_handoff.h of pico-launcher; scratch 4..7 belong to SDK and boot ROM)
 */
#define HANDOFF_MAGIC 0x324C4843u // CHL2
#define HANDOFF_FLASH 1u          // firmware -> owner, argument - hash of the path
#define HANDOFF_OWNER_READY 4u    // owner -> firmware, argument - reset vector of the firmware
#define HANDOFF_PATH_MAX 255u
#define HANDOFF_REQUEST_FN "/.ch-launcher-request"

#define FIRMWARE_BASE 0x10000000u
#define ARCHIVE_BASE 0x10FBF000u
#define MANIFEST_BASE 0x10FC0000u
#define SECTOR_SIZE 4096u
#define BOOT2_SIZE 256u

#define WORD(p, offset) (*(const uint32_t*)((const uint8_t*)(p) + (offset)))

// launcher_abi.h of pico-launcher: description of the firmware in its first sector
#define APP_ABI_OFFSET 0xF00u
#define APP_ABI_MAGIC0 0x414C4843u // CHLA
#define APP_ABI_MAGIC1 0x31494241u // ABI1
#define APP_ABI_OWNER_HANDOFF 4u

#define MANIFEST_END (MANIFEST_BASE + SECTOR_SIZE)
#define RAM_BASE 0x20000000u
#define SCRATCH_X 0x20040000u
#define SCRATCH_Y 0x20041000u
#define RAM_END 0x20042000u

// M-OS part of the manifest, placed after the pico-launcher structures
#define MOS_INFO_OFFSET 0xC0u
#define MOS_INFO_MAGIC 0x4C534F4Du // MOSL

static const uint32_t manifest[] = {
    // resident descriptor (launcher_abi.h)
    0x524C4843u, 0x32494241u, 2, 24, // CHLR, ABI2, version, size
    MANIFEST_BASE + 0x200, MANIFEST_END, // "code": is not used, only this sector is occupied
    // runtime layout (resident_runtime.h): no RAM is used by the owner while the firmware works
    0x54524843u, 1, 108, 1, // CHRT, version, size, flags
    MANIFEST_BASE, MANIFEST_END,
    MANIFEST_BASE + 0x84, 48, // API: is not provided, zeros
    RAM_BASE, RAM_BASE, RAM_BASE, 0x2003FFF8u, // ram_start, ram_static_end, heap_start, heap_limit
    RAM_BASE, RAM_BASE, MANIFEST_END, // data: start, end, load
    RAM_BASE, RAM_BASE, // bss: start, end
    SCRATCH_X, SCRATCH_X, MANIFEST_END, // scratch_x: start, end, load
    SCRATCH_X, SCRATCH_Y, // stack1: bottom, top
    SCRATCH_Y, SCRATCH_Y, MANIFEST_END, // scratch_y: start, end, load
    SCRATCH_Y, RAM_END // stack0: bottom, top
};
_Static_assert(sizeof(manifest) == 24 + 108, "the layout of pico-launcher structures");

static uint32_t request_hash;

static inline uint32_t handoff_check(uint32_t command, uint32_t argument) {
    return ~(HANDOFF_MAGIC ^ command ^ argument);
}

launcher_request_t launcher_take_request(void) {
    if (watchdog_hw->scratch[0] != HANDOFF_MAGIC) {
        return LAUNCHER_NOTHING; // do not touch the registers of someone else
    }
    const uint32_t command = watchdog_hw->scratch[1];
    const uint32_t argument = watchdog_hw->scratch[2];
    const bool valid = watchdog_caused_reboot() && watchdog_hw->scratch[3] == handoff_check(command, argument);
    if (valid && command == HANDOFF_OWNER_READY && launcher_firmware_ready() &&
        argument == WORD(ARCHIVE_BASE, BOOT2_SIZE + 4)
    ) {
        return LAUNCHER_RUN_FIRMWARE; // the firmware will read and clean up the token
    }
    for (int i = 0; i < 4; ++i) { // single shot
        watchdog_hw->scratch[i] = 0;
    }
    if (valid && command == HANDOFF_FLASH) {
        request_hash = argument;
        return LAUNCHER_FLASH_UF2;
    }
    return LAUNCHER_NOTHING;
}

bool launcher_is_supported(const uint8_t* sector) {
    const uint32_t msp = WORD(sector, BOOT2_SIZE);
    const uint32_t reset = WORD(sector, BOOT2_SIZE + 4);
    return WORD(sector, APP_ABI_OFFSET) == APP_ABI_MAGIC0 &&
           WORD(sector, APP_ABI_OFFSET + 4) == APP_ABI_MAGIC1 &&
           WORD(sector, APP_ABI_OFFSET + 8) == 1 && // version
           WORD(sector, APP_ABI_OFFSET + 12) == 32 && // size
           (WORD(sector, APP_ABI_OFFSET + 16) & APP_ABI_OWNER_HANDOFF) &&
           msp > RAM_BASE && msp <= RAM_END && !(msp & 7) &&
           (reset & 1) && reset > FIRMWARE_BASE && reset < ARCHIVE_BASE;
}

bool launcher_firmware_ready(void) {
    const uint8_t* low = (const uint8_t*)FIRMWARE_BASE;
    const uint8_t* archive = (const uint8_t*)ARCHIVE_BASE;
    return WORD(archive, SECTOR_SIZE - 4) == LAUNCHER_ARCHIVE_MARKER &&
           launcher_is_supported(archive) &&
           memcmp((const void*)MANIFEST_BASE, manifest, sizeof(manifest)) == 0 &&
           // boot2 belongs to M-OS, all the rest - to the firmware
           memcmp(low, archive, BOOT2_SIZE) != 0 &&
           memcmp(low + BOOT2_SIZE, archive + BOOT2_SIZE, SECTOR_SIZE - 4 - BOOT2_SIZE) == 0;
}

void launcher_pass_ownership(void) {
    const uint32_t reset = WORD(ARCHIVE_BASE, BOOT2_SIZE + 4);
    watchdog_hw->scratch[0] = 0;
    watchdog_hw->scratch[1] = HANDOFF_OWNER_READY;
    watchdog_hw->scratch[2] = reset;
    watchdog_hw->scratch[3] = handoff_check(HANDOFF_OWNER_READY, reset);
    watchdog_hw->scratch[0] = HANDOFF_MAGIC;
}

static bool request_valid(const char* path, UINT len) {
    if (len < 5 || (path[0] != '/' && path[0] != '\\')) {
        return false;
    }
    uint32_t hash = 2166136261u; // FNV-1a
    for (UINT i = 0; i < len; ++i) {
        const uint8_t c = path[i];
        if (c < 32 || c == 127 || c == ':') {
            return false;
        }
        hash = (hash ^ c) * 16777619u;
    }
    const char* ext = path + len - 4;
    return hash == request_hash &&
           ext[0] == '.' && (ext[1] | 0x20) == 'u' && (ext[2] | 0x20) == 'f' && ext[3] == '2';
}

bool launcher_read_request(char path[256]) {
    FIL* pf = (FIL*)pvPortMalloc(sizeof(FIL));
    bool res = false;
    if (f_open(pf, HANDOFF_REQUEST_FN, FA_READ) == FR_OK) {
        UINT br = 0;
        res = f_size(pf) <= HANDOFF_PATH_MAX && f_read(pf, path, HANDOFF_PATH_MAX, &br) == FR_OK;
        f_close(pf);
        path[br] = 0;
        // the file which can not be removed should not be executed again and again
        res = f_unlink(HANDOFF_REQUEST_FN) == FR_OK && res && request_valid(path, br);
    }
    vPortFree(pf);
    return res;
}

void launcher_fill_manifest(uint8_t* sector, uint32_t video_driver) {
    memset(sector, 0, SECTOR_SIZE);
    memcpy(sector, manifest, sizeof(manifest));
    uint32_t* mos = (uint32_t*)(sector + MOS_INFO_OFFSET);
    mos[0] = MOS_INFO_MAGIC;
    mos[1] = 1; // version
    mos[2] = video_driver;
}

uint32_t launcher_saved_video_driver(void) {
    if (memcmp((const void*)MANIFEST_BASE, manifest, sizeof(manifest)) != 0 ||
        WORD(MANIFEST_BASE, MOS_INFO_OFFSET) != MOS_INFO_MAGIC ||
        WORD(MANIFEST_BASE, MOS_INFO_OFFSET + 4) != 1
    ) {
        return 0;
    }
    return WORD(MANIFEST_BASE, MOS_INFO_OFFSET + 8);
}
