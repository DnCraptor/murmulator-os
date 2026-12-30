#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * pico-launcher (https://github.com/DnCraptor/pico-launcher) compatibility.
 *
 * Emulators with the embedded launcher accept a "resident" owner of the boot: it starts
 * them and flashes the next .uf2 on their request. M-OS plays this role, so such a firmware
 * neither refuses to change itself, nor replaces M-OS by its own resident launcher.
 *
 * Top of the flash (logical addresses, a chip smaller than 16 MB repeats in this window):
 *   10FBF000h - 4k, the original first sector of the firmware (last word is the marker);
 *   10FC0000h - 4k, manifest of the owner (filled by M-OS);
 *   10FE0000h - 128k, M-OS itself.
 */
#define LAUNCHER_RESERVED_SIZE (260u << 10)
#define LAUNCHER_ARCHIVE_MARKER 0x3836D91Au

typedef enum {
    LAUNCHER_NOTHING = 0,
    LAUNCHER_RUN_FIRMWARE, // the ownership token is ready, start the firmware right now
    LAUNCHER_FLASH_UF2     // the firmware asks to flash the file from the request
} launcher_request_t;

/// To be called at the very beginning of main(), before any hardware is touched
launcher_request_t launcher_take_request(void);

/// The firmware in the flash is able to work with the owner, and all the parts are in place
bool launcher_firmware_ready(void);

/// Leave the token for the firmware. Reset by watchdog is expected right after it
void launcher_pass_ownership(void);

/// Path of requested .uf2, SD card should be mounted. The request file is always removed
bool launcher_read_request(char path[256]);

/// The first sector of a firmware (4k), as it is in the .uf2 file
bool launcher_is_supported(const uint8_t* sector);

void launcher_fill_manifest(uint8_t* sector, uint32_t video_driver);

/// Video driver used on the last flash of a firmware, 0 - unknown
uint32_t launcher_saved_video_driver(void);

#ifdef __cplusplus
}
#endif
