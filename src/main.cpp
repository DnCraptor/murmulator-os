#include <cstdlib>
#include <cstring>
#include <hardware/pwm.h>
#include <hardware/clocks.h>
#include <hardware/watchdog.h>
#include <hardware/structs/vreg_and_chip_reset.h>
#include <pico/bootrom.h>
#include <pico/multicore.h>
#include <pico/stdlib.h>

#include "psram_spi.h"

#include "graphics.h"

extern "C" {
#include "ps2.h"
#include "ff.h"
#include "usb.h"
#include "FreeRTOS.h"
#include "task.h"
#include "hooks.h"

#include "tests.h"
#include "sys_table.h"
#include "portable.h"

#include "keyboard.h"
#include "cmd.h"
#include "hardfault.h"
#include "ram_page.h"
#include "overclock.h"
#include "app.h"
#include "sound.h"
#include "launcher.h"
}

#include "nespad.h"

extern "C" uint32_t flash_size;;

static FATFS fs;
extern "C" FATFS* get_mount_fs() { // only one FS is supported for now
    return &fs;
}
static int drv = DEFAULT_VIDEO_DRIVER;
static bool drv_selected = false; // by a key, DRIVER from config.sys is not used in this case
static bool drv_builtin_only = false; // [F8]: do not load a driver from the SD card
#define SAVED_PAL 0x100

// the current output, it may be selected by DRIVER from config.sys too
extern "C" int get_video_driver(void) {
    const int output = graphics_get_output();
    if (output == NO_DRV) return drv;
    return output == SOFTTV_DRV && tv_is_pal() ? output | SAVED_PAL : output;
}
extern "C" volatile bool reboot_is_requested;

void __time_critical_func(render_core)() {
    multicore_lockout_victim_init();
    // the interrupt of the video output is processed there, handler and channels are managed by the drivers on core#0
    irq_set_priority(DMA_IRQ_0, 0);
    irq_set_enabled(DMA_IRQ_0, true);
    while(!reboot_is_requested) {
        pcm_call();
        tight_loop_contents();
    }
    watchdog_enable(1, true);
    while(true) ;
    __unreachable();
}

static void __always_inline run_application() {
    multicore_reset_core1();

    const uint32_t* vectors = (const uint32_t*)(XIP_BASE + 0x100);
    *(volatile uint32_t*)(PPB_BASE + M0PLUS_VTOR_OFFSET) = (uint32_t)vectors;
    asm volatile (
        "msr msp, %0\n"
        "bx %1\n"
        :: "r" (vectors[0]), "r" (vectors[1])
    );

    __unreachable();
}

static const char SD[] = "SD";
static const char CD[] = "CD"; // current directory 
static const char BASE[] = "BASE"; 
static const char MOS[] = "MOS"; 
static const char TEMP[] = "TEMP"; 
static const char PATH[] = "PATH"; 
static const char SWAP[] = "SWAP"; 
static const char COMSPEC[] = "COMSPEC"; 
static const char ctmp[] = "/tmp"; 
static const char ccmd[] = "/mos/cmd";

static void __always_inline check_firmware() {
    FIL f;
    if(f_open(&f, FIRMWARE_MARKER_FN, FA_READ) == FR_OK) {
        f_close(&f);
        f_unmount(SD);
        if (launcher_firmware_ready()) {
            // such a firmware accepts the owner only after reset by watchdog (see launcher.h)
            launcher_pass_ownership();
            watchdog_enable(1, true);
            while(true) ;
        }
        run_application();
    }
}

inline static void unlink_firmware() {
    f_unlink(FIRMWARE_MARKER_FN);
}

static cmd_ctx_t* set_default_vars() {
    cmd_ctx_t* ctx = get_cmd_startup_ctx();
    set_ctx_var(ctx, BASE, MOS);
    set_ctx_var(ctx, TEMP, ctmp);
    set_ctx_var(ctx, COMSPEC, ccmd);
    return ctx;
}

static char* open_config(UINT* pbr) {
    FILINFO* pfileinfo = (FILINFO*)pvPortMalloc(sizeof(FILINFO));
    size_t file_size = 0;
    const char* cfn = "/config.sys";
    if (f_stat(cfn, pfileinfo) != FR_OK || (pfileinfo->fattrib & AM_DIR)) {
        cfn = "/mos/config.sys";
        if (f_stat(cfn, pfileinfo) != FR_OK || (pfileinfo->fattrib & AM_DIR)) {
            vPortFree(pfileinfo);
            return 0;
        } else {
            file_size = (size_t)pfileinfo->fsize & 0xFFFFFFFF;
        }
    } else {
        file_size = (size_t)pfileinfo->fsize & 0xFFFFFFFF;
    }
    vPortFree(pfileinfo);

    FIL* pf = (FIL*)pvPortMalloc(sizeof(FIL));
    if(f_open(pf, cfn, FA_READ) != FR_OK) {
        vPortFree(pf);
        return 0;
    }
    char* buff = (char*)pvPortCalloc(file_size + 1, 1);
    if (f_read(pf, buff, file_size, pbr) != FR_OK) {
        goutf("Failed to read config.sys\n");
        vPortFree(buff);
        buff = 0;
    }
    f_close(pf);
    vPortFree(pf);
    return buff;
}

static void start_screen(void) {
    show_logo(true);
    graphics_set_con_pos(0, 1);
}

// The built-in driver has only one text mode, other modes are provided by the driver from the SD card.
// The built-in one stays in case of any error
static void load_video_driver(const char* name) {
    if (drv_builtin_only) return;
    const bool by_output = !name || drv_selected;
    if (by_output) {
        name = drv == HDMI_DRV ? "/mos/hdmi.drv" : drv == RGB_DRV ? "/mos/rgb.drv" :
               drv == SOFTTV_DRV ? "/mos/softtv.drv" : "/mos/vga.drv";
    }
    FILINFO fno;
    const bool found = f_stat(name, &fno) == FR_OK;
    if (found && load_driver(name)) {
        start_screen();
        return;
    }
    goutf(found ? "%s: error, the built-in video driver is used\n" : "%s is not found, the built-in video driver is used\n", name);
    if (found || !by_output) sleep_ms(3000); // the screen may be redrawn by COMSPEC
}

static void load_config_sys() {
    cmd_ctx_t* ctx = set_default_vars();
    bool b_base = false;
    bool b_temp = false;
    const char* swap = "/tmp/pagefile.sys";
    const char* gmode = 0;
    const char* driver = 0;
    const char* cd = MOS; // to be set at the end, all of directories in the config.sys are counted from the root
    UINT br;
    char* buff = open_config(&br);
    if (buff) {
        const char* end = buff + br;
        for (char *t = buff, *next; t < end; t = next) { // KEY=value
            for (next = t; *next && *next != '\r' && *next != '\n'; ++next);
            *next++ = 0;
            char* v = strchr(t, '=');
            if (!v || !v[1]) continue;
            *v++ = 0;
            if (strcmp(t, TEMP) == 0) {
                f_mkdir(v);
                b_temp = true;
            } else if (strcmp(t, BASE) == 0) {
                f_mkdir(v);
                b_base = true;
            } else if (strcmp(t, CD) == 0) {
                cd = v;
                f_mkdir(v);
                continue;
            } else if (strcmp(t, SWAP) == 0) {
                swap = v;
                continue;
            } else if (strcmp(t, "GMODE") == 0) { // TODO: FONT
                gmode = v;
                continue;
            } else if (strcmp(t, "DRIVER") == 0) {
                driver = v;
                continue;
            } else if (strcmp(t, "TV") == 0) { // system of the software composite
                if (strcmp(v, "PAL") == 0) tv_set_pal(true);
                continue;
            } else if (strcmp(t, "CPU") == 0) {
                int cpu = atoi(v);
                if (cpu >= CPU_MIN_MHZ && cpu <= CPU_MAX_MHZ) {
                    set_overclocking(cpu * 1000);
                }
                continue;
            }
            set_ctx_var(ctx, get_ctx_var(ctx, t) ? t : copy_str(t), v); // a name of a new variable is not copied there
        }
    }
    set_ctx_var(ctx, CD, cd);
    if (!b_temp) f_mkdir(ctmp);
    if (!b_base) f_mkdir(MOS);
    load_video_driver(driver);
    if (gmode) graphics_set_mode(atoi(gmode));
    init_vram((char*)swap);
    if (buff) vPortFree(buff);
    overclocking_apply();
}

const char* tmp = "Murmulator (RP2040) OS v." MOS_VERSION_STR;

#ifdef DEBUG_VGA
extern "C" char vga_dbg_msg[1024];
#endif

extern "C" void show_logo(bool with_top) {
    uint32_t w = get_console_width();
    uint32_t y = get_console_height() - 1;
    uint32_t sz = strlen(tmp);
    uint32_t sps = (w - sz) / 2;

    for(uint32_t x = 0; x < w; ++x) {
        if(with_top) draw_text(" ", x, 0, 13, 1);
        draw_text(" ", x, y, 13, 1);
    }
    if(with_top) draw_text(tmp, sps, 0, 13, 1);
    draw_text(tmp, sps, y, 13, 1);
    graphics_set_con_color(7, 0); // TODO: config
}

#ifndef HDMI_ONLY
static uint32_t read_output_pins(void) {
    sleep_ms(33);
    return (gpio_get_all() >> VGA_BASE_PIN) & 3;
}

// VGA or HDMI is connected: the first 2 pins are joined by the resistors of VGA DAC, a monitor pulls them down (VGA)
// or up (HDMI). The same method is used by M-OS for RP2350. The default output is kept, if the result is not certain
static void detect_output(void) {
    const uint pin0 = VGA_BASE_PIN;
    const uint pin1 = VGA_BASE_PIN + 1;
    gpio_init_mask(3u << pin0); // inputs
    gpio_pull_down(pin0);
    gpio_pull_down(pin1);
    const uint32_t down = read_output_pins();
    gpio_pull_up(pin0);
    gpio_pull_up(pin1);
    const uint32_t up = read_output_pins();
    if (down == up && (up == 0 || up == 3)) {
        // is the level of the first pin able to change the second one?
        if (!up) gpio_pull_down(pin1);
        gpio_put(pin0, !up);
        gpio_set_dir(pin0, GPIO_OUT);
        const bool linked = (read_output_pins() >> 1) != (up & 1);
        if (up) drv = linked ? VGA_DRV : HDMI_DRV;
        else if (!linked) drv = VGA_DRV;
    }
    gpio_init_mask(3u << pin0);
    gpio_disable_pulls(pin0); // they disturb HDMI
    gpio_disable_pulls(pin1);
}
#endif

static void startup_vga(void) {
#ifndef HDMI_ONLY
    if (!drv_selected && drv != RGB_DRV) detect_output();
#endif
    graphics_init(drv);
    graphics_set_mode(graphics_get_default_mode());
    multicore_launch_core1(render_core);
    sleep_ms(300);
}

static void info(bool with_sd) {
    uint32_t ram32 = get_cpu_ram_size();
    uint8_t rx[4];
    get_cpu_flash_jedec_id(rx);
    flash_size = (1 << rx[3]);
    goutf("CPU %lu MHz\n"
          "SRAM %lu KB\n"
          "FLASH %lu MB; JEDEC ID: %02X-%02X-%02X-%02X\n",
          get_overclocking_khz() / 1000,
          ram32 >> 10,
          flash_size >> 20, rx[0], rx[1], rx[2], rx[3]
    );
    uint32_t psram32 = psram_size();
    uint8_t rx8[8];
    psram_id(rx8);
    if (psram32) {
        goutf("PSRAM %lu MB; MF ID: %02x; KGD: %02x; EID: %02X%02X-%02X%02X-%02X%02X\n",
              psram32 >> 20, rx8[0], rx8[1], rx8[2], rx8[3], rx8[4], rx8[5], rx8[6], rx8[7]
        );
    }
    if (!with_sd) {
        goutf("\n");
        return;
    }
    FATFS* fs = get_mount_fs();
    goutf("SDCARD %d FATs; %lu free clusters (%d KB each)\n",
          fs->n_fats, f_getfree32(fs), fs->csize >> 1
    );
    if (swap_size()) goutf("SWAP %lu KB; RAM: %lu x %lu bytes\n", swap_size() >> 10, swap_pages(), swap_page_size());
    goutf("VRAM %d KB; video mode: %lu x %lu x %d bit\n"
          "\n",
          get_buffer_size() >> 10, get_screen_width(), get_screen_height(), get_console_bitness()
    );
}

void usb_on_boot() {
    usb_driver(true);
   	vTaskStartScheduler();
    for(;;) { vTaskDelay(10); }
}

void caseF10(void) {
            if (FR_OK == f_mount(&fs, SD, 1)) {
                FIL f;
                link_firmware(&f, "unknown");
            }
            watchdog_enable(1, false);
            while(1);
}

void caseF12(void) {
            if (FR_OK == f_mount(&fs, SD, 1)) {
                unlink_firmware();
            }
            reset_usb_boot(0, 0);
            while(1);
}

static void selectDRV1(void) {
    drv = DEFAULT_VIDEO_DRIVER == VGA_DRV ? HDMI_DRV : VGA_DRV;
    drv_selected = true;
}

static void selectDRV2(void) {
    drv = DEFAULT_VIDEO_DRIVER == RGB_DRV ? HDMI_DRV : RGB_DRV;
    drv_selected = true;
}

// the user is not able to select the driver, when the firmware asks to flash another one
static void restore_saved_driver(void) {
#ifndef HDMI_ONLY
    const int saved = (int)launcher_saved_video_driver();
    switch(saved & ~SAVED_PAL) {
        case VGA_DRV:
        case HDMI_DRV:
        case RGB_DRV:
        case SOFTTV_DRV:
            drv = saved & ~SAVED_PAL;
            tv_set_pal(saved & SAVED_PAL);
            drv_selected = true;
            break;
    }
#endif
}

static kbd_state_t* process_input_on_boot() {
    kbd_state_t* ks = get_kbd_state();
    for (int a = 0; a < 20; ++a) {
        uint8_t sc = ks->input & 0xFF;
        if ( sc == 1 /* Esc */) {
            break;
        }
        if ( ((nespad_state & DPAD_START) && (nespad_state & DPAD_SELECT)) || (sc ==0x44) /*F10*/ ) {
            caseF10();
        }
        // F12 or ENTER or START Boot to USB FIRMWARE UPDATE mode
        if ((nespad_state & DPAD_START) || (sc == 0x58) /*F12*/ || (sc == 0x1C) /*ENTER*/) {
            caseF12();
        }
        // F11 or SPACE or SELECT unlink prev uf2 firmware
        if ((nespad_state & DPAD_SELECT) || (sc == 0x57) /*F11*/  || (sc == 0x39) /*SPACE*/) {
            if (FR_OK == f_mount(&fs, SD, 1)) {
                if (nespad_state & DPAD_B) {
                    usb_on_boot();
                }
                unlink_firmware(); // return to M-OS
                break;
            }
        } else if (sc == 0x47 /*HOME*/ && FR_OK == f_mount(&fs, SD, 1)) {
            usb_on_boot();
        }
        if (sc == 0x42 /*F8*/) {
            drv_builtin_only = true; // an output may be selected too
        }
#ifndef HDMI_ONLY
        if (sc >= 0x02 && sc <= 0x06) { // 1 - VGA, 2 - HDMI, 3 - RGB, 4 - software composite, 5 - the same, PAL
            static const uint8_t outputs[] = { VGA_DRV, HDMI_DRV, RGB_DRV, SOFTTV_DRV, SOFTTV_DRV };
            drv = outputs[sc - 0x02];
            tv_set_pal(sc == 0x06);
            drv_selected = true;
            break;
        }
        // DPAD A/TAB start with HDMI, if default is VGA, and vice versa
        if ((nespad_state & DPAD_A) || (sc == 0x0F) /*TAB*/) {
            selectDRV1();
            break;
        }
        // DPAD B start with the third output: RGB (TV), or HDMI, if default is RGB
        if ((nespad_state & DPAD_B)) {
            selectDRV2();
            break;
        }
#endif
        sleep_ms(30);
        nespad_read();
    }
    return ks;
}

static const char* mount_os(bool flash_request) {
    if (FR_OK != f_mount(&fs, SD, 1)) {
        return "SD Card not inserted or SD Card error!\nPls. insert it and reboot...\n";
    }
    if (flash_request) { // no MOS folder is required for it
        return 0;
    }
    FILINFO fno;
    if (FR_OK != f_stat(ccmd, &fno)) {
        return "/mos/cmd is not found!\nPls. copy MOS folder to your SDCARD...\n";
    }
    return 0;
}

static void init(bool flash_request) {
    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);

    hw_set_bits(&vreg_and_chip_reset_hw->vreg, VREG_AND_CHIP_RESET_VREG_VSEL_BITS);
    sleep_ms(10);

    overclocking_apply();

    keyboard_init();
    nespad_begin(clock_get_hz(clk_sys) / 1000, NES_GPIO_CLK, NES_GPIO_DATA, NES_GPIO_LAT);
    nespad_read();
    sleep_ms(50);

    gpio_put(PICO_DEFAULT_LED_PIN, true);

#ifdef DEBUG_VGA
    FIL f;
    f_open(&f, "mos-vga.log", FA_OPEN_APPEND | FA_WRITE);
    UINT wr;
    f_write(&f, vga_dbg_msg, strlen(vga_dbg_msg), &wr);
    f_close(&f);
#endif
    kbd_state_t* ks = get_kbd_state();
    if (flash_request) { // [ENTER] or [START] may be still pressed there, it is not for M-OS
        restore_saved_driver();
    } else {
        process_input_on_boot();
    }
    // send kbd reset only after initial process passed
    keyboard_send(0xFF);

    const char* err = mount_os(flash_request);
    if (!err) {
        if (!flash_request) check_firmware();
    } else {
        startup_vga();
        graphics_set_con_pos(0, 1);
        show_logo(true);
        init_psram();
        info(false);
        graphics_set_con_color(12, 0);
        gouta((char*)err);
        while (true) {
            nespad_read();
            int y = graphics_con_y();
            goutf("Scancodes tester: %lXh   \n", ks->input);
            goutf("Joysticks' states: %02Xh %02Xh\n", nespad_state, nespad_state2);
            sleep_ms(50);
            graphics_set_con_pos(0, y);
        }
    }

    startup_vga();
    if (flash_request) {
        show_logo(true);
        graphics_set_con_pos(0, 1);
        return;
    }
   
    start_screen();
    load_config_sys();
    init_psram();
    init_sound();
    gpio_put(PICO_DEFAULT_LED_PIN, false);
}

int main() {
    const launcher_request_t request = launcher_take_request();
    if (request == LAUNCHER_RUN_FIRMWARE) {
        run_application();
    }
    const bool flash_request = request == LAUNCHER_FLASH_UF2;
    init(flash_request);
    if (flash_request) {
        xTaskCreate(vFlashRequestTask, "flash", 1024/*x4=4096*/, NULL, configMAX_PRIORITIES - 1, NULL);
    } else {
        info(true);
        xTaskCreate(vCmdTask, "cmd", 1024/*x4=4096*/, NULL, configMAX_PRIORITIES - 1, NULL);
    }

    setApplicationMallocFailedHookPtr(mallocFailedHandler);
    setApplicationStackOverflowHookPtr(overflowHook);

    /* Start the scheduler. */
	vTaskStartScheduler();
    // it should never return
    draw_text("vTaskStartScheduler failed", 0, 4, 13, 1);
    while(sys_table_ptrs[0]); // to ensure linked (TODO: other way)

    __unreachable();
}
