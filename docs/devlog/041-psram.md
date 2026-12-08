# 041: Eight megabytes of somewhere else: hw2's PSRAM

The RP2350 Pi Console has an APS6404L next to its flash: 8 MiB of PSRAM
on the same QSPI bus, chip select on GPIO 0. Until today the firmware
didn't know. Font previews (devlog 040) were the first thing to ask for
a screen's worth of heap twice over, and scrollback and Sixel pages are
queuing up behind them, so it was time.

![The boot banner's new line](img/041-psram-banner.jpg)

## What it took

Nearly nothing, because arduino-pico already does the hard part. Two
lines tell it the chip is there:

- `#define RP2350_PSRAM_CS (0u)` in the variant's `pins_arduino.h`
- `"psram_length": 8388608` in the board's JSON, for the linker script

and the core then detects and sizes the chip before `main`, maps it at
0x11000000 and puts a heap of its own on it (`pmalloc`; `malloc` stays
in SRAM). No library to choose: this is the platform's own.

`lib/hal/coldmem.h` is our face for it: size, free, alloc, release,
retime, and a pattern test. The implementation is C++ because the
core's API is (`src/coldmem_psram.cpp`, beside the card's). On a board
without the chip every call answers "none", so callers test a size and
never an `#ifdef`.

## The two things that could have gone wrong

**Sysclk changes.** The PSRAM's clock is sysclk divided, like the
flash's, and we change sysclk for every video mode (it is the TMDS bit
clock). So both video drivers now call `coldmem_retime()` right after
`board_flash_timing()`. The banner above was taken at 960x540 @ 60,
after that change: a debug build writes a pattern over 4 MiB and reads
it back. **0 bad words, 497 ms.**

**Flash writes.** A settings save erases and programs flash with XIP
off; the PSRAM is unreachable for those ~45 ms and its chip-select
setup could be lost. The SDK saves and restores it around its own
flash calls, and that holds: the test again, straight after a save,
shown on SET-UP's message line (debug builds only).

![0 bad words after a save](img/041-psram-after-save.jpg)

(789 ms there, not 497: SET-UP with a preview is a busier screen, and
the render interrupt takes its share. This is slow memory. The test is
about 5-8 MiB/s for a write and a read of each word.)

## The rule

Now in STYLE.md, section 6: **nothing the scanline path or an interrupt
reads may live in PSRAM.** Slow on a cache miss, absent during a flash
write. It is the cold store; what gets drawn is copied to SRAM first.

## Not done, not known

- Nothing uses it yet. Scrollback, Sixel pages and the font previews'
  second grid are the candidates (plan step 1d, `machine_memory`).
- The chip's maximum clock (109 MHz, arduino-pico's default) was not
  checked against the datasheet by us.
- Only tried at 960x540 @ 60's sysclk. Other modes go through the same
  retime call but were not run.
- Seen in passing: every save drops the USB keyboard for about 1.5 s
  (`[ghost] no answer for 1500 ms`, then a re-attach). That is the
  flash write starving PIO-USB, and older than today.
