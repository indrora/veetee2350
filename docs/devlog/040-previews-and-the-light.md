# 040: previews in SET-UP, and a light that means something

![SET-UP drawn in the font being chosen](img/040-font-preview.jpg)

## Font preview: SET-UP in the font

Choosing a font used to mean reading a name ("sd:Tandy2K, 8x16 cell"),
leaving SET-UP, and looking. Now SET-UP itself is redrawn in the font
under the cursor, each time Left or Right changes it.

Not a sample box in a corner, because the renderer draws one grid in
one font and has nowhere to put a second. And the whole menu, with its
digits, punctuation and both cases, is a better sample than a box
would hold.

The app loads the candidate beside the terminal's own font
(`preview_font`), sizes SET-UP's grid for its cells, and re-homes
SET-UP on it (`setup_rehome`). Nothing is applied: the terminal keeps
its font until SET-UP is left, and a discard leaves no trace. A font
whose cells are too big to fit SET-UP's 64x22 isn't previewed, and
SET-UP says so. Nor is one there is no memory for: the preview costs
the font's size in heap a second time, and a card font its 64 KiB
file slot. That is where PSRAM starts to matter; today it fits.

## Colour scheme preview: a sample under the settings

![The scheme's sample: a prompt, a compiler, a listing, sixteen swatches](img/040-scheme-preview.jpg)

Under the Display page's settings there is now a block in the scheme
being chosen: a shell prompt, a compiler's error and warning, a
directory listing, in the ANSI colours a terminal gives those, and the
sixteen colours as numbered swatches. The app resolves the scheme
(a card scheme is a YAML file to read) and hands SET-UP 18 colours
(`setup_set_preview`); SET-UP only draws.

Both previews follow `setup.work` after every key, so Recall and
Defaults move them too, and each remembers what it last showed, so a
key that changed neither reads nothing from the card.

## The light

The ACT light blinked at 1 Hz: a heartbeat, to see the main loop going
round while the boards were being brought up. It is an activity light
now. On through boot, until the splash comes down; after that, on
while the card is being read or written (every call in
`storage_sd.cpp` says so), lingering 60 ms so one short read can be
seen. Stepping through fonts and schemes in SET-UP is the easy way to
watch it.

## Not done

- The light was not watched by anyone but the user: no camera on it.
- The previews on the Waveshare board, and at 640x480 with a big font
  (the "too big" path) on real hardware; the host tests cover SET-UP's
  side of it only.
