# VeeTee 2350 — notes for coding assistants

- Read `STYLE.md` before writing code. It is the authority on style,
  layering, and embedded rules.
- Project goals: `GOAL.md`. Design notes and spike reports: `docs/`.
- Build firmware: `pio run -e pizero` (Waveshare board) or `pio run -e
  console` (the RP2350 Pi Console, "hw2"). Host tests: `pio test -e
  native`. Two boards, one tree: `docs/plan-board-split.md`. Pins and
  PIO blocks live in `lib/hal/machine_<board>.c`, never in a driver.
- "NDB" builds (`pizero-ndb`, `console-ndb`, `-DVEETEE_NO_STORAGE`):
  no SD driver, built-in fonts and schemes only. `src/storage_none.c`
  stands in for `storage_sd.cpp`; ask `storage_present()`, don't
  `#ifdef` the card's users.
- Hardware, hw2: DVI on HSTX, GPIO 12-19 (`lib/hal/video_hstx.c`;
  640x480, 800x600, 960x540 @ 60 and 1024x768 @ 40/30 seen locking, devlog 042); USB host on GPIO 32/33 (PIO-USB patch 7). Two UARTs: SET-UP's Port "TTL" is UART1 on the 3-pin header (GPIO 20/21), "RS-232" is UART0 on the RJ45 (GPIO 28-31, RTS/CTS proven). The monitor's EDID is read at boot (`lib/hal/ddc.c`, parsed by `lib/edid`) and decides which video modes SET-UP takes on trial (devlog 038: one boot, Enter keeps, else the old mode). If `pio run -t upload` can't find the board, do the 1200-baud touch and `picotool load -x` by hand. `console-debug`
  for the automation HID, `console-stats` for numbers,
  `console-headless` for no video at all, `console-bringup` for one
  line on UART1 (GPIO 20, 115200) at boot. **Never configure GPIO
  44 there: low switches the board off.**
- Video modes: the fixed table (`include/video_modes.h`, timings in
  `lib/videomode/videomode.c`, one copy for both drivers) plus "monitor slots" generated from the EDID at boot
  (`lib/videomode`, held to the monitor's range limits). Look a mode up
  with `video_mode(id)`, never the table; set one in settings with
  `settings_set_mode()`. The capture box locks to modes the monitor
  behind it calls out of range: a capture is not proof (devlog 043).
  Overclocked modes exist only in debug builds (`videomode_offer_overclock`,
  `VEETEE_DEBUG_BUILD`): none held on hw2 (devlog 046, parked). Check a
  mode from settings or a trial with `video_mode_offered(id)`.
  Modes above 372 MHz sysclk are "overclocked" (`video_mode_overclocked`):
  always taken on trial, with a 3 s watchdog and `board_selftest()`
  running while the question is up (devlog 045). SET-UP's Resolution
  page (Enter on Display > Resolution) lists fixed and EDID modes.
- hw2's PSRAM (8 MiB, CS on GPIO 0) is `lib/hal/coldmem.h`: cold data
  only, never anything the scanline path or an interrupt reads; retime
  it after any sysclk change (devlog 041). The Waveshare board has none.
- Scrollback (devlog 049): history is a ring in 3 MiB of that PSRAM
  (`lib/term/scrollback`, filled in `cb_scrollrect`); the view is an SRAM
  grid the app swaps in (`scroll_*` in `src/app.c`, Shift+PageUp/Down).
  Stored cells are glyph indices and finished colours: anything that
  rebuilds the screens must empty it (`scrollback_resize`).
- Hardware: Waveshare RP2350-PiZero (RP2350B). DVI TMDS on GPIO 32–39
  (PIO GPIO base must be 16), see `lib/hal/video.c`. HAT pinout (UART,
  PS/2) and the header map: `docs/hat.md` -- firmware for those follows
  it. The header is NOT BCM-numbered everywhere; use that map.
- Run a real terminal session through the board: `cd tools && python3
  hostshell.py /dev/cu.usbmodem*` (see docs/terminal.md). Over the
  header's UART (SET-UP > Communications > Port: UART), `cd tools && uv
  run getty.py /dev/cu.usbserial-* --baud 115200`. Always the `/dev/cu.*`
  node: opening `/dev/tty.*` waits for carrier detect and can hang
  unkillably until the adapter is unplugged (devlog 030).
- Drive the board yourself (keys, BOOTSEL, debug text): flash a debug
  build (`pio run -e pizero-debug -t upload`), then `cd tools && uv run
  sendkeys.py 'key:ctrl+F3' 'wait:-> hotkey' ...` through its automation
  HID (devlog 029). Debug text comes back over the HID (`--log`), never
  down the line. `'line:hold'` / `'line:go'` stop and restart the board reading its line (flow-control tests). Never leave the virtual BOOTSEL down: 5 s is a factory
  reset of the user's settings.
- About (Tools > About, devlog 053): a 320x240 framebuffer effect
  (`lib/render/about`) that runs while the terminal's screens and Sixel
  pool are parked in PSRAM (`term_park` / `term_unpark`,
  `lib/term/park.c`). While `about_parked` (`src/app.c`) nothing may
  feed, reset or read the terminal. No PSRAM: a plain box. A new tool
  that needs no hotkey goes anywhere in `enum tool` (menu order) with
  `TOOL_NO_HOTKEY` in `hotkey_slots` (`lib/setup/settings.c`), which leaves the
  settings record alone.
- File transfer is the file manager's (Tools > Files; there is no
  separate Send or Receive tool): ZMODEM and YMODEM, no bare XMODEM (the
  user's call), plus a straight send. Protocols in `lib/zmodem` and
  `lib/ymodem` (pure, poll-driven: nothing may block the main loop),
  card and line glue in `src/xfer_sd.c`, which starts both and keeps
  whichever the host answers: no setting. While `xfer_sd_active()` the
  line is the transfer's: don't feed the terminal from it or write to
  it. Host side is lrzsz (`sz`/`sb file` into the folder shown,
  `rz`/`rb` for the file under the cursor). No ZMODEM auto-start yet.
- One file picker (`lib/setup/picker`), told what a caller wants by a
  `struct picker_wants` (folder row, new-folder row, files or not,
  rename, a second hint line, one extra key). It never touches the
  card: it returns `PICKER_CREATE` / `_DELETE` / `_RENAME` / `_OTHER`
  and `src/app.c` calls `storage_mkdir` / `_remove` / `_rename`.
  Anything that asks the user for a place on the card is a row of
  `picker_uses` in `src/app.c` (Replay and the file manager): add a row, never a second picker or a
  copy of `open_picker` / `picker_key_pressed`.
- File manager (Tools > Files, devlog 055) is that picker's `PICK_FILES`
  row: Enter sends (Z/YMODEM), S sends straight (`xfer_sd_send_raw`, no
  protocol), R renames by whole path (so it moves too), Del deletes,
  first row receives into the folder shown. Its hotkey slot is 7, which
  was Send file's; slot 8 (Receive file's) is free.
  Delete and rename are refused while any file is open (capture on).
- Fonts: edit `tools/fonts.toml`, then `cd tools && uv run ttf2psf.py`
  regenerates `fonts/psf/` and `lib/font/fonts_builtin.c`.
- Boot splash: replace `assets/splash.png` (256x256, RGB565; its top-right pixel fills the screen), then
  build: a pre-build step (tools/pio_splash.py) regenerates
  `lib/render/splash_image.c` whenever the PNG changed.
- Check the screen: `ffmpeg -f avfoundation -framerate 30 -pixel_format uyvy422
  -i "EVGA XR1 Lite Capture Box Video" -frames:v 1 capture.jpg` from the user's Terminal panel (needs camera
  permission the agent sandbox lacks). The Genki card is `-i "ShadowCast 2"` with no `-pixel_format`;
  whichever is on the bench.
- Keep the devlog: every micro-milestone gets `docs/devlog/NNN-slug.md`
  with a capture in `docs/devlog/img/` and a short blog-style write-up,
  linked from `docs/devlog/README.md`.
