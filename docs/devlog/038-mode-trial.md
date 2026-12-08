# 038 — Try a mode, keep it or get the old one back

*2026-12-07*

![The trial screen: "New video mode, 640x480 @ 72 Hz ... Press Enter to keep it", counting down](img/038-mode-trial.jpg)

Devlog 037 ended on a question: the monitor's EDID lists three of our
seven modes, and yet 800x480, which it doesn't list, works. What do we
do with a mode nobody promised? The decision: offer all of them, and
take an unlisted one **on trial**, the way a PC changes resolution.
Press Enter and it is kept. Do nothing for 15 seconds, or press anything
else, and the old mode comes back.

## Nothing is written until Enter

A video mode here needs a restart (new sysclk, new regulator voltage),
so "trial" has to survive one. The obvious way is to save the new mode
with a "not confirmed yet" flag beside it. Then a mode that shows
nothing leaves a board whose flash says "boot into the mode that shows
nothing", and correct recovery code is all that stands between the user
and a factory reset done blind.

So the other way round:

1. Saving in SET-UP writes every setting **except** the new mode, and
   restarts with the mode's number in five spare bits of a watchdog
   scratch register (`board_reboot_trying`). Those survive a restart
   and nothing else.
2. That boot runs in the new mode and asks. Enter writes it to flash;
   anything else just restarts.

Every way it can go wrong ends in the old mode with no code running to
get there: no picture and so no keypress, a picture of garbage, the plug
pulled, a crash in the new mode (the register is refused after a
watchdog time-out, and is forgotten after one boot anyway). The cost is
that an unconfirmed mode lasts exactly one boot, which is the point.

640x480 @ 60 is never on trial: every DVI sink must take it. With no
EDID at all, everything else is. SET-UP says which it will be: "(restarts
when saved)" or "(restarts, then asks to keep)".

## It didn't work, and it wasn't this code

First try: pick 960x540, F4, and eight seconds later the board is back
in the old mode with no question asked. A debug line of the boot
registers in the banner said the previous boot had *hung*. The natural
suspect was 960x540 itself, never run on HSTX.

It was the user's screen recording that settled it. Stepped at ten
frames a second, SET-UP's text vanishes and the screen stays blank blue
with no glitch at all for eight seconds: no mode change, so it is the
**old** boot hanging on its way out, before it ever restarts. The hang
catcher's PC said where: `render_pause`, called from `leave_setup`,
spinning on a frame counter that had stopped.

The chain, all of it in devlog 035's new HSTX driver:

- Saving to flash masks interrupts for a sector erase, about 45 ms,
  three frames. Core 1 keeps scanning out; core 0 renders nothing.
- The HSTX ring carries line numbers and scanout drops any line that
  isn't the one it is on. So when core 0 comes back it renders every
  line it missed, in order, for core 1 to throw each one away.
- That burst overruns the render interrupt's time slice. The safety
  valve masks the interrupt until the main loop calls `video_poll()`.
- The main loop is in `render_pause`, waiting for the renderer.

So every save-and-restart on this board has ended in the watchdog since
the driver was written; it looked like a slow restart. With a plain mode
change the mode was already in flash, so it "worked". With a trial the
hang came before the scratch register was written, so nothing happened
at all, which is how it got noticed.

The fix is in the driver: when scanout finds no line for its row it
says which row it is on, and the renderer jumps there instead of
catching up line by line. One or two starved lines, no burst, no yield.
(`render_pause` can still deadlock against a renderer that yielded for
some other reason, on either driver. Nothing has made it yet; it is
written down.)

## On the board

Recorded off HDMI, one frame a second: 640x480 @ 72 on trial, the
question with its countdown, Enter at 7 s, kept. Then 720x480 on trial,
left alone: 15 down to 1, restart, back in 640x480 @ 72. Restarts are
immediate now.

That makes five of the seven modes seen on HSTX: 640x480 at 60 and 72,
720x480, 800x480 and 1280x720 @ 24. Not yet: 960x540 and 1280x720 @ 30.

## Sequel, an hour later: the fix had its own bug

Changing the font and saving, with no restart to hide anything, left a
rolling picture of vertical stripes. The user recorded that too.

The resync above made the renderer jump two rows ahead of scanout. But
scanout's rule, from the first version of the driver, was "drop every
line in the ring that isn't the row I am on", future lines included.
That was harmless while the renderer only counted up. Now: starve at
row R, renderer jumps to R+2; row R+1 arrives, throws R+2 and its
neighbours away, starves, asks for R+3; and so on for ever, every row
showing whatever was last in its buffer. The trial tests passed only
because each ended in a restart.

Scanout now drops lines it has passed and keeps lines still to come (a
short way ahead, counted round the end of the frame), and asks for a
resync only when the ring holds nothing it can use. Measured with a
stats build, saving in SET-UP and staying up: 1616 starved lines in one
burst, which is the 45 ms flash erase itself and about 3.4 frames, then
none, 60 frames a second.

Two bugs in a row from the same sentence in a comment, "older lines are
dropped", which the code never quite did.

## Second sequel: the deadlock the first fix only made rarer

"Still breaks", said the user, and for an evening it would not break
for me. It was the same hang as the first one, by a different door.

`render_pause` spins until the renderer's frame counter moves. The
renderer runs in an interrupt that masks itself when one entry has
rendered for more than four line-times (the slice valve), and stays
masked until the main loop calls `video_poll()`. `render_pause` is
called from the main loop. If the valve has tripped when it is called,
each waits for the other: scanout shows its three line buffers over and
over (the vertical stripes), and eight seconds later the watchdog bites.

The resync of the first fix stopped the long catch-up burst after a
flash erase, so the valve trips far less often. But after a resync the
producer still fills the whole ring in one entry, eight lines, and if
those are expensive lines that is more than four line-times. Sometimes.
On the old firmware, font change then F4, eight times by automation:
one hang, seven clean. The plan had this down as "latent, both
drivers". It wasn't latent.

The fix: `render_pause` polls while it waits (`render.while_paused`,
which the app points at `video_poll`; lib/render stays ignorant of the
hal). Now nothing the main loop does can wait on a masked renderer.

## Third sequel: S on a real keyboard

"Press S at any time in SET-UP and it flickers for ever." Every test
of mine pressed S through the automation HID, which presses and lets
go. The user's S came from a USB keyboard, and those auto-repeat in
our own code (hidkbd). A save masks interrupts for ~45 ms; with S
still down the repeat fires, and that is another save, and another.
Through back-to-back stalls PIO-USB's host stops hearing the keyboard
at all (the log: "no answer for 1500 ms: dropped", over and over), so
the release never arrives, and nothing told hidkbd the keyboard had
gone. The board erased its settings sector about twenty times a
second until reset.

Two fixes, either enough alone:

- `flashcfg_write` does nothing when flash already holds those bytes.
  A repeated save is free, and the sector is spared.
- A keyboard that attaches or goes away means "all keys up" to hidkbd,
  so a key held at that moment can't repeat for ever.

Not explained: whether one stall alone upsets the USB host. F4 (one
save, then out) has always worked from the same keyboard.

## Not done

- The Waveshare board. No EDID read has been tried there, so every mode
  but 640x480 @ 60 will ask to be kept; fine, but unseen.
- Modes above the monitor's stated clock limits are offered like any
  other unlisted mode.
- `[trial] kept` never showed in the debug log, though the mode was
  kept. Probably the lossy log again.
