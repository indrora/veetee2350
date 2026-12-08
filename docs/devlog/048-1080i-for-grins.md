# 048: 1080i, for grins

No picture: the cable is on the real monitor, so the capture box sees
black. Flashed (`console-debug`, hw2); host tests (186), seven builds.
**It works on a real display**: that much is reported from the bench,
and no more detail than that yet.

Real 1080i is 1920 pixels of 2200 at 74.25 MHz, twice the pixel clock
this board has. But a sink finds "1080i" by its syncs, not its pixels:
33.75 kHz, 1125 lines, a vertical sync every 562.5 of them. So:
CEA-861's 1080i60 with every *horizontal* number halved and the
vertical ones left alone.

| | 1080i60 | ours |
| --- | --- | --- |
| pixel clock | 74.25 MHz | 37.2 MHz |
| line | 88 + 44 + 148 + 1920 = 2200 | 44 + 22 + 74 + 960 = 1100 |
| field blanking | 2 + 5 + 15 | 2 + 5 + 15 |
| frame | 1125 lines | 1125 lines |
| line rate | 33.75 kHz | 33.82 kHz |
| fields | 60.00 | 60.12 |

37.125 MHz would be exact; our clocks come in 1.2 MHz steps and 37.2
is 0.2 % off. `960x1080i @ 60 Hz (interlaced)`: 120 columns by 67 rows
of an 8x16 font, each pixel twice as wide as it is tall on a 16:9
panel, so it will look like a wide font. Interlaced modes' rules
apply: debug builds, HSTX only, always on trial (devlog 047).

It cost almost nothing. The driver already sent fields. The tallest
picture went from 1024 lines to 1080, which is 112 bytes in the
renderer's per-line tables, and SET-UP's "too big" now reads "over
1280x1080".

## Not known

What the monitor's own menu calls it, how its scaler treats 960 pixels
a line, how sharp small text is, and whether two grids of 120x67 cells
and the Sixel pool still fit the heap comfortably. One monitor.
