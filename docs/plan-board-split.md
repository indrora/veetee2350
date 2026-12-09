# Plan: two boards, one firmware (the board split)

Goal (from the user, 2026-12-03): build the firmware for the Waveshare
RP2350-PiZero **or** for the user's own board, the RP2350 Pi Console
rev A ("hw2", KiCad project in `../vt2350-hw2`), from one tree. New
drivers are expected. The user's direction: abstract the machine with
structs and function pointers, "just enough".

Nothing here has run on hw2: the board has not been built. Everything
about hw2 below is from its schematic and from reading the toolchain.

## What differs

Pin map of hw2: `lib/hal/boards/rp2350_pi_console.h`, written by the session that
designed the board. Checked on 2026-12-03 against a netlist exported
from the hw2 schematic (`kicad-cli sch export netlist`): all 48 GPIOs
agree, the unconnected ones included.

| | Waveshare RP2350-PiZero | hw2 |
|---|---|---|
| DVI | PIO (libdvi), GPIO 32-39, even pin is + | HSTX, GPIO 12-19, even pin is - |
| USB host (PIO-USB) | D+/D- GPIO 28/29, VBUS always on | D+/D- GPIO 32/33 (needs PIO GPIO base 16), VBUS switched by GPIO 27 |
| Hardware UARTs | UART1 on GPIO 4-7, on the HAT header | UART0 on GPIO 28-31 as RS-232 (RJ45), UART1 on GPIO 20/21 at 3V3 |
| PS/2 port | on the HAT, GPIO 16/17; **no firmware drives it yet** (`machine.ps2` is `-1`) | on the board, GPIO 34/35; works; sends Echo to notice unplug and replug, and the lock lights (devlog 050-052) |
| SD (SPI1) | SCK 30, MOSI 31, MISO 40, CS 43 | SCK 46, MOSI 47, MISO 40, CS 43; card detect GPIO 1 |
| PSRAM | none fitted | 8 MB APS6404L, CS on GPIO 0 |
| Power | always on | push-button controller: GPIO 44 hold, GPIO 45 button |
| Other | | ACT LED GPIO 25, HDMI hot-plug GPIO 10, DDC on GPIO 8/9 |

**The landmine.** On hw2, driving GPIO 44 low switches the board off.
On the Waveshare, GPIO 44 is DDC SDA. A stale pin constant is not a
wrong picture, it is a dead board. This is the reason pins stop living
in drivers.

## Decisions

| | Choice | Why |
|---|---|---|
| When the board is chosen | Compile time: `-DVEETEE_BOARD_PIZERO` or `-DVEETEE_BOARD_CONSOLE`, one PlatformIO env family each | One binary probing which board it is on would have to wiggle pins blind, GPIO 44 among them. |
| Where board facts live | `struct machine` (`lib/hal/machine.h`), one `machine_<board>.c` each, `extern const` | No pin constant in any driver. Readable from the C++ shims too, which a header `constexpr` might not be. |
| Where behaviour differs | Driver structs with function pointers, pointed at by the machine | The user's direction. Used where there are several implementations or several instances: line ports, video. |
| Where only numbers differ | Plain data in the machine: USB host, SD, PS/2 | One driver each; a vtable would have one entry. |
| A board that lacks something | The field is `-1` (pins) or `nullptr` (drivers, PSRAM) | Drivers test a field, never an `#ifdef`. |
| Hot-path code | Not moved in phase 1 | `render.c` and the video driver are alignment-sensitive (devlog 025). They are cut when a second user shows what is shared, with profile numbers on both sides. |
| Render planner | `struct render_planner`, chosen by `app.c` from the video driver's traits | `lib/render` is pure and sits above `hal`, so the driver cannot point at a planner. |
| PIO-USB above GPIO 31 | A local patch 7 to our 0.5.2 copy | Upstream main sets the GPIO base itself, but went "single PIO" in 0.6.0; our patch 3 exists because TX and RX in one block failed here. |
| PSRAM | arduino-pico's own support (`RP2350_PSRAM_CS` in the variant) | It detects, sizes, heap-manages, and has `psram_reinit_timing()` for sysclk changes. |
| Name of the line-port struct | `struct line_driver` | `settings.h` already has `enum line_port`; C tags share one namespace. |

## The shape

Three kinds of "board-specific", each with one home:

| Kind | Example | Home |
|---|---|---|
| A number that differs | which GPIO is TX | a field in `struct machine` |
| A thing one board lacks | VBUS switch, power button, PSRAM | a field that is `-1` / `nullptr` there |
| A different implementation | PIO DVI or HSTX; USB CDC or a UART | a driver struct of function pointers |

`lib/hal/board.[ch]` is none of these: watchdog, crash records, flash
timing and reset reason are RP2350 chip services and both boards share
them unchanged.

```c
/* lib/hal/machine.h */
struct machine {
	const char			*name;		/* boot banner */
	const struct line_driver *const	*ports;		/* [0] is always USB */
	uint8_t				 port_count;
	const struct video_driver	*video;
	struct machine_memory		 memory;
	struct {
		uint8_t	 dp;			/* D- is always dp + 1 */
		uint8_t	 pio_tx, pio_rx;	/* PIO block numbers */
		uint8_t	 gpio_base;		/* 0 or 16, for those blocks */
		int8_t	 vbus_en;		/* -1: VBUS not switched */
	} usbh;
	struct { int8_t clk, data; uint8_t pio; } ps2;	/* own port; -1: none */
	struct { uint8_t sck, mosi, miso, cs; int8_t detect; } sd;
};
extern const struct machine machine;
```

Integers, not `uart_inst_t *` or `PIO`: the header then needs no
pico-sdk include. Drivers turn numbers into instances with the SDK's
`UART_INSTANCE()` and `pio_get_instance()`. Fields are added in the step
that adds their first reader, not before.

### Line ports

`app.c` today picks between `serial_*` and `usbio_*` with a ternary in
four places. The native USB's CDC port and a hardware UART are two kinds
of the same thing, and hw2 has two UARTs.

```c
struct line_driver {
	const char	*name;		/* SET-UP shows it: "USB", "RS-232", "TTL" */
	enum line_kind	 kind;		/* LINE_KIND_USB, LINE_KIND_UART */
	bool		 flow_control;	/* RTS/CTS wired */
	void		*state;
	void	(*begin)(void *state, const struct serial_format *format);
	void	(*end)(void *state);
	size_t	(*available)(void *state);
	size_t	(*read)(void *state, uint8_t *buf, size_t cap);
	size_t	(*write)(void *state, const uint8_t *buf, size_t len);
};
```

- `serial.c` becomes instance-based: its file-scope state (rings,
  `running`, `rts_cts`) moves into a `struct serial_uart`.
- The CDC line is wrapped as a port whose `begin` ignores the format.
  The keyboard CDC port and the automation HID stay in `usbio`.
- Waveshare: `{USB, UART1 on the header}`. hw2: `{USB, RS-232, TTL}`.
- SET-UP's "Port" list is built from the names, handed in by `app.c` so
  `lib/setup` stays pure. The stored byte becomes an index into
  `machine.ports`; on the Waveshare 0 and 1 keep their meaning, so no
  settings version bump there.

### Video drivers

```c
struct video_traits {
	uint8_t	 render_cores;	/* cores free to draw: 1 on PIO, 2 on HSTX */
	bool	 hardware_fill;	/* scanout can repeat one pixel N times */
};

struct video_driver {
	const char	*name;			/* "PIO", "HSTX", "none" */
	struct video_traits traits;
	const struct video_mode_hw *modes;	/* this driver's modes */
	uint8_t		 mode_count, default_mode;
	void	(*init)(unsigned mode, video_scanline_fn scanline, void *ctx);
	void	(*poll)(void);
	bool	(*in_gap)(void);
	bool	(*flash_safe)(void);
	/* set_scanline, width, height, line_budget, get_stats, set_priority */
};
```

- `video.c` becomes `video_pio.c` and exports `video_pio`.
  `video_hstx.c` and `video_none.c` come later.
- `include/video_modes.h` keeps a mode's identity (id, name, size,
  refresh). Each driver owns which ids it supports and their clocks,
  voltage and line budget. The budget table in that header today is PIO
  arithmetic (sysclk is the bit clock; core 1 encodes) and none of it
  holds on HSTX.
- Settings check the stored mode against the running driver's list and
  fall back to its default. New modes are appended to the id enum.
- `video_none` takes the scanline callback and never calls it: hw2 can
  boot the whole firmware headless, driven over a line port, before any
  HSTX register is written.

### Render planners

Today's frame plan (devlog 024) is a PIO planner. It assumes core 0
races the beam in an interrupt inside about 8000 cycles a line while
core 1 encodes TMDS; PAIR / PLAIN / MIXED exist to save cycles a cell on
a starved core. HSTX removes the premise: the hardware encodes, core 1
is free, sysclk is not the bit clock.

```c
/* lib/render/render.h */
struct render_planner {
	const char	*name;
	void	(*plan)(struct render *render);	/* main loop, once a frame */
	video_scanline_fn scanline;		/* carries the plan out */
};
extern const struct render_planner render_planner_beam;	/* today's */
extern const struct render_planner render_planner_hstx;	/* phase 3 */
```

`app.c` picks one from `machine.video->traits`. Both are pure, so the
HSTX planner can be written and unit-tested on the host before hw2
exists.

The HSTX planner comes in two stages:

- **Stage A: none.** Bring the HSTX driver up with
  `render_planner_beam` unchanged. If the picture is wrong, it is the
  driver. Then instrument (the standing rule: measure first).
- **Stage B: a run planner, if the numbers ask for it.** HSTX's command
  stream can repeat one pixel N times, so a solid run costs the CPU
  nothing. The plan gains a span kind, FILL (borders, blank rows, the
  empty tail of a line), and a scanline's output becomes a short list of
  runs, each a fill or a pointer to drawn pixels. A terminal screen is
  mostly background; this is where larger modes would come from. It also
  ends the single scanline contract between the two drivers, which is
  why it is not the first move.

### Memory

```c
struct machine_memory {
	size_t	 graphics_budget;	/* SRAM tile pool; 256 KiB today */
	size_t	(*heap_free)(void);
	void	*cold_base;		/* PSRAM, or nullptr */
	size_t	 cold_bytes;
};
```

PSRAM shares the QSPI bus with the flash. Rule (to go in `STYLE.md`
§6): **nothing the scanline path reads may live in PSRAM.** It is slow
through the XIP cache and, we expect, unreachable while a flash write
has XIP off. So PSRAM is the cold store and SRAM the hot one: Sixel
pages, scrollback and deeper colour live cold, and what is on screen is
copied hot before it is drawn. `lib/term` is handed a base and a size,
so host tests fake PSRAM with `malloc`.

### PS/2

`ps2port.c` has only ever run on the USB port's D+/D- pins (devlog 033).
`docs/hat.md` designs a PS/2 port on GPIO 16/17 and no firmware drives
it. hw2's mini-DIN on GPIO 34/35 is the same thing with other numbers,
so the Waveshare with its HAT can prove hw2's driver now.

- `ps2port` becomes instance-based: one for the USB-pin fallback (as
  now), one for `machine.ps2` when it is not `-1`.
- Waveshare: `{clk 17, data 16, pio 0}`. hw2: `{clk 35, data 34, pio 0}`
  (HSTX leaves pio0 free there).
- Receive only at first, as the existing PIO program is. Lock LEDs need
  host-to-device and come later.

## Steps (one devlog entry each)

### Phase 1: the Waveshare build, restructured

Every step builds, passes `pio test -e native`, and is flashed and
checked on the Waveshare before the next.

| Step | What | Proof |
|---|---|---|
| 1a | Commit `docs/rp2350_pi_console.h` as found (since moved to `lib/hal/boards/`). Restructure `platformio.ini` (shared base section; `pizero*` envs keep their names and gain the board flag; the `DVI_*` flags become PIO-only). `machine.h` and `machine_pizero.c`. `usbhost.c`, `ps2port.c` and `storage_sd.cpp` read their pins and PIO blocks from it. | USB keyboard and SD mount work |
| 1b | `struct line_driver`; `serial.c` instance-based; CDC line wrapped; the `app.c` ternaries go; SET-UP's port list from the machine. | `hostshell.py` and `getty.py` sessions |
| 1c | `struct video_driver`; `git mv video.c video_pio.c` as its own commit; mode table into the driver; `struct render_planner` with the beam planner as its one member, pointing at the existing functions. `render.c` is not cut. | `pizero-stats` cycles a line, before and after |
| 1d | `struct machine_memory`; today's `GRAPHICS_BUDGET` and `board_free_heap` go through it. | a Sixel test picture |
| 1e | The HAT's PS/2 port. New behaviour, not refactor. | the user types on it |

Also in phase 1: `STYLE.md` (§1 boards, §3 the `machine_` prefix, §4
the three-kinds rule, "pin constants live in the machine file"),
`CLAUDE.md`, `docs/hardware.md`, and the comments in `board.h`,
`serial.h`, `usbhost.h`, `ps2port.h`, `settings.h` that name Waveshare
GPIOs as if they were universal.

Not in phase 1: splitting the scanline ring out of the video driver,
cutting `render.c`, any change to PIO-USB, the `console` envs.

### Phase 2: hw2 bring-up, no picture

1. `boards/rp2350_pi_console.json`, `variants/rp2350_pi_console/`
   (RP2350B, `RP2350_PSRAM_CS 0`), `[env:console]` and `console-debug`,
   `machine_console.c` (the pin names from `rp2350_pi_console.h`, which
   moves to `lib/hal/boards/`), `video_none`. Needs no hardware to prove
   it builds.
2. GPIO 44 rule: one file, the future `power.c`, ever touches it.
   Everything else leaves it an input; the board's pull-up holds power.
3. LED, then the USB CDC banner (`machine.name`, reset reason).
4. RS-232 and TTL ports, with `getty.py`.
5. SD on its moved pins.
6. **Done (devlog 041):** 8 MiB found, 4 MiB pattern test clean after
   the video mode's sysclk change and after a settings save; no retime
   needed after a flash write. `hal/coldmem.h` is the interface. Was:
   PSRAM: size, a pattern test, and the test again after a sysclk change
   and after a settings save (`psram_reinit_timing()` next to
   `board_flash_timing()`). The parts as fitted (from the user,
   2026-12-07): flash W25Q128JVSIQ, PSRAM APS6404L-3SQR-ZR. Check the
   core's default PSRAM clock ceiling (`RP2350_PSRAM_MAX_SCK_HZ`,
   109 MHz) against that part's datasheet (`../vt2350-hw2/datasheets`)
   before trusting it.

### Phase 3: HSTX

`video_hstx.c` on the SDK's HSTX registers (there is no SDK driver
library, only register and struct headers), after pico-examples'
`dvi_out_hstx_encoder`. Planner stage A, measure, then decide stage B.
Its mode list is whatever `clk_hstx` reaches on the real board.

Before core 1 draws: an audit of the renderer reading the grid from
another core. Today the scanline is an interrupt on the core that owns
the grid and never sees a half-finished write. The sync rule is written
into `STYLE.md` §6 first.

### Phase 4: input on hw2

PIO-USB patch 7 (set the GPIO base when the pins need it; upstream
tests "highest pin > 32", ours is written ">= 32"), logged in
`PATCHES.md`. VBUS on after host init, and as a real power-cycle for
the flap detector. PS/2 is numbers only by now.

### Phase 5 and on

Each its own milestone: soft power-off, hot-plug and EDID, card detect,
the profiler bar's second graph named by the driver, and what PSRAM
buys (more Sixel pages, scrollback, colour depth).

## Risks, worst first

1. **The HSTX driver**, on a board that does not exist yet. Softened by
   `video_none` and by writing the planner on the host.
2. **Core 1 reading the grid** while core 0 writes it.
3. **PSRAM across flash writes**: expected to need retiming as the flash
   does; unproven.
4. **The custom variant** on this platform fork: standard PlatformIO,
   not yet built here. First thing phase 2 finds out.

## Open questions

- Is the HAT's PS/2 section populated and level-shifted as
  `docs/hat.md` describes? Gates step 1e only.
- Env name for hw2: `console` is assumed.

## Progress

- 2026-12-03: header checked against the hw2 netlist. Plan written
  2026-12-07. Nothing implemented.
- 2026-12-07: **hw2 exists.** A built board enumerates in BOOTSEL
  (boot ROM v1.1; `picotool info -a`: RP2350, QFN80, ARM default, no
  program). That proves the power-hold circuit keeps a blank MCU
  powered, the crystal, the core supply and native USB. It proves
  nothing about the flash, the PSRAM or any GPIO: the boot ROM uses
  none of them. picotool 2.0.0 reports the silicon revision as
  "Unknown"; read it off the package marking (see below).

  **New order**, since phase 2 can now be tested: step 1a, then phase 2
  steps 1-3 (the `console` build with `video_none`: LED, USB banner),
  then the rest of phase 1 and phase 2 interleaved as suits.

  **Open: which silicon revision?** If the chip is an A2, erratum E9
  applies: an input-enabled pad with only a weak pull-down can sit near
  2 V and read high. The hot-plug divider (10k / 20k) is the one net on
  hw2 that leans on a pull-down that weak. Workaround if so: keep that
  pad's input buffer off except while sampling. Unverified; check
  before writing the hot-plug code (phase 5).
- 2026-12-07: **step 1a done, not yet run on a board.** `[firmware]`
  base section and `-DVEETEE_BOARD_PIZERO`; `machine.h` and
  `machine_pizero.c`; `usbhost.c`, `ps2port.c` and `storage_sd.cpp` read
  their pins and PIO blocks from it. All six `pizero*` envs build, 153
  host tests pass, the core 1 audit is clean, text grew 104 bytes
  (822824 to 822928). Owed: a USB keyboard and an SD mount on the
  Waveshare board.
- 2026-12-07: **hw2 runs the firmware** (devlog 034). `env:console`,
  `-debug` and `-bringup`; `boards/` and `variants/` hold the board and
  its arduino-pico variant; `machine_console.c`; `video_none.c`.
  Brought forward from later steps to get there: the UART's pins and
  the LED are in `struct machine` (plain data; `line_driver` is still
  step 1b), and `video.c` is wrapped in `VEETEE_VIDEO_PIO` (it is not
  yet renamed or a driver struct; step 1c).

  Proven on the board: flash (picotool wrote and verified 883 KiB), the
  boot line on UART1 (GPIO 20), the ACT LED, native USB (CDC line and
  the automation HID), upload by 1200-baud touch, the terminal answering
  CPR and DA over the USB line, and the SD card on its SPI1 pins (two
  screenshots saved, about 440 ms each).

  Not yet tried on hw2: PSRAM (the variant doesn't define
  `RP2350_PSRAM_CS` yet), UART1 receive, the RS-232 port, the USB host
  port, PS/2, the power button, anything HDMI. GPIO 44 untouched.

  Still owed on the Waveshare board: everything since step 1a. All six
  `pizero*` envs build and the host tests pass, nothing more.
- 2026-12-07: **phase 3, stage A: hw2 has a picture** (devlog 035).
  `video_hstx.c`: three chained DMA channels, one buffer a scanline,
  the interrupt alone on core 1; the producer side is a copy of
  `video.c`'s (to be shared in step 1c). `render_planner_beam`, i.e.
  `render.c` as it is, unchanged. `video_none.c` stays, behind
  `env:console-headless`. 640x480 @ 60 measured: render 2773 avg / 3531
  max of 8000 cycles a line, 60.0 frames/s, no starved lines. The other
  six modes are untested on HSTX. The lane map is in `struct machine`.

  Stage B (a run planner) has no case yet at these numbers. The
  concurrency audit for rendering on core 1 wasn't needed: core 0 still
  renders.
- 2026-12-07: **phase 4, first half: a USB keyboard on hw2** (devlog
  036). PIO-USB patch 7 (GPIO base 16 for a port on GPIO 32 and up,
  64-bit pin masks); `usbh.vbus_en` in `struct machine`, driven high
  after host init; `ps2port.c` encodes `wait gpio` relative to the
  block's base (untried). One low-speed keyboard, keys reach the
  terminal. With the host running: render 2785 avg / 6544 max of 8000
  cycles a line (the SOF interrupt), no starved lines. Owed: a hub, a
  full-speed device, replugging, and all of it on the Waveshare board.
- 2026-12-07, decided: **EDID before more modes.** Read the monitor's
  EDID over DDC (GPIO 8/9) and take its safe timings first, then decide
  which video modes to offer from that; the other six modes aren't
  tested on HSTX by hand before then. So the parser (pure, in `lib/`,
  host-tested) moves ahead of the rest of phase 5.
- 2026-12-07: **EDID is read and parsed** (devlog 037). `lib/edid`
  (pure: base block and one CTA-861 extension; 11 host tests, one of
  them the bench capture dongle's real ROM) and `lib/hal/ddc.c` (I2C0,
  pins in `struct machine`; the Waveshare board's are from the
  schematic and unrun). Read once at boot, shown in the banner and the
  stats log; nothing acts on it. Also seen: 800x480 @ 60 runs on HSTX
  (set from SET-UP; 8517 worst of 9920 cycles a line, no starved
  lines), a mode the dongle doesn't list.

  Next, and a design question before it is code: what makes an
  unlisted mode safe to offer (range limits, the TMDS ceiling, a
  confirm-or-revert in SET-UP?), and what to do when there is no EDID
  at all. Then HPD and a re-read on hot-plug.
- 2026-12-07: **unlisted modes are offered on trial** (devlog 038; the
  user's call: offer everything, confirm or revert). The untried mode
  crosses one restart in a watchdog scratch register and reaches flash
  only on Enter. Both ways seen on hw2. Found on the way: the HSTX
  driver hung every save-and-restart until the watchdog (catch-up
  burst after a flash erase, slice valve, `render_pause`); the
  producer now resyncs to scanout's row. Five of seven modes seen on
  HSTX; 960x540 and 1280x720 @ 30 not yet.

  `render_pause` waited for a renderer that may have yielded to the
  main loop it is called from: not latent, it hung about one save in
  eight on hw2. It polls now (`render.while_paused`); both drivers.
- 2026-12-07, done (devlog 039): **hw2's second UART.**
  `machine.serial` is a list (3-pin TTL header on UART1 first, RS-232
  on UART0 second), `LINE_UART2` in the settings, SET-UP offers what
  the board has. A list of numbers, not yet step 1b's
  `struct line_driver`. Both proven both ways at 115200 8N1. CTS was
  never an input on either board (wrong pin function since devlog
  030): fixed, both directions proven on hw2's RS-232 (the
  board's RTS with `sendkeys.py 'line:hold'`, a debug-build hold on
  the line reader).
- 2026-12-07, done as far as it goes (devlog 039): **the splash's
  three seconds.** EDID, USB host start and settings were already
  behind it; the card mount now is, and the splash waits up to 2 s
  more for a USB device still enumerating. Left: the boot banner's
  USB line is written before enumeration; the card scan stays at
  SET-UP's opening, where its result is fresh.
- 2026-12-07: SET-UP's Display page lists the monitor's EDID modes.
  960x540 @ 60 seen on HSTX (the user's setting); 1280x720 @ 30 is
  the last one unseen.
- 2026-12-07: the resync fix livelocked on any save that didn't
  restart (scanout dropped the lines the producer had jumped ahead
  to): scanout now keeps lines still to come. One 1616-line burst per
  save, the flash erase itself, then clean.

