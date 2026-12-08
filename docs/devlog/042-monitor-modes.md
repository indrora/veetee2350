# 042: The monitor's modes, the ones a 372 MHz clock can reach

SET-UP has listed what the monitor says it takes since devlog 039. The
question now: can we *drive* those, rather than our own short list?

## The arithmetic first

The monitor on the bench (an EVGA XR1 Lite capture box) lists:

| It lists | Standard pixel clock | TMDS bit clock |
|---|---|---|
| 640x480 @ 60 | 25.175 MHz | 252 MHz: we do this |
| 800x600 @ 60 | 40 MHz | 400 MHz |
| 1024x768 @ 60 | 65 MHz | 650 MHz |
| 1280x720 @ 60 | 74.25 MHz | 742 MHz |
| 1152x864, 1280x960, 1280x1024 @ 60 | 81-108 MHz | 0.8-1.1 GHz |
| 1920x1080 @ 60 | 148.5 MHz | 1.5 GHz |

Our ceiling is a 372 MHz bit clock: 37.2 MHz of pixels. That is the
RP2350 at 1.3 V, and HSTX running at 186 MHz where its datasheet says
150. So at the timings the monitor *lists*, only the first row is ours.

Two things bend that:

1. **Reduced blanking.** A standard timing spends a fifth of its clock
   on blanking a CRT needed for its beam to fly back. CVT's reduced
   blanking gives a line 160 pixels of it, whatever the width. 800x600
   then needs 36 MHz instead of 40, at a true 60 Hz.
2. **Fewer frames.** Past that, the only thing left to give is the
   frame rate: 1024x768 with reduced blanking is 40 Hz at our ceiling,
   or 30 Hz at a gentle 288 MHz and 1.2 V.

Neither is a mode the monitor lists as such, so whether it locks is an
experiment, which is exactly what SET-UP's trial (devlog 038) is for.

## The experiment

Three modes added to the table, numbers from the CVT 1.1 reduced
blanking rules (48 front, 32 sync, 80 back; hsync positive, vsync
negative and 4 lines for 4:3; at least 460 us of vertical blanking),
with the back porch padded until the frame rate comes out round and the
clock is a multiple of 12 MHz for the USB host:

| Mode | Total | Pixel clock | sysclk | Text (8x16) | On the XR1 |
|---|---|---|---|---|---|
| 800x600 @ 60.00 | 960 x 625 | 36.0 MHz | 360 MHz, 1.30 V | 100x37 | **locks** |
| 1024x768 @ 40.02 | 1184 x 785 | 37.2 MHz | 372 MHz, 1.30 V | 128x48 | **locks** |
| 1024x768 @ 29.99 | 1184 x 811 | 28.8 MHz | 288 MHz, 1.20 V | 128x48 | **locks** |

![800x600 at 60 Hz, reduced blanking](img/042-800x600.jpg)

800x600 went straight in without a trial: the monitor lists 800x600 @
60, and that is what it got, if not with VESA's porches. The 1024x768s
it does not list at 40 or 30 Hz, so they came up on trial:

![1024x768 at 40 Hz, on trial](img/042-1024x768-trial.jpg)

The renderer's tallest screen went from 720 to 768 lines for this (two
per-scanline tables, 96 bytes). PSRAM passes its pattern test at 360
MHz as it did at 372.

## What this is not, yet

- It is three more fixed modes, not "the monitor's modes". The next
  step is to make the table at boot: for each size the monitor lists
  that fits the renderer, the best timing our clock reaches (its own
  detailed timing where that fits, reduced blanking at 60 Hz where
  that fits, else the highest refresh that does). That means settings
  storing a size and rate rather than an index into a fixed table.
- One sink. A capture box is forgiving; a desktop monitor's scaler may
  refuse 40 Hz. The trial catches that, by design.
- The PIO driver (Waveshare board) has the same three timings in its
  table and has not run them.
- The numbers in video_modes.h's budget table for the new modes are
  scaled from the measured per-pixel costs, not measured.
