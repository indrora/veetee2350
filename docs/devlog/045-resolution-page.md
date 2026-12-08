# 045: Resolution gets a page, and the modes that overclock

![The Resolution page on hw2](img/045-resolution-page.jpg)

Written before it was flashed, from host tests and seven builds; the
picture is from the day after, when the capture card came back. What
became of the overclocked modes on the real chip is devlog 046: none of
them hold.

## What was wrong

Devlog 044 put every mode the monitor lists on the Display page, with
a mark on the ones we can't show: `1024x768@60(no:40Hz)`. That reads
like a refusal of 40 Hz. It meant "not at the 60 the monitor wants; 40
is the most we can do". A label that needs a legend under it, and still
gets misread by the person who wrote the hardware, is a bad label.

## What there is now

Enter on Display > Resolution opens a page of its own. Left and Right
on the Display line still step through the modes as before.

```
 VeeTee 2350 SET-UP: Resolution                            BOOTSEL / F3: leave
   Changes when saved: the terminal restarts in the new mode.
   Fixed modes
     640x480 @ 60 Hz                     in use now
     640x480 @ 72 Hz                     outside monitor's range: asks to keep
     ...
     1024x576 @ 53 Hz                    not listed by monitor: asks to keep
     1024x576 @ 60 Hz (overclock)        overclock, 432 MHz: asks to keep
     1024x768 @ 50 Hz (overclock)        overclock, 468 MHz: asks to keep
     ...

   EDID modes: what the monitor lists
     1920x1080 @ 60 Hz                   too big: over 1280x1024
     1024x640 @ 60 Hz (overclock)        overclock, 480 MHz: asks to keep
     1920x1080i @ 60 Hz                  interlaced: not sent
     1024x768 @ 60 Hz                    52 Hz at most; slower ones in Fixed
     1280x1024 @ 60 Hz                   too slow: 32 Hz at most, overclocked

   Timing: 59.97 Hz, 40.5 kHz, 48.00 MHz. H 1024 fp 48 sync 32+ bp 80 = 1184. V
   640 fp 3 sync 6- bp 27 = 676. Sysclk 480 MHz.
```

Two lists. The fixed table, in SET-UP's order; then every mode in the
EDID, in its order. An EDID entry we made a mode for can be chosen. One
we didn't says why in words, and the why is arithmetic
(`videomode_reach`), not a guess: too big for the line buffers,
interlaced, or too slow even at the fastest clock we would dare.

Each mode's row says what choosing it costs: nothing, a trial because
the monitor doesn't list it, a trial because the monitor's range rules
it out, or a trial because it overclocks. The selection is the setting:
Up and Down change it, the timing underneath follows, nothing happens
to the picture until S or F4.

Only modes can be selected, so the reasons are seen by being next to
one: the page scrolls to show what lies between the selected mode and
its neighbours. A monitor with more than a screenful of modes we can't
show in a row will have some of them off the bottom. Known, not fixed.

## Overclocking

372 MHz is where the fixed table stopped: 37.2 MHz of pixels, the
RP2350's top at 1.30 V as far as anybody promises. Chips go further.
Which ones and how far is the chip's business, and the weather's.

So `videomode_fit_clock()` takes a ceiling, and there are two:
`VIDEOMODE_MAX_BIT_KHZ` (372) and `VIDEOMODE_OVERCLOCK_BIT_KHZ` (480).
A timing above the first is "overclocked" and says so in its name.

- Two fixed ones: **1024x576 @ 60** at 432 MHz (the generator's own
  answer) and **1024x768 @ 50** at 468 (hand-padded to 49.97 Hz; the
  generator would take all 480 for 52, and 50 is a rate monitors know).
- Monitor slots: the ordinary clock is tried first. Only if that lands
  outside the monitor's range is an overclocked timing made, and only
  kept if *that* is inside it. On the capture box's EDID (56-61 Hz)
  that turns 1024x640 from "not offered" into 60 Hz at 480 MHz.
- Settings are version 16: a saved monitor slot remembers whether its
  timing overclocks, so the boot before any EDID makes the same one.

## The trial, on high alert

An overclocked mode is never just set. It is always tried, listed by
the monitor or not, because the question isn't the monitor. The trial
is the one from devlog 038 (one boot, Enter keeps, anything else is the
old mode because flash never heard of the new one) with three things
added:

1. **The watchdog is short.** 3 s without a feed, not 8
   (`board_watchdog_alert`): around the clock change itself, and again
   for as long as the question is on screen. The rest of start-up keeps
   8 s; a slow SD card is not a crash.
2. **The chip tests itself** (`board_selftest`): a multiply-shift-divide
   loop with an answer worked out on another machine, a RAM pattern, and
   16 KiB of flash read around the XIP cache against a sum taken at the
   boot clock. On hw2, 64 KiB of PSRAM too. Straight after the clock
   change, twice a second during the question, and once more before
   Enter is allowed to write the mode.
3. **A failed test restarts at once.** A lock-up or HardFault ends in
   the watchdog, and a watchdog reset throws the trial away
   (`board_boot_trial` refuses it). Every road is the old mode, and
   none of them needs a working screen or a key.

A chip that passes and keeps the mode, then falls over next week, has
the old crash guard behind it: two bad boots in a row run on factory
defaults.

The self-test can't prove a chip sound. It catches one that is plainly
computing wrong; the watchdog catches the ones that go wild instead.

## Not checked

All of it, on hardware. In particular: whether any board here holds
432, 468 or 480 MHz; whether the 3 s watchdog is comfortable (the
self-test with PSRAM should be about 20 ms every half second, but that
is a sum, not a measurement); what the monitor makes of the modes.
