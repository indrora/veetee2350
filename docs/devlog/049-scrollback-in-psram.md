# 049: scrollback, in the PSRAM

![Scrollback: lines 14 to 37 of 400, 363 lines back](img/049-scrollback.jpg)

363 lines back in 400 numbered ones, sent down the UART (the capture
box crops the top row). Flashed (`console-debug`, hw2); host tests
(191), seven builds. It was first seen working on a real monitor, then
here.

hw2 has 8 MiB of PSRAM that until now held nothing but its own test
pattern (devlog 041). Three of them are now the terminal's history.

## Two memories

The rule for the cold store (`lib/hal/coldmem.h`) is that the renderer
never reads it: it is slow, and it disappears for 45 ms whenever the
flash is written. So scrollback is two things:

- **The history**, in PSRAM: a ring of lines (`lib/term/scrollback`),
  written one line at a time as lines leave the screen.
- **The view**, in SRAM: an ordinary grid the size of the screen,
  allocated when you first page back, filled from the history
  (`term_scrollback_view`) and shown the way the alternate screen is
  shown, by pointing the renderer at it (`render_set_grid`). Freed
  50 ms after you leave, so core 1 is never reading it when it goes.

The ring's slots are all one size, the widest the screen gets with the
font in use, so line N is arithmetic and nothing fragments: 1040 bytes
a slot at 128 columns, about 3000 lines in 3 MiB; 656 bytes and 4800
lines at 80. A line is stored trimmed: the run of identical cells at
its end is kept once. Not for the space, which a fixed slot spends
anyway, but because most lines are a third text and two thirds erased,
and the erased part is then never written to the slow memory.

## Where a line is caught

`cb_scrollrect` in `term.c`, the fast path every ordinary scroll takes,
just before `grid_scroll_up` reuses the departing rows' storage. A line
is history if it leaves by the top of the primary screen (xterm's
rule). A scroll region that starts lower down, or anything on the
alternate screen, is an application moving its own text and is not
kept.

## What a stored cell is worth

Cells are render-ready: a glyph index and two finished RGB565 colours.
That is what makes paging back a `memcpy`, and it is also the catch:

- History is only good for the font and colours it was written with.
  Any rebuild of the screens (new font, new scheme, new row limit)
  empties it. So does `CSI 3 J`.
- A Sixel cell is an index into a tile pool that recycles. Graphic
  cells go into history as blanks. Pictures in scrollback would need
  their tiles copied to the cold store too; not done.
- DECCOLM (80/132) keeps the history: the slots were sized for the
  wider one.

## Keys

xterm's: Shift+PageUp and Shift+PageDown a page less a line; in the
view, Shift+Home and Shift+End for the oldest and newest; any other
key returns to the live screen and then does what it always does. On
the alternate screen the keys go to the host instead.

The terminal carries on underneath. The view stays on the same text by
moving back as many lines as have arrived; only a view that still has
live rows in it is redrawn for that, four times a second.

## A wrong turn at the bench

The first 200 test lines went down the USB port and none arrived: the
board's line was the UART. `line:hold`, three lines into the serial
adapter, `line:go`, and the debug log said `63 waiting`, three times
21 bytes. A way to find which port a board is listening on without
being able to see its screen.

## Measured

From the debug build's `[scroll]` line, at 80x24 with short lines:

| | |
| --- | --- |
| a screenful out of the PSRAM into the view | 200 to 475 us |
| heap free with the view allocated | 32 664 bytes |

So paging is nothing: under half a millisecond, a thirtieth of a frame.
That is reads of trimmed lines, mostly from the XIP cache's good side;
full-width lines will cost more, in proportion.

The heap figure is not an accident. The Sixel pool takes what the heap
has left less a reserve of one screen of cells plus a margin
(`graphics_acquire`), and one screen of cells is exactly what the view
is. The reserve was put there for a DECCRA copy; the two would only
collide if a rectangle copy ran while someone was paging. If the heap
is in pieces the view fails with a status message, not a crash.

## Not known yet

- What the PSRAM *write* costs a fast scroll. At 115200 baud the line
  is the limit and it cannot show; over USB it might.
- The view at the big grids (160x45, 120x67), measured.
- The Waveshare board (no PSRAM: Shift+PageUp should say so).
