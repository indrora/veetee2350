# 044: A named list, a timing line, and saying no with arithmetic

No picture with this one yet: the capture card is off the bench while
the modes are walked through on the real monitor by hand, and the board
was not to be touched. **Nothing below had been flashed when this was written** (it was the same evening, and looked at on the real monitor by hand; the cryptic `(no:40Hz)` marks it describes lasted one build, see 045). Host tests
only; a capture goes here when the board is free.

## The fixed list, by name

The fixed modes now cover the list asked for:

| Name | Mode | Clock | Text (8x16) | Status |
|---|---|---|---|---|
| VGA (4:3) | 640x480 @ 60 | 252 MHz | 80x30 | old |
| SVGA (4:3) | 800x600 @ 60 | 360 MHz | 100x37 | devlog 042 |
| XGA (4:3) | 1024x768 @ 40 / 30 | 372 / 288 MHz | 128x48 | devlog 042 |
| WVGA (5:3) | 800x480 @ 60 | 295 MHz | 100x30 | old |
| WXGA (16:10) | 1280x800 @ 32 | 372 MHz | 160x50 | **new** |
| FWVGA (16:9) | 854x480 @ 60 | 312 MHz | 106x30 | **new** |
| qHD (16:9) | 960x540 @ 60 | 372 MHz | 120x33 | old |
| WSVGA (16:9) | 1024x576 @ 53 | 372 MHz | 128x36 | **new** |

The three new ones are the generator's timings (devlog 043) written
into the table, and a test holds them to it. 854x480 makes a true 60
Hz. The other two cannot: 53 and 32 Hz is all a 37.2 MHz pixel clock
gives them, so on a monitor whose range starts at 56 Hz SET-UP offers
them as "out of its range; asks to keep". None of the three has been
seen on a monitor.

Left out: **FWQVGA (432x240)**. There is no timing for it a monitor
takes: at our slowest clock, 240 lines need 709 in total to come out
at 60 Hz. The real way to show 432x240 is doubled inside 854x480, and
that is renderer work for another day.

Kept, though not on the list: 720x480, 640x480 @ 72, 1280x720 @ 30 and
24, 1024x768 @ 30. Saved settings keep meaning what they meant.

One piece of housekeeping came with it. Monitor slots used to be
numbered straight after the fixed modes, so adding three fixed modes
would have renumbered a slot somebody had saved. They now start at 24,
clear of the fixed ids for good; settings went to version 15, and a
version 14 record with a slot in it is moved across.

## One table of timings, and SET-UP shows it

The fixed timings lived twice, once in each video driver's own shape.
They are now one table in `lib/videomode`, which both drivers read and
copy into RAM (core 1 must not read flash), picking the core voltage
from the clock. For the five modes that were libdvi's own, the numbers
were checked against its `dvi_timing.c`: identical.

With the timings somewhere pure code can see them, the Display page
spells out the selected mode, changing as Left and Right change it:

    Timing: 59.84 Hz, 33.6 kHz, 37.20 MHz.  H 960 fp 16 sync 32+ bp 96
    = 1104.  V 540 fp 2 sync 6+ bp 15 = 563.  Sysclk 372 MHz.

Frames, lines and pixels a second; each direction as picture, front
porch, sync with its polarity, back porch, total; and the clock the
mode runs the chip at.

## Saying no with arithmetic

The monitor's list on that page now marks what we cannot show, worked
out rather than tried (`videomode_reach`):

    1920x1080@60(no:big) 640x480@60 800x600@60 1024x768@60(no:40Hz)
    1152x864@60(no:32Hz) ... 1920x1080i@60(no)

- **big**: over 1280 wide (the line buffers) or 1024 tall.
- **NHz**: it fits, but that is the most frames a second there are,
  and the monitor's range (or 50 Hz, if it gives none) starts higher.
- plain **no**: interlaced.

Is "no" final? The timings pasted in from the other HSTX firmware go
to 640 Mbit/s and beyond, where we stop at 372. They get there by
clocking HSTX at sysclk instead of sysclk / 2. That is open to us too,
but it leaves 5 sysclk cycles a pixel, and this renderer takes 5.7 on
one core. HSTX has taken TMDS encoding off core 1, which now mostly
waits; a renderer drawing alternate lines on both cores would have 10
cycles a pixel again at twice the pixel clock, and 1024x768 @ 60 and
1280x720 @ 60 (56 and 64 MHz reduced) would be in reach. That is the
next real step for resolution, and it is a renderer project, not a
table entry. Until then the marks are true.
