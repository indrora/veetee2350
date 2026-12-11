# 053: an About screen, and somewhere to put the terminal meanwhile

![About on hw2: the logo over a plasma, four facts, the credits going by](img/053-about.jpg)

Tools > About. The splash's logo rocks and breathes over a quiet
plasma, four lines say what this is (name, build and commit, board,
where the source lives) and the credits scroll along the bottom. Any
key puts the terminal back exactly as it was. Flashed (`console-debug`,
hw2, 960x540): 59.9 pictures a second, none lapped by the beam, the
heap back to the byte. Host tests (224, 10 of them new); `pizero` and `console` build;
the core 1 audit passes.

## A framebuffer, on this chip

The terminal has never had a framebuffer and never could: 640x480 at
16 bits is 600 KB and the RP2350 has 520. Everything on screen is
cells, drawn a scanline at a time.

But 320x240 is 150 KB, and every mode shows it doubled or tripled. The
only question is where 150 KB comes from, and the answer is the thing
PSRAM was fitted for (devlog 041): while About is up nobody is looking
at the terminal, so the terminal's big memory can go and sit in the
cold store.

`term_park` (new, `lib/term/park.c`) copies three blocks to PSRAM and
frees them from the heap; `term_unpark` brings them back:

| what | bytes, hw2 at 960x540 |
|---|---|
| primary screen's cells | 20 880 |
| alternate screen's cells | 20 880 |
| Sixel tile pool | 118 426 |

libvterm's own state stays (small, and all pointers into itself), the
font stays, and the scrollback was in PSRAM already. Nothing the
scanline reads is ever in PSRAM: what is parked is precisely what is
not being drawn, which keeps the rule in STYLE.md section 6 rather
than bending it. The picture works from SRAM alone: the framebuffer, a
copy of the logo out of flash, a small font.

## Three things the heap had to teach

**The room is in pieces.** The first build asked for the framebuffer
as one 150 KB block and the logo as another of 128 KB. The heap had
318 KB free after parking and refused. The framebuffer is now fifteen
strips of sixteen rows (10 KB each), reached through a table of row
pointers; the scanline does one load where it had a multiply.

**The whole logo was the wrong logo anyway.** It is drawn 116 to 160
rows tall, so a 256-pixel image was being sampled every other pixel
and its thin diagonals shimmered as it turned. The copy is now half
size each way, each texel the mean of four pixels: 32 KB, and a texel
is about a pixel. A block that is all background averages to exactly
the background colour, so the plasma still shows through.

**Give back the biggest first.** The first build that ran closed with
285 KB free where it had opened with 166: the tile pool had not come
back. `term_unpark` restored the grids first, malloc put one of them
in the pool's hole, and the pool no longer fitted. It now takes the
pool first; and if the grids then can't be had it gives the pool up
and tries again, because the grids are the terminal and the pool only
its pictures. The heap has opened and closed at 166 368 bytes free
every time since.

## One buffer, no tearing

Two framebuffers won't fit, so there is one, and the main loop draws
into it *behind the beam*: the scanline callback says how many rows of
this frame it has read, and `about_draw` redraws only those. A row
redrawn behind the beam is first seen a frame later, with all the
others. If the main loop ever falls a whole frame behind, the picture
is finished anyway and counted as "lapped".

Measured over 20 s on hw2 (the debug build's `[about]` lines):

| | |
|---|---|
| open (pause, park, draw the first picture) | 46 ms |
| close (free, unpark, resume) | 6.5 ms |
| pictures | 1199 in 20 008 ms: 59.9 a second |
| lapped | 0 |
| About's scanline | 2599 cycles average, 6682 worst |
| the text renderer on the screen it replaced | 2842 average, 7534 worst |
| line budget | 8580 |
| lines the video ring ran dry | 0 |

So the framebuffer costs the scanline less than text does.

## The line while it is up

A parked terminal has no screens to write on, so it is not fed.
Nothing is lost: over USB the host waits, and with RTS/CTS the receive
ring fills and RTS stops the sender. With no flow control nothing can
stop the sender, so About gives way: at 2 KiB waiting (a quarter of
the ring) it closes itself and the terminal takes the backlog.

## Without PSRAM

On the Waveshare board, or if any of the memory can't be had, About is
a box over the screen with the same four facts, like the Tools menu's.
The terminal carries on underneath and nothing is parked. (hw2 showed
exactly this for the two builds the heap refused, which is how it got
tested.)

## Small print

- About is in the Tools menu but has no hotkey. `hotkeys[]` sits in the
  middle of the settings record and records upgrade by being a prefix
  of today's; growing it would move every field after it. So the tools
  a hotkey can run are the first `TOOL_HOTKEY_COUNT`, and About is past
  that. No settings version bump.
- The commit comes from `tools/pio_build_id.py`, which writes
  `src/build_id.c` before each build (not checked in). A generated file
  and not a `-D`, so a new commit doesn't recompile the world.
- `usbio_printf` cuts a line at 160 characters and the newline goes
  with the cut; a too-long `[about]` line looked like a hang on close
  for a while.

## Not verified on hardware

- That a screen with real content survives: the bench line is on a
  UART with nothing plugged into it, so the only screen there was to
  park was the boot banner (it came back, cursor and all). Alternate
  screen contents, scrollback and a Sixel picture surviving are
  covered by the host tests (`test_park_*`), not by a capture.
- The no-flow-control UART closing About by itself.
- Any mode but 960x540. The layout for 640x480, 800x600 and 1024x768
  (3x) is host-tested.
- The Waveshare board (not on the bench): it builds, and takes the
  plain box by the same path hw2 did.
