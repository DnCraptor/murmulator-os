# Changelog

## 0.6.3 - 2027-01-01
M-API v.28
- Text of the software composite TV (SOFTTV) is brighter, the white level is the maximum of the DAC: there is no color in the text. Graphics is the same.
- Names of the files: `TV` instead of `RGB`, like `m1p1-murmulator-os-VGA-HDMI-TV-I2S-0.6.3.uf2`. `DRIVER=/MOS/rgb.drv` and `rgb.drv` are the same.

## 0.6.2 - 2026-12-31
M-API v.28
- M-OS starts on 252 MHz instead of 378, config.sys of the release does not raise it: HDMI has an integer divider on this frequency. `CPU=378` in the config.sys returns the old one.
- 53x30 text of HDMI, RGB and SOFTTV: a line is prepared 2 times faster, its font is in RAM (a free part of SCRATCH_X) and does not wait for flash.
- HDMI: DMA has priority on the bus.

## 0.6.1 - 2026-12-30
M-API v.28
- PAL for the software composite TV: `TV=PAL` in the config.sys or [5] on start, NTSC is the default.
- VGA or HDMI is detected on start by the connected monitor, the default output of the build is used, if the result is not certain.
- The output is kept, when a firmware with pico-launcher asks M-OS to flash another one: it did not work for SOFTTV and for an output selected by DRIVER.
- The message about a missing file of the video driver says, that the file is not found.
- Text colors in 320x240x8-bit mode of TV (RGB and SOFTTV): the console was on a light gray background.
- The old driver `drivers/tv-software`, that was not built, is removed.

## 0.6.0 - 2026-12-30
M-API v.28
- Software composite TV output (SOFTTV, NTSC) on the pins of VGA/RGB, it is based on the driver of pico-launcher. The firmware has 53x30 text mode, `softtv.drv` adds 320x240 graphics.
- [1], [2], [3] and [4] on start select VGA, HDMI, RGB and SOFTTV.

## 0.5.2 - 2026-12-30
M-API v.27
- Names of the files start with the board, as for the other firmwares: `m1p1-murmulator-os-VGA-HDMI-RGB-I2S-0.5.2.uf2`.
- `mc` detects an update of M-OS with such a name, the old names are supported too.

## 0.5.1 - 2026-12-30
M-API v.27
- `os_update`: the whole file is read and checked before the flash is changed, then it is written by a code located in RAM. The old utility used the kernel while it was overwritten, so an update to a different version was able to stop halfway. The installed firmware stays in place after an update.
- DPAD [B] on start selects RGB (TV), it was HDMI for both of [A] and [B].
- Names of the files are different for different default outputs.
- Text in the graphics mode 4 (256x256) with the font 8x16: only the first and the last pixels of a line were correct.
- SD-card with FAT12: a wrong pointer was used to count the free space.
- All of the compiler warnings in the kernel are fixed, `-w` is removed.
- The old driver `vga-bk.drv` is removed.

## 0.5.0 - 2026-12-30
M-API v.27
- Loadable video drivers `vga.drv`, `hdmi.drv` and `rgb.drv` in /MOS folder, `DRIVER=` in the config.sys. The firmware has simple built-in drivers with one text mode for each of the outputs, [F8] on start keeps the built-in one.
- Applications have 6 KB more of RAM.
- Fixed: color of the cursor in text modes, size of the console in the graphics mode for RGB, the last column of 80x30 on HDMI.

## 0.4.0 - 2026-12-30
- MEZ: a compact format of applications, the whole /MOS folder is twice smaller. Applications in .elf format are still supported.

## 0.3.14 - 2026-12-30
- `wav`: rewritten, 8, 16, 24 and 32 bits, up to 96 kHz, short files do not hang it.

## 0.3.13 - 2026-12-30
- Exact sample rate of the sound.
- `mp3wav`: MP3 player, fixes of the converter.
- `basic`: input, [Ctrl]+[C], files, graphics, examples.

## 0.3.12 - 2026-12-30
- PSRAM may be used by several tasks at once.
- `psram`, `sram`, `swap`: common test, errors of addressing are found too, [Ctrl]+[C] stops the test at once.

## 0.3.11 - 2026-12-30
- Swap: tasks do not disturb each other, the swap file cannot be changed while it is in use, it is switched off after an error of the SD-card. `SWAP=NO`, sizes can be omitted.
- Tasks do not hang after an error of the SD-card.

## 0.3.10 - 2026-12-30
- CPU freq.: the closest supported one is set, video, sound, gamepad, PSRAM and the OS tick are adjusted to it. `CPU=` in the config.sys does not hang on an unsupported value.
- `cpu`: settings in MHz.

## 0.3.9 - 2026-12-30
- Names of files are counted from the current directory, `..` is supported, on exFAT too.
- [TAB]: applications from /MOS, common part of several names, works after `|` and `>`.
- `cmd`: fixes of the history. `cd`: any directory from the current one. `cp`: errors are not ignored.
- Keyboard is polled more often.

## 0.3.8 - 2026-12-30
- Loader of applications is rewritten: bounds and errors of reading are checked, the flash is changed only after a successful load.
- Fixes of pipes, memory leaks, the history, PATH and of the USB-drive.
- `mc` and `mcview`: rewritten in a compact way.

## 0.3.7 - 2026-12-30
M-API v.26
- Support of firmwares with embedded pico-launcher: M-OS flashes another .uf2 on their request and stays installed.
- Boards: Murmulator 2.0 with RP2040 (m2p1) and Olimex RP2040-PICO-PC (PCp1).

## 0.3.6 - 2026-08-17
- Extended API of applications, fixes of swap.
- I2S sound: bug-fix.

## 0.3.5 - 2025-03-19
- [BACKSPACE] in `mc`: return to the upper folder.
- `wav2rom` and `mp3wav` utilities.
- M-OS does not start without /MOS/cmd file.

[Earlier releases](https://github.com/DnCraptor/murmulator-os/releases)
