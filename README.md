# murmulator-os
Murmulator OS v.0.6.3<br/>
<br/>
# Hardware needed
Raspberry Pi Pico (RP2040)<br/>
N.B. for Raspberry Pi Pico 2 (RP2350) let use other repo: https://github.com/DnCraptor/murmulator-os2<br/>
Sources are "in-progress" state and testing now only on Murmulator devboard with VGA/HDMI/TV(RGB) output.<br/>
Simplest Murmulator schema is availabele there: https://github.com/AlexEkb4ever/MURMULATOR_classical_scheme<br/>
![Murmulator Schematics](https://github.com/javavi/pico-infonesPlus/blob/main/assets/Murmulator-1_BSchem.JPG)
![VGA OR hdmi](./assets/vga_hdmi.jpg)
<br/>
# This Archive
Extract MOS folder to your SD-Card to /MOS folder.<br/>
[Обзор на русском](https://habr.com/ru/articles/840052/)
<br/>
# Optional
There are several extra features supported, like external PSRAM and/or DAC, are availbel on more featured Murmulator versions.<br/>
Let use translate from russian on https://murmulator.ru/types site, for case you want to get more info.
<br/>
# Current state
RP2040 core 0: starts FreeRTOS (based on https://github.com/FreeRTOS/FreeRTOS-Community-Supported-Demos/tree/3d475bddf7ac8af425da67cdaa2485e90a57a881/CORTEX_M0%2B_RP2040) <br/>
RP2040 core 1: starts VGA/HDMI/TV(RGB) driver (based on Murmulator comunity version last used before in https://github.com/xrip/pico-launcher)
<br/>
# Builds
Changes: [CHANGELOG.md](CHANGELOG.md)<br/>
<br/>
Copy the .uf2 file for your board to the Raspberry Pi Pico started in the BOOTSEL mode, and extract MOS folder from `mos.zip` of the same release to the root of the SD-card.<br/>

| Prefix of the file | Board | Default output | Sound |
|---|---|---|---|
| `m1p1-` | Murmulator 1.x (m1p1) | VGA or HDMI | I2S or PWM |
| `m2p1-` | Murmulator 2.0 with RP2040 | VGA or HDMI | I2S or PWM |
| `PCp1-` | Olimex RP2040-PICO-PC | HDMI | PWM |

Name of the file: `<board>-murmulator-os-<outputs>-<sound>-<version>.uf2`<br/>
`I2S` - I2S DAC (TDA1387), `PWM` - without DAC.<br/>
VGA or HDMI is detected on start. The first of the outputs is the default one: `VGA-HDMI-TV` or `HDMI-VGA-TV` (`RGB` instead of `TV` before v.0.6.3), it is used, if nothing is detected. All of them and the software composite TV are in the same file, another one is selected by a key on start (see "Video drivers").<br/>
M-OS v.0.5.2 or later is updated from `mc` too: [ENTER] on the `*-murmulator-os-*.uf2` file. To update an older version, use the BOOTSEL mode.<br/>
<br/>
# Boards
Target board is selected by `-DMOS_BOARD=...` option of cmake, the names are the same as in https://github.com/DnCraptor/pico-launcher <br/>
 - m1p1 (default) - Murmulator 1.x<br/>
 - m2p1 - Murmulator 2.0 with RP2040, no PSRAM support. It is not tested on hardware yet<br/>
 - PCp1 - Olimex RP2040-PICO-PC, HDMI and PWM sound only. External PS/2 keyboard (CLK - GP0, DATA - GP1) or NES gamepad (CLK - GP5, DATA - GP20, LATCH - GP9) is required, since USB keyboards are not supported. It is not tested on hardware yet<br/>
<br/>
Sound: `-DI2S=ON` (default) - I2S DAC, `-DI2S=OFF` - PWM.<br/>
Default output: `-DDEFAULT_VIDEO_DRIVER=VGA_DRV` (default), `HDMI_DRV` or `RGB_DRV`.<br/>
<br/>
# Applications
Applications in /MOS folder have MEZ format since 0.4.0: it is a compact image, that is made from a relocatable .elf file. Previous versions of M-OS are not able to run them, so update the firmware first. Applications in .elf format are still supported (`-DMOS_ELF=OFF` option of cmake excludes it to save 3 KB of flash).<br/>
`python3 tools/elf2mez.py [app.elf] [app]` - convert an application, `python3 tools/elf2mez.py [app]` - show info about the converted one. Python 3 is required, as for Pico SDK. Format is described in src/mez.h, `add_mez_output` function from tools/mez.cmake converts an application on build.<br/>
<br/>
Sources of the video drivers are in drvs/vga and drvs/hdmi (HDMI, RGB and SOFTTV), the common part is drvs/drv.h. A driver is an application too: `main` calls `graphics_install_driver` (M-API v.27) and returns 0, then it stays in RAM. A driver for another hardware uses `NO_DRV` as a type of the output and manages the hardware itself.<br/>
<br/>
# MOS build hints:
 - use SDK 1.5.1 https://github.com/raspberrypi/pico-setup-windows/releases<br/>
 - update TinyUSB in your SDK ("C:\Program Files\Raspberry Pi\Pico SDK v1.5.1\pico-sdk\lib\tinyusb") to version: cfbdc44a8d099240ad5ef208bd639487c2f28153    branch 'master' of https://github.com/hathach/tinyusb<br/>
 - update exit_from_boot2.S (patch/exit_from_boot2.S there) in SDK ("C:\Program Files\Raspberry Pi\Pico SDK v1.5.1\pico-sdk\src\rp2_common\boot_stage2\asminclude\boot2_helpers\exit_from_boot2.S")<br/>
 - cmake command (for CLI-build Win10/11): "C:\Program Files\Raspberry Pi\Pico SDK v1.5.1\cmake\bin\cmake.EXE" -DCMAKE_BUILD_TYPE:STRING=MinSizeRel -DCMAKE_EXPORT_COMPILE_COMMANDS:BOOL=TRUE "-DCMAKE_C_COMPILER:FILEPATH=C:\Program Files\Raspberry Pi\Pico SDK v1.5.1\gcc-arm-none-eabi\bin\arm-none-eabi-gcc.exe" "-DCMAKE_CXX_COMPILER:FILEPATH=C:\Program Files\Raspberry Pi\Pico SDK v1.5.1\gcc-arm-none-eabi\bin\arm-none-eabi-g++.exe" --no-warn-unused-cli -SC:/Pico/murmulator/Cross/murmulator-os -Bc:/Pico/murmulator/Cross/murmulator-os/build -G Ninja<br/>
 - Linux: cmake -DCMAKE_BUILD_TYPE:STRING=MinSizeRel -DCMAKE_EXPORT_COMPILE_COMMANDS:BOOL=TRUE "-DCMAKE_C_COMPILER:FILEPATH=/usr/b
in/arm-none-eabi-gcc" "-DCMAKE_CXX_COMPILER:FILEPATH=/usr/bin/arm-none-eabi-g++" --no-warn-unused-cli ... (see linux.build-alt.sh)<br/>
 - Linux: create symlinks:<br/>
  - /path/to/tinyusb-0.16.0/hw/bsp -> /path/to/murmulator-os/include/bsp<br/>
  - /path/to/tinyusb-0.16.0/hw/mcu -> /path/to/murmulator-os/include/mcu<br/>
 - for GUI VSCode build mode do not miss to set build Configuration to use "GCC 10.3.1. arm-none-eabi" and "MinSizeRel"<br/>
<br/>
# MOS applications build hints:
 - use SDK 1.5.1 https://github.com/raspberrypi/pico-setup-windows/releases<br/>
 - ignore linker (ld) errors<br/>
 - for GUI VSCode build mode do not miss to set build Configuration to use "GCC 10.3.1. arm-none-eabi" and "Release" (or "MinSizeRel")<br/>
 - lookup for appropriated "obj" file, rename it and use as executable<br/>

# OS syscalls
TBA

# Murmulator OS tips
Murmulator OS (M-OS to make it short) has no specific levels of execution like kernel and application. All code parts (kernel/application) executes on the same level (like it was in good old DOS).<br/>
<br/>
M-OS uses a mono-kernel architecture, it means we have no separate kernel modules, all kernel related code is precompiled, prelinked and preinstalled on hardware. Only application level code is replaceable while kernel is working.<br/>
<br/>
M-OS is based on FreeRTOS port for RP2040 (Base version: FreeRTOSv202212.01. Examples used: https://github.com/FreeRTOS/FreeRTOS-Community-Supported-Demos/tree/3d475bddf7ac8af425da67cdaa2485e90a57a881/CORTEX_M0%2B_RP2040) which is running on core#0 of the RP2040. No SPI support for now. System time slice (tick) used by FreeRTOS = 1ms.<br/>
<br/>
M-OS manages access to<br/>
 - SRAM (256+4+4KB installed on RP2040),<br/>
 - PSRAM (4-8MB installed on Murmulator board since v.1.3),<br/>
 - FLASH ROM (2-16MB installed on Rasperry Pi Pico),<br/>
 - SD-CARD (FAT32, connected to Murmulator board),<br/>
 - VGA/HDMI/TV adapter (222-color schema, installed on Murmulator board),<br/>
 - PS/2 keyboard (connected to Murmulator board),<br/>
 - Kempston (Dendy 8-bit) Joystick (connected to Murmulator board),<br/>
 - Sound devices (PWM 12-bit stereo + "speaker" or TDA1387T/PCM5102A DAC chip in "PCM" build versions)<br/>
<br/>
Other types of<br/>
 - video outputs: TFT/ILI9341/...;<br/>
 - inputs: USB HUD devices, PS/2 and other mouse types, Wii Joystick...;<br/>
to be supported later.<br/>
<br/>
M-OS is installed as bootable application for RP2040 on Rasperry Pi Pico FLASH ROM.<br/>
Addresses map (16MB flash):<br/>
10000000..10001000h - .boot2       - contains 4k startup block<br/>
10001000..10FE0000h - 4063 M-OS managed 4k pages, that may be provided to or shared with application level<br/>
  incl. pages, reserved while a pico-launcher compatible firmware is installed:<br/>
  10FBF000..10FC0000h - the original first sector of the firmware<br/>
  10FC0000..10FC1000h - description of M-OS as the owner of the boot<br/>
10FE0000..10FFF000h - .text        - contains 124k of M-OS core<br/>
10FFF000..11000000h - .sys_table   - contains 4k table of pointers to functions, M-OS provides for application level<br/> 
(memmap.ld to be provided)<br/>
<br/>
M-OS application should try to reuse functions from OS instead of linking other libraries.<br/>
M-OS application should not use malloc/calloc/free functions from standard library, but call specific wrappers provided in m-os-api.h (TBA - full list of functions)<br/>
<br/>
Example of application level wrapper definition (will be provided whole set of wrappers in the m-os-api.h header file):<br/>

#define M_OS_API_SYS_TABLE_BASE ((void*)0x10FFF000ul)<br/>
static const unsigned long * const _sys_table_ptrs = M_OS_API_SYS_TABLE_BASE;<br/>
typedef void (*draw_text_ptr_t)(const char *string, uint32_t x, uint32_t y, uint8_t color, uint8_t bgcolor);<br/>
#define _draw_text_ptr_idx 25<br/>
#define draw_text ((draw_text_ptr_t)_sys_table_ptrs[_draw_text_ptr_idx])<br/>
<br/>
So it will be possible to call draw_text the same way as for case graphics.h and VGA/HDMI/TV driver exists, but without it.<br/>

# M-OS commands
cls - clear screen<br/>
dir / ls [dir] - show directory content. Use Ctrl+C to interrupt.<br/>
rm / del / era [file] - remove file (or empty directory)<br/>
cd [dir] - change current directory, `cd ..` - to the parent one<br/>
cp [file1] [file2] - copy file1 as file2<br/>
mkdir [dir] - create directory<br/>
cat / type [file] - type file. Use Ctrl+C to interrupt.<br/>
rmdir [dir] - remove directory (recurive)<br/>
elfinfo [file] - provide .elf file info<br/>
psram - size, ID, speed and errors of PSRAM, its content is overwritten. Use Ctrl+C to interrupt.<br/>
swap - settings, speed and errors of swap, its content is overwritten. Use Ctrl+C to interrupt.<br/>
sram - reference speed of SRAM, to compare with `psram` and `swap`. Use Ctrl+C to interrupt.<br/>
cpu - show current CPU freq. and dividers, `cpu [NNN]` - change freq. to NNN MHz (124 - 449, the closest supported one is set; HDMI needs 252 or more), `cpu [VCO] [N1] [N2]` - the same by PLL settings, like `cpu 1512 4 1`<br/>
mem - show current memory state<br/>
set - show or set environment variables<br/>
mode [#] - set video-mode, for now it is supported:<br/>
<li>
 <ul>0 - 53x30, 1 - 80x30, 2 - 100x37, 3 - 128x48, 4 - 256x256x2-bit, 5 - 512x256x1-bit, 6 - 320x240x4-bit, 7 - 320x240x8-bit, 8 - 640x480x4-bit - for VGA</ul>
 <ul>0 - 53x30 and 1 - 80x30, 2 - 320x240x4-bit for HDMI</ul>
 <ul>0 - 53x30, 1 - 320x240x8-bit for TV (RGB) and SOFTTV</ul>
 <ul>Only one mode is available without a driver from the SD-card (see "Video drivers"): 1 for VGA, 0 for HDMI and TV</ul>
</li>
less - show not more than one page of other command in pipe, like `ls | less`. Use Ctrl+C for exit.<br/>
hex [file]/[@addr] - show file or RAM as hexidecimal dump. Use Ctrl+C to interrupt.<br/>
tail [-n #] [file] - show specified (or 10) last lines from the file. Use Ctrl+C to interrupt.<br/>
os_update [file] - update M-OS from the *-murmulator-os-*.uf2 file, the firmware installed by M-OS stays in place<br/>
usb [on/off] - start a process to mount murmulator CD-card as USB-drive (NESPAD [B] button in mc)<br/>
mc - Murmulator Commander, use [CTRL]+[O] to show console, and [CTRL]+[Enter] for fast type current file path<br/>
<li>
 <ul>[Ins] - mark a file. [F5], [F6] and [F8] are applied to all of marked files</ul>
 <ul>[Left], [Right] - change width of the panels, [Home], [End], [PgUp], [PgDn] - fast navigation</ul>
 <ul>[SHIFT]+[F4] - create a new file, [SHIFT]+[F5], [SHIFT]+[F6] - copy or move (rename) in the same folder</ul>
 <ul>[CTRL]+[F3], [F4], [F6], [F7], [F8] - sort by name, extension, size, do not sort, sort by date (second time - in reverse order)</ul>
 <ul>[CTRL]+[R] - reread folders, [Esc] - cancel copying or removing</ul>
</li>
mcview [file] - Murmulator Commander Viewer, use [Up], [Down], [PgUp], [PgDn], [Home], [End] for navigation, [Esc] or [F10] for exit<br/>
mcedit [file] - Murmulator Commander Editor<br/>
mv [from_file_name] [to_file_name] - move/rename the file<br/>
gmode [#] - simple graphics mode test<br/>
font [width] [height] - show/set font size for graphics modes, like `font 6 8`<br/>
blimp [n1] [n2] - simple sound test. [n1] number of cycles, [n2] OS ticks between high and low levels (1/freq.)<br/>
wav [file] - .wav files player: PCM, 1 or 2 channels, 8, 16, 24 or 32 bits, up to 96 kHz. Use Esc or Ctrl+C to interrupt.<br/>
mp3wav [file.mp3] - MP3 player (MPEG 1/2/2.5 Layer 3, use [Esc] or Ctrl+C to stop it), it is based on Helix decoder.<br/>
mp3wav [file.mp3] [file.wav] - convert the file to 16-bit PCM .wav.<br/>
basic [file] - tiny basic interperator implementation (by Stefan Lenz, see https://github.com/slviajero/tinybasic for more info). Use Ctrl+C to stop the program, once more - to leave the interpreter. Examples: [apps/basic/examples](apps/basic/examples).<br/>
ps - list of "processes" (FreeRTOS tasks).<br/>
kill [n] - send SIGKILL to a "process" (FreeRTOS task), [n] - task number returned by the `ps` utility.<br/>
dhrystone [n] [kHz] - small performance test (see: https://github.com/DnCraptor/arm_benchmarks)<br/>
whetstone [n] - MIPS (whetstone) performance test (see: https://github.com/DnCraptor/arm_benchmarks)<br/>
<br/>
[cmd] &gt; [file] - output redirection to file<br/>
[ENTER] - start command / flash and run .uf2 file in "demo" format (NESPAD [A] button in mc)<br/>
[TAB] - autocomplete, the common part of names is added if there are several ones<br/>
[UP] / [DOWN] - previous / next command from the history<br/>
[BACKSPACE] - remove last character<br/>
[CTRL]+[SHIFT] - rus/lat<br/>
[CTRL]+[ALT]+[DEL] - reset (NESPAD [SELECT]+[B])<br/>
[CTRL]+[TAB]+[+] - increase CPU freq.</br>
[CTRL]+[TAB]+[-] - decrease CPU freq.</br>
[ALT]+[0-9]+[0-9]+[0-9] - manual enter some character by its decimal code (CP-866 codepage)<br/>
[ALT]+[Enter] - try to use flasg instead of RAM to launch application (from `mc`)<br/>
<br/>
# M-OS system variables
CD - current directory, file names are counted from it, if they are not started by `/`<br/>
BASE - base directory with commands implementations<br/>
SWAP - swap settings: file, its size, size of the part in SRAM and size of the page. `SWAP=/tmp/pagefile.sys 1M 16K 4K` is the default, the sizes can be omitted. The page is 512, 1K, 2K, 4K, 8K, 16K or 32K, the other sizes are multiples of it, there are up to 32767 pages. `SWAP=NO` - without swap. The file cannot be changed or removed while swap is on. After an error of the SD-card swap is switched off till reboot<br/>
COMSPEC - a path to command interpretator<br/>
PATH - list of directories to lookup for applications (after BASE and CD)<br/>
Directories in the config.sys are counted from the root of SD-card.<br/>
GMODE - set initial graphics mode<br/>
DRIVER - file of the video driver, `/MOS/vga.drv`, `/MOS/hdmi.drv`, `/MOS/rgb.drv` or `/MOS/softtv.drv` is used by default (see "Video drivers")<br/>
TV - system of the software composite TV: `NTSC` (default) or `PAL`<br/>
CPU - set initial CPU freq. in MHz (see `cpu`), 252 is the default. `GMODE=3` (128x48) of `vga.drv` needs `CPU=378`<br/>
TEMP - specify a folder with temporary files<br/>

# Video drivers
The firmware contains simple drivers for VGA, HDMI, TV (RGB) and software composite TV with one text mode for each of them. Since v.0.5.0 all of other modes are in the drivers on the SD-card: `vga.drv`, `hdmi.drv`, `rgb.drv` and `softtv.drv` in /MOS folder. The file for the current output is loaded on start and replaces the built-in driver. If there is no such file or it is not able to start, the built-in driver stays.<br/>
`DRIVER=/MOS/my.drv` in the config.sys selects another driver. It is ignored, when the output is selected by a key on start: a driver for this output is used.<br/>
Press [F8] and hold on the Murmulator reset or power-on, to start with the built-in driver, for example in case there is no picture with the loaded one.<br/>
VGA or HDMI is detected on start by the connected monitor, as M-OS for RP2350 does. If the result is not certain, for example the monitor is off, the default output of the build is used. An output selected by a key or by DRIVER has priority.<br/>
Press [1], [2], [3], [4] or [5] and hold on the Murmulator reset or power-on, to select VGA, HDMI, TV (RGB), SOFTTV or SOFTTV in PAL. `DRIVER=/MOS/softtv.drv` in the config.sys does it without a key.<br/>
TV (RGB) is another output: timing of PAL with separate R, G and B lines and no color subcarrier, so it is always black and white on a composite input.<br/>
Software composite TV (SOFTTV, based on `tv-software` of pico-launcher) is NTSC, or PAL by `TV=PAL` in the config.sys or by [5] on start. The signal is on the pins of VGA/RGB, as in the TV-SOFT builds of the other firmwares for Murmulator. Text is black and white, since color makes thin letters unreadable; 320x240 graphics of `softtv.drv` is in color.<br/>

# Boot-loader mode
If uf2 application was started from M-OS, and such application is not designed for M-OS, it is possible to return to M-OS only via reboot:<br/>
Press [F10] (DPAD [START]+[SELECT]) and hold on the Murmulator reset or power-on, in this case uf2 application will be repaired you will return to last saved on Flash.<br/>
Press [F11] or [SPACE] (DPAD [SELECT]) and hold on the Murmulator reset or power-on, in this case uf2 application startup will be skip and you will return to the M-OS. And in case DPAD [B] button is also hold, it automounts SD-Cart as USB-drive.<br/>
Press [F12] or [ENTER] (DPAD [START]) and hold on the Murmulator reset or power-on, in case you want to start USB-drive mode prior starting M-OS.<br/>
Press [TAB] (DPAD [A]) and hold on the Murmulator reset or power-on, in case you want to replace default output by seconday driver.<br/>
Press DPAD [B] and hold on the Murmulator reset or power-on, in case you want to switch default output to third output (TV (RGB) for VGA or HDMI by default). `DRIVER=/MOS/rgb.drv` in the config.sys does it without a gamepad.<br/>
Press [HOME] and hold on the Murmulator reset or power-on, in case you want  start USB-drive mode prior starting M-OS.<br/>
Press [ESC] and hold on the Murmulator reset or power-on, to boot (skip waiting for other key-cases).<br/>

# pico-launcher compatibility
Since v.0.3.7 M-OS is a boot owner for firmwares with embedded [pico-launcher](https://github.com/DnCraptor/pico-launcher) (pico-nes, pico-lynx, ...). When another .uf2 file is selected in the menu of such a firmware, it asks M-OS to flash it: the board is restarted, M-OS checks the file, writes it and starts the new firmware. M-OS itself stays installed.<br/>
<br/>
 - Flash the first firmware by M-OS v.0.3.7 or later (`[ENTER]` on the .uf2 file). A firmware, flashed by an older M-OS or before the update of M-OS, should be flashed once again.<br/>
 - The firmware should leave the last 260 KB of the flash free. A bigger one (or a one without pico-launcher) is started in the old way, and it is not able to flash the others by M-OS.<br/>
 - The file is checked before the flash is changed. In case it is damaged, is not for RP2040, or occupies the flash of M-OS, the previous firmware is started again.<br/>
 - If writing is interrupted, M-OS is started instead of the incomplete firmware. The only exception is a power loss at the moment when the very first sector is written: M-OS should be installed again (BOOTSEL) in this case.<br/>
 - "Demo" .uf2 files (M-OS applications) may be started from M-OS only.<br/>
 - The video output is the same as on the last flash from M-OS.<br/>

# TODO
- [ ] PCp1 builds, and VGA, RGB and sound of m2p1 builds are not tested on hardware
- [x] v.0.6.2 on Murmulator 2.0 (m2p1): stable start on 252 MHz, HDMI, USB from `mc` does not break the picture
- [ ] Software composite TV (SOFTTV, NTSC and PAL) and detection of VGA or HDMI on start are not tested on hardware
- [ ] TFT ST7789 and ILI9341: there is no driver for M-OS, only the pins are described in CMakeLists.txt
- [ ] m2p1: PSRAM is not supported, there are no `PSRAM_PIN_*` for this board in CMakeLists.txt
- [ ] PCp1: USB keyboards are not supported
- [ ] Applications (`apps/*/CMakeLists.txt`) are still built with `-w`, headers from `api` have warnings
