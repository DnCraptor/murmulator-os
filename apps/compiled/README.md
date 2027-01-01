# murmulator-os
Murmulator OS v.0.6.3<br/>

# Hardware needed
Raspberry Pi Pico (RP2040)<br/>
Sources are "in-progress" state and testing now only on Murmulator devboard with VGA/HDMI/TV(RGB) output.<br/>
Simplest Murmulator schema is availabele there: https://github.com/AlexEkb4ever/MURMULATOR_classical_scheme<br/>
![Murmulator Schematics](https://github.com/javavi/pico-infonesPlus/blob/main/assets/Murmulator-1_BSchem.JPG)
![VGA OR hdmi](./assets/vga_hdmi.jpg)

# This Archive
Extract MOS folder to your SD-Card to /MOS folder.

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
basic [file] - tiny basic interperator implementation (by Stefan Lenz, see https://github.com/slviajero/tinybasic for more info). Use Ctrl+C to interrupt.<br/>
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
