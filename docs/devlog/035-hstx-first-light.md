# 035 — First light on HSTX

*2026-12-07*

![hw2's first picture: colour ramps and text over HSTX, captured from HDMI](img/035-hstx-first-light.jpg)

An hour after the second board blinked its LED (devlog 034), it has a
picture. The RP2350 Pi Console's DVI pairs are on GPIO 12-19, the pins
of the chip's HSTX block, so the Waveshare board's driver (libdvi on
PIO, TMDS-encoding every pixel on core 1) is no use to it. This is a
new driver, `lib/hal/video_hstx.c`, and the picture above is its first
build.

## What HSTX does for us

HSTX is a fast serialiser with a TMDS encoder in front. You push 32-bit
words into a FIFO. A word is a command or the data for one: "send these
three symbols 96 times" for blanking and sync, "encode the next 640
pixels" for picture. Tell it where red, green and blue sit in a pixel
and RGB565 goes straight in, two pixels a word.

So core 1's whole job on the Waveshare board, about 4350 cycles a line
of encoding, doesn't exist here.

## Three channels, one buffer a line

Two references, both read and neither vendored: pico-examples'
`dvi_out_hstx_encoder`, and Pimoroni's driver as shipped in Adafruit's
DVI-HSTX library. They agree on the register values and differ on how
to feed the FIFO.

The example plays each line as two DMA transfers, commands then pixels,
on two channels that take turns. The commands fit in the FIFO whole, so
the interrupt that sets up the next transfer has only as long as the
FIFO takes to drain a few words. Pimoroni's plays a line as one
transfer, on three channels in a circle, with the comment that two
"was insufficient to avoid issues with the IRQ". With three, the
channel you just reprogrammed isn't needed for two more lines.

We took the second scheme. Core 1 does nothing but that interrupt: copy
the next rendered line out of the ring into a buffer that already has
its seven command words at the front, point the idle channel at it,
sleep.

## The same renderer, untouched

Everything the rest of the firmware sees is as it was: core 0 renders
RGB565 lines into a ring from a doorbell interrupt, the main loop
writes to the screen in the blanking gap, the safety valve yields when
rendering overruns. `render.c` didn't change by a byte; this is stage A
of the plan (`docs/plan-board-split.md`), the existing frame planner on
a new driver.

One thing had to be invented. When a line isn't ready, libdvi's core 1
loop waits for it. An interrupt can't wait. So each line in the ring
carries its number, and the interrupt takes the line it is about to
show or nothing; a late line is dropped rather than shown a row too
low.

## Pins

The board wires its pairs in the order clock, D0, D1, D2 with the even
GPIO as the negative leg, which is neither the order nor the polarity
of the board pico-examples targets. HSTX doesn't care: every output
picks its lane and can be inverted. The lane map is four numbers in
`struct machine`.

Red came out red.

## Numbers

640x480 at 60 Hz, sysclk 252 MHz, from the stats build
(`env:console-stats`):

| | Cycles a line | Of the 8000 budget |
|---|---|---|
| Render, core 0 (average / worst) | 2773 / 3531 | 35% / 44% |
| Copy into the line buffer, core 1 | 2506 | 31% of a core with nothing else to do |
| Starved lines | 0 | |
| Longest pause in rendering | before line 8, 353 277 cycles | 1.4 ms: the blanking gap, where it should be |

Frames arrive at exactly 60 a second. The copy is slow for 320 words
(about 8 cycles each) and nobody has tried to make it fast; it shares
the bus with the DMA it feeds, which has priority.

## Not yet

Only 640x480 @ 60 has been looked at. The other six modes are in the
table with the PIO driver's timings and clocks, untested here. Nothing
reads hot-plug or EDID. And the plan's stage B, a planner that lets
HSTX repeat a background colour itself instead of being fed it pixel
by pixel, waits on a reason: at these numbers there isn't one yet.
