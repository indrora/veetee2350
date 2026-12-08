# 047: a spike: 1024x768, interlaced

![The trial screen at 1024x768i, as the capture box shows it](img/047-interlace-trial.jpg)

The clock is the wall (devlog 042): 37.2 MHz of pixels gets 1024x768
forty times a second, and most monitors want fifty or more. An
interlaced signal sends the frame as two fields, even lines then odd,
and the monitor counts *fields*: sixty of those fit in the same clock.
So, as an experiment, one mode: `1024x768i @ 60 Hz (interlaced)`.
HSTX driver only (hw2), debug builds only, always on trial.

## What it took

- `struct video_timing` gets `interlaced`. The vertical numbers are
  then the first field's blanking; the second field's is half a line
  later and a line longer, so a frame is 2 x 139 + 1 + 768 = 1047
  lines. `video_timing_frame_lines()` and `video_timing_millihertz()`
  know, and SET-UP's timing line uses them: 60.01 Hz, 31.4 kHz.
- The driver (`lib/hal/video_hstx.c`) needed two things. Two more
  blank lines whose vertical sync changes in mid-line, which is all a
  sink has to tell the fields apart. And a map from "the next picture
  line to send" to "which row of the screen that is": 0, 2, 4... then
  1, 3, 5... The ring between the cores, the resync and the renderer
  never learn that anything changed.
- The mode goes on trial even though the monitor lists 1024x768 @ 60:
  what it lists is the whole frame at once. The first flash got this
  wrong and SET-UP called the row "listed by the monitor"; caught on
  the screen before it was saved.

![Its row on the Resolution page](img/047-interlace-row.jpg)

## What the capture box made of it

It locked, first time, and showed a picture. Not a good one:

![Text, enlarged](img/047-interlace-text.jpg)

Double-height text reads; ordinary text has lost every other line.
The box is showing one field stretched to the full height, and the
same field in each frame grabbed. Whether it saw "interlaced" and
dropped a field, or saw 1024x384 at 60 Hz and never noticed the half
line, can't be told from here. The second would mean the half lines
are wrong.

## Which was it?

Asked properly, the next day's hour: a build that sends every odd row,
which is all of field 2, as black, and sixteen frames grabbed at 60 a
second while the trial screen was up.

![Field 2 sent black: the same picture](img/047-field2-black.jpg)

The same picture as before, full brightness, in all sixteen. A sink
that took this for 1024x384 at 60 Hz would show black every other
frame; one that wove the fields would show the text at half
brightness, striped. This one shows field 1, always field 1, and never
field 2. So it does tell the fields apart, which is what the half
lines are for, and then throws one away and doubles the other.

That is the capture box's deinterlacer, not our signal: the frame's
structure checks against CEA-861's 1080i line for line (sync at the
start of a line in field 1, in the middle of one in field 2, half a
line more back porch there, an odd total). There was nothing to fix
in the driver, and the experiment is not kept.

A capture is not proof either way (devlog 043). What a real monitor
does with it is the result that counts.

## On a real monitor

It looks fine. Accepted, both fields shown, text sharp. The one thing
to see is a very slight shimmer on the first scanline. That is most
likely interlace itself and neither the display nor us: row 0 is in
field 1 only, with nothing above it, so the top edge of the picture is
drawn thirty times a second and not sixty. Every interlaced picture
has it, at the top and at the bottom.

So the spike's answer is yes: 1024x768 at a rate monitors take, with
no overclock, from a sink that weaves. Still a debug build's mode
until more than one monitor has seen it.

## Not known

- Any monitor but that one. A sink that bobs or drops a field (the
  capture box) makes small text unreadable, and nothing tells us
  beforehand which kind a monitor is: the trial is the only test.
- The Waveshare board's PIO driver can't send fields and isn't
  offered the mode.

Host tests (186) and seven builds.
