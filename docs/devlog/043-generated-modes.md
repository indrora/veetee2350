# 043: Modes made for the monitor, and a capture box that says yes to everything

Devlog 042 ended on three more fixed modes and a promise: build the
list from the monitor's EDID. The answer from the bench was "a mixture
of fixed and EDID modes is good", so that is what there is now.

## How it works

The fixed table stays exactly as it was: timings somebody ran, ids that
settings have stored for a year. After it come six **monitor slots**
(`lib/videomode`, new, pure, host-tested). At boot, for every size the
EDID lists that no fixed mode already has, a generator makes a timing:

- CVT reduced blanking (160 pixels a line; 3 lines front porch, a
  vsync whose length encodes the aspect ratio, at least 460 us in all);
- on a bit clock that is a multiple of 12 MHz between 252 and 372 MHz;
- at 60 Hz if a clock reaches it, else at the fastest clock with the
  least blanking, which is the most frames a second there are.

Fed 800x600 it gives back, number for number, the timing typed in by
hand for devlog 042. That is a test.

![A monitor mode in SET-UP](img/043-setup-monitor-mode.jpg)

Three things made it more than a loop over a list:

**A slot number means nothing tomorrow.** What slot 2 holds depends on
the monitor. So settings (version 14) store the slot's width and height
beside it, and the boot defines that slot from them *before* reading
any EDID: the picture does not wait on DDC, and a monitor that won't
answer today still gets yesterday's mode. The EDID's sizes are then
fitted around that "pinned" slot.

**A trial crosses a restart as five bits.** Enough for a slot number,
not for a size. So a boot that is to try a monitor mode reads the EDID
first (25 ms, that boot only) and rebuilds the table; the same EDID
around the same pinned slot gives the same table, which a test holds
it to.

**Both drivers take a generated timing**, copied into their own shape
in RAM, with the core voltage picked from the clock by the same steps
as the fixed table. The renderer's tallest screen is now 1024 lines.

## The bench, and the plot twist

All four generated modes came up on the capture box, through the trial:

| Size | Generated | Capture box |
|---|---|---|
| 1024x640 | 48 Hz, 372 MHz | locks |
| 1152x864 | 32 Hz, 372 MHz | locks |
| 1280x1024 | 25 Hz, 372 MHz | locks |
| 1280x960 | 27 Hz, 372 MHz | locks |

![1280x1024 at 25 Hz on a microcontroller](img/043-1280x1024-trial.jpg)

Meanwhile, at the bench, the actual monitor behind the capture box was
saying **out of range** to them, and the trials were being killed by
hand. The box locks to anything and passes it on; "it locks on the
XR1" turns out to be worth very little.

The EDID had been saying so all along, in a descriptor we parsed and
never used: **56-61 Hz, 24-80 kHz**. So:

- A generated mode is now only offered if its frame rate and line rate
  are inside the monitor's range limits (50 Hz or more when it gives
  none). A size we can only show slower than the monitor takes is not
  one of the monitor's modes any more. On this monitor that removes
  all four: nothing it lists beyond the fixed modes fits both its
  range and our clock. The honest result of "use the EDID's modes"
  here is 800x600 @ 60, which devlog 042 already found.
- The fixed modes outside the range (640x480 @ 72, 1024x768 @ 40 and
  30, 1280x720 @ 30 and 24) stay, on trial as before, and SET-UP now
  says why:

![Out of its range](img/043-out-of-range.jpg)

- The Display page prints the range next to the list.

## Seen on hardware, and not

Seen on hw2 (HSTX): settings from version 13 upgrading in place; the
slots in SET-UP; all four generated modes through a trial; one kept by
Enter, saved with its size, and named as the mode to go back to on the
next trial; the range line; the "out of its range" wording; the range
filter emptying the list.

Not seen: a generated mode that *passes* the filter (this monitor has
none; host tests cover it with a made-up 848x480); a boot into a saved
monitor mode with no EDID answer; any of it on the Waveshare board,
which has no DDC and so never fills a slot. Which of the fixed
out-of-range modes the real monitor refuses is the user's to say; the
firmware only knows what the EDID claims.

One trap for whoever automates this next: sending Enter to open a
SET-UP page while a trial is still on screen *keeps the mode*. It did.
