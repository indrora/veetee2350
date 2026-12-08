# 046: a trial that fails says so, and the crash guard that never fired

![The boot after a 432 MHz trial](img/046-not-kept.jpg)

The bench result that started it is short:

> Nothing above 372 MHz holds.

432, 468 and 480 MHz all stop this chip. Devlog 045's overclocked modes
came back to the old mode by themselves, which is what the trial is
for, and said nothing at all about why, which isn't good enough.

## What a failed trial looked like

Black, then the splash, then the old mode. At most a red `Last boot
crashed` line in the banner, and (see below) not even that.

## What it looks like now

The boot after a trial that died takes the screen:

```
  Video Mode Not Kept

  1024x576 @ 60 Hz (overclock)
    The chip stopped at 432 MHz: it can't hold this clock.
  Nothing was saved
    Still in 800x600 @ 60 Hz, as before.

  Press any key to continue.
```

Three endings get their own words: the chip stopped (watchdog or
fault), the chip failed its self-test, and "the mode worked, but saving
it failed". The last one used to be a silent restart after the user had
pressed Enter. A mode that isn't overclocked and still stops gets the
crash line too, since then it is the only clue.

How it crosses the restart (`lib/hal/board.c`, the scratch map): the
boot that is handed a mode to try keeps it in the watchdog scratch
register with a `TRIAL_RUNNING` bit, and clears the bit when the mode
is kept. A boot that finds the bit still set, after a time-out, a fault
or a `board_trial_fail(why)`, has a failed trial to report. Declining
(any other key, or the countdown) is a plain restart and reports
nothing.

SET-UP's Resolution page marks the mode until the next restart: `432
MHz: this chip couldn't hold it`. It can still be chosen. Heat moves
the line.

## The crash guard that never fired

A failed trial must not count as a bad boot: two modes the chip can't
do, tried one after the other, would be two crashes in a row, and
`CRASHES_MAX` is 2. Going to fix that turned up why it had never
happened.

`board_boot_begin` asked the SDK whether the watchdog had timed out:
`watchdog_enable_caused_reboot()`. That compares scratch register 4
with a magic word, `0x6ab73121`, which `watchdog_enable` writes and any
deliberate restart overwrites. Devlog 033 put the breadcrumbs in
scratch 4: the loop stage in the low byte, an interrupt bit or two
above it. From that day the word was never whole again, so no time-out
was ever seen as one. The disassembly agrees with the source. The
count of bad boots has sat at zero for thirteen devlogs; the fall back
to factory defaults could not have happened; a hang left no "Last boot
crashed" line (a HardFault's record doesn't go through that test for
its PC, but wasn't counted either).

The fix keeps the SDK's idea and half its word: scratch 4 is
`0x6ab7` in the top sixteen bits and crumbs in the bottom. A deliberate
restart still wipes it, the SDK's own `watchdog_enable` still writes a
word with the right top half, and `board_watchdog_alert` (045), which
calls it again and was quietly wiping the crumbs, now puts them back.

This matters more than the message does. An overclocked mode that was
*kept* and later stopped at boot would have looped until somebody held
BOOTSEL.

## On the board

Flashed (`console-debug`, hw2) and driven through the automation HID,
1024x576 @ 60 at 432 MHz, three times. Each time: a picture comes up
at the new clock and sticks on one line repeated down the screen
(`img/046-432-stuck.jpg`: DMA still sending, nobody rendering), goes
black, and the next boot is the screen at the top of this page. The
Resolution page then carries the mark:

![The mode's row after it failed](img/046-resolution-mark.jpg)

So a time-out or fault during a trial is seen, reported and not
counted. What has *not* been seen: the count itself reaching 2 outside
a trial (nothing here hangs on demand), the self-test and failed-save
wordings, and the Waveshare board.

## Chip, or us?

Debug builds put the crash record on the notice. Two runs:

| run | PC | which is | LR in |
| --- | --- | --- | --- |
| 1 | `0x20018170` | the address of `running_resolution` | `tuh_rhport_init` |
| 2 | `0x20025884` | the address of `in_trial` | `edid_parse_base` |

![Run 1](img/046-fault-1.jpg)

A HardFault both times, in start-up, a second or so after the clock
change. Not the same place twice, so not one bad line of ours. But
both PCs are the address of a *variable*: the chip tried to execute
data, and data that code in flash had just loaded as a literal. That
is what a misread instruction looks like, and the instructions come
over QSPI, whose timing we set ourselves from the clock
(`board_flash_timing`: divider 4 and 108 MHz on the wire at 432, a
tighter RX delay than the 124 MHz that works at 372). It is also what
a core past its limit at 1.30 V looks like. Two samples don't tell
those apart.

The experiment that would: the same trial with the flash divider one
step slower above 372 MHz (86 MHz on the wire).

It didn't. Run 3, flash at 86 MHz: HardFault, PC `0x00000014`, LR in
`tuh_rhport_init` again, at the very same address as run 1. So not the
flash clock (the change is not kept), and now a pattern:

- LR is the return address of `hcd_int_enable`, which in this build is
  one instruction, `bx lr`. Nothing faulted *in* it. LR is just the
  last call made before things went wrong, twice the same one.
- None of the three PCs is code. Two are addresses the function had
  in registers, one is 0x14. That is what a return looks like when it
  pops its PC from the wrong slot of the stack, or from a stack
  something wrote over.

A core that can't do 432 MHz gets its sums wrong anywhere. This goes
wrong in the same few instructions after the picture starts, which is
more like a stack being damaged by something of ours that behaves
differently in this mode: an interrupt handler, most likely, since
start-up code itself is the same at every clock. Not proven.

Run 4, with the USB host not started on an overclock trial (also not
kept): start-up got further, as far as mounting the SD card, and
faulted in SdFat's `FsCache::prepare` at `ldr r3, [r3, #16]`, reading
a vtable through a pointer that was no longer one. So not the USB
host either. Four runs, four places, and every time it is a pointer or
a return address that has gone bad.

The thing all four have in common is on the screen, not in the crash
record. In every run the picture is `img/046-432-stuck.jpg` from the
first capture on: one line of the splash, repeated all the way down,
while core 0 carries on through seconds of start-up before it trips.
The renderer stops after its first line at 432 MHz, and whatever
stops it is the likeliest thing to be eating memory. That is where to
look next: what the HSTX driver's line interrupt and core 1 do at
this clock that they don't at 372.

Until then the overclocked modes stay offered: the trial is doing its
job, and now says so.

## Parked, and put away

The hunt stops here for now. What changes is who gets to see these
modes: **debug builds only.** A release build has no overclocked rows
on the Resolution page, makes no overclocked slot for a monitor, and
says "too slow: 52 Hz at most" without the "overclocked". Settings
saved by a debug build that name such a mode boot a release build in
640x480 @ 60, and what is saved is left alone.

One switch does it, `videomode_offer_overclock()`, off unless `app.c`
turns it on from `VEETEE_DEBUG_BUILD` (which the stats and profile
builds also are). Release builds can be safe; debug builds get to be
silly, as a treat.

Host tests (185) and seven builds; this last part is not flashed.
