# 034 — A second board

*2026-12-07*

No capture this time, and that is the point of the entry: the new board
has no picture yet. What it has is a white LED blinking once a second.

The user designed their own board around the Waveshare RP2350-PiZero's
core: the RP2350 Pi Console, "hw2". Same chip, same flash, and almost
every pin the firmware cares about somewhere else. DVI moves from PIO on
GPIO 32-39 to the HSTX pins. The USB host port moves above GPIO 31. Two
real UARTs, one of them RS-232 on an RJ45. A PS/2 socket, PSRAM, a power
button. And GPIO 44, which on the Waveshare board is a DDC line and on
this one, held low, switches the board off.

That last one decided the design. Until now every driver kept its own
pin numbers in `#define`s at the top of the file. A stale one on hw2
isn't a dark screen, it's a dead board.

## One struct says what the machine is

`lib/hal/machine.h` has a `struct machine`, and each board has one file
that fills it in: `machine_pizero.c`, `machine_console.c`. The USB
host's pins and PIO blocks, the SD slot's SPI pins, the UART and its
pins, and the LED come from there now. The build picks the board with
one flag, and `machine.h` refuses to compile without it.

Compile time, not a probe at boot: working out which board you're on by
wiggling pins means wiggling GPIO 44.

The plan (`docs/plan-board-split.md`) goes further than this entry:
line ports and video become driver structs with function pointers, and
the render planner gets a sibling for HSTX. Today is the smallest slice
that puts our code on the new copper.

## A video driver that draws nothing

hw2's DVI needs an HSTX driver that doesn't exist. But a terminal is
mostly not video, so `video_none.c` implements `video.h` and never
calls the scanline. The one subtle part is `video_in_gap()`: the main
loop feeds the terminal mostly during vertical blanking, so "always in
the gap" or "never" would each be a state the real driver never shows
it. It keeps time like a 60 Hz frame instead, 1.4 ms in every 16.7.

## First boot

The board arrived blank and enumerated in BOOTSEL, which already said
the power-hold circuit, the crystal and USB were right. Then:

| What | How we know |
|---|---|
| Flash (W25Q128) | picotool wrote 883 KiB and verified it |
| Our code runs | `VeeTee 2350 boot: RP2350 Pi Console rev A, last reset: RUN pin` on UART1, read with a USB-TTL adapter |
| Main loop | the ACT LED blinks at 1 Hz (the user: "ooh, we get blinkylight") |
| Native USB | the CDC line port and the automation HID enumerate; upload by 1200-baud touch works |
| The terminal itself | `ESC [ 6 n` down the USB line answers `ESC [ 8 ; 1 R` |
| SD card on its new pins | F12 twice: `[shot] saved /screens/0003.bmp (461 ms)` |

The boot line on the UART is an exception to our own rule that debug
text never goes down the line. It is behind its own flag
(`env:console-bringup`) and says why in `boot_hello()`: on a board with
no proven USB and no picture, the UART is all there is.

It booted first time. The pin map came from the session that drew the
schematic, and was checked against a netlist exported from it before a
line of this was written: all 48 GPIOs agreed.

## What isn't proven

PSRAM, the RS-232 port, UART receive, the USB host port (it needs a
PIO-USB that can set the PIO GPIO base), PS/2, the power button, and
every HDMI pin. And none of today's changes have run on the Waveshare
board yet: its builds pass and the host tests pass, which is not the
same thing.
