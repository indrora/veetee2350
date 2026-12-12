# VeeTee 2350 Style Guide

Read this before touching the code. It applies to humans and to coding
assistants (Claude, Copilot, etc.). If you're an assistant: follow it, and
update it when the project settles on a new convention. Don't invent a
parallel one.

## 1. Language and toolchain

- **C23** (`-std=gnu23`) on GCC 14, which arduino-pico ships. Use C23
  features where they make things clearer: `nullptr`, `bool` as a keyword,
  `constexpr` objects, `static_assert` without a message, `[[nodiscard]]`,
  `[[maybe_unused]]`, digit separators (`393'504`), binary literals,
  `typeof`.
- **No C++ in our code.** The only C++ files are shims in `src/`:
  `main.cpp` hands Arduino's `setup()`/`loop()` to C entry points and
  wraps the USB line port and the debug builds' automation HID
  (`usbio`); `storage_sd.cpp` wraps SdFat
  (`storage`). Each implements a C header in `lib/hal/` and holds no
  policy. Everything else is `.c`/`.h`.
- Firmware environment: PlatformIO, `maxgerhardt/platform-raspberrypi`,
  arduino-pico core. Two boards: `waveshare_rp2350_pizero` (`env:pizero`)
  and this project's own `rp2350_pi_console` (`env:console`; `boards/`,
  `variants/`). See §4, "Boards".
- Host environment: `pio test -e native` builds hardware-independent
  modules (`term/`, `render/` maths, `input/`) for the Mac and runs Unity
  tests there.
- Call pico-sdk APIs (`hardware/*.h`, `pico/*.h`) directly. Only use
  Arduino APIs where the core forces us to (USB bring-up, `setup`/`loop`).

## 2. Formatting: BSD Kernel Normal Form (style(9)), with one exception

- Indent with **tabs** (8 wide). Continuation lines get 4 spaces past the
  indent.
- Wrap lines at 80 columns, but don't mangle a string or a table just to
  hit that.
- A function's return type goes on its own line, with the name at column 0:

  ```c
  static int
  screen_scroll_up(struct screen *scr, int top, int bottom, int count)
  {
  	...
  }
  ```

- Opening brace on the same line for control statements and struct
  definitions. On its own line for function bodies.
- Space after keywords (`if (`, `for (`, `while (`, `switch (`, `return`).
  No space after a function name.
- `switch`: `case` labels are not indented relative to `switch`.
  Fallthrough is marked `[[fallthrough]];`.
- Braces are optional for single statements, unless any branch of the same
  `if`/`else` chain uses them.
- Pointers bind to the name: `char *buf`, not `char* buf`.
- `return` values are not parenthesised: `return count;`.

**The exception:** use descriptive variable names. Write `row`, `col`,
`glyph_index`, `cell_count`, not `r`, `c`, `gi`, `n`. Loop counters can be
`i`/`j` only when they are nothing but counters.

## 3. Naming

| Thing                 | Convention                     | Example                    |
|-----------------------|--------------------------------|----------------------------|
| Functions, variables  | `snake_case`, module prefix    | `video_init`, `term_feed`  |
| Types                 | `struct name`, no typedefs for structs | `struct cell`      |
| Opaque handles        | `typedef struct x x_t` is OK only for opaque types in public headers | |
| Enums                 | `enum name { NAME_VALUE }`     | `CELL_ATTR_BOLD`           |
| Macros / constants    | `UPPER_SNAKE`                  | `TERM_COLS`                |
| File-local            | `static`, no prefix needed     | `static void emit_row()`   |

Every public symbol starts with its module's prefix (`video_`, `usbio_`,
`serial_`,
`flashcfg_`, `board_`, `term_`, `render_`, `grid_`, `font_`, `keys_`,
`settings_`, `setup_`, `about_`, `ymodem_`, `zmodem_`).

## 4. Project layout and layering

```
src/            main.cpp shim and app glue (app.c: wires modules together)
include/        public headers that cross module boundaries
lib/hal/        hardware abstraction: video (DVI), usbio (CDC, HID), serial
                (the header's UART), clocks, flash
lib/term/       escape-sequence handling (libvterm state) -> cell grid model
                graphics.c: Sixel images as CELL_GRAPHIC cells + tile pool
lib/sixel/      streaming Sixel decoder (pure, no allocation, host-testable)
lib/qoi/        streaming QOI image encoder (pure, host-testable)
lib/ymodem/     YMODEM file transfer state machine (pure, host-testable)
lib/zmodem/     ZMODEM file transfer state machine (pure, host-testable)
lib/edid/       monitor EDID + CTA-861 parser (pure, host-testable)
lib/videomode/  video mode list: fixed + generated for the monitor (pure)
lib/render/     cell grid + font -> scanlines (pure, host-testable)
lib/font/       font formats (PSF2) and the embedded default font
lib/input/      keyboard byte stream -> key events (pure, host-testable)
lib/setup/      settings record + SET-UP screen (pure, host-testable)
                setup.c is the frame; page/<page>.c is one page each,
                described by a `struct setup_page_def` (page/common.h)
lib/PicoDVI/    vendored libdvi (BSD-3), see its PATCHES.md
lib/libvterm/   vendored libvterm (MIT)
test/           Unity tests, run on the host (native env)
tools/          host scripts (font conversion, capture, etc.)
docs/           design notes, spike reports
```

Dependencies only point **downward**: `src` → `term`/`render`/`input` →
`font` → `hal`. Pure modules (`term`, `render`, `input`, `font`) never
include a `hardware/*` or `pico/*` header, so they always compile on the
host. Anything that touches silicon lives in `lib/hal/`.

### Boards

What differs between boards has exactly one home each
(`lib/hal/machine.h`, `docs/plan-board-split.md`):

- **A number** (a GPIO, a PIO block, a UART instance): a field of
  `struct machine`, set in `lib/hal/machine_<board>.c`. No driver holds
  a pin number of its own.
- **Something a board lacks**: that field is `-1` or `nullptr` and the
  driver tests it. Not an `#ifdef`.
- **A different driver**: its own file, wrapped whole in the
  `VEETEE_VIDEO_...`-style macro `machine.h` defines for the board.

A **build variant** that leaves a driver out follows the third rule:
the "NDB" envs (`-DVEETEE_NO_STORAGE`) build `src/storage_none.c` in
place of `src/storage_sd.cpp`, each wrapped whole in that macro. The
card's users are not `#ifdef`ed; menus ask `storage_present()`.

`#ifdef VEETEE_BOARD_...` appears in `machine.h` and around each
`machine_<board>.c`, and nowhere else. Public symbols of this module
start `machine_`; the one object is `machine`.

## 5. Comments and documentation

The rule is **"show your work"**:

- Every file opens with a block comment saying what the module does and
  where it sits in the layering.
- Every non-trivial function gets a comment explaining *why* it works the
  way it does: invariants, units, ownership, which core calls it, and its
  timing budget.
- Magic numbers either get a named constant or a comment that derives the
  number (e.g. "25.2 MHz pixel clock × 10 bits/symbol = 252 MHz sysclk").
- Cite the spec for every escape sequence handled: DEC STD 070, the
  VT100/VT220 manuals, or xterm's ctlseqs. Format: `/* DECSTBM, ctlseqs
  "CSI Ps ; Ps r" */`.
- Long design discussions go in `docs/` and the code links to them.

## 6. Embedded rules

- **No dynamic allocation after init.** `malloc` is only allowed during
  startup, and only through a module's `*_init`. Prefer static storage.
  Memory budgets live in `docs/memory.md`.
- **Core ownership is explicit.** Core 1 runs DVI scanout and TMDS
  encoding only. Core 0 runs USB, parsing and screen updates. Anything
  shared between the cores is documented at its declaration, with the
  synchronisation used (spinlock, queue, or single-writer + `volatile` +
  memory barrier).
- Code that runs in the scanline path is marked `__not_in_flash_func` or
  placed in RAM, and its per-line cycle budget is noted in a comment.
  Small helpers it calls must be `HOT_INLINE` (always_inline): the core
  builds at -Os, which out-lines `static inline` functions into flash.
- **Hot path changes are measured, not guessed.** Before and after,
  run the profile build (`env:pizero-profile`, `VEETEE_RENDER_PROFILE`)
  on the same screens and compare the numbers; keep the instrumentation
  in the code behind its `#define`, off by default. Estimates have been
  off by 3x (devlog 021, 024).
- **Loops are aligned** (`-falign-loops=16`, platformio.ini): without
  it the render loops' speed swung 10-15% with unrelated edits. When a
  hot-path number moves and the loop didn't change, suspect placement
  before code (devlog 022, 025).
- **Per-frame decisions belong in the frame plan** (`render_plan`, main
  loop), not in the scanline: what each row is made of, which loop
  draws it, what to preload. Keep rare cases out of the hot loops --
  their state alone costs the common case its registers (devlog 024)
  -- and let a stale plan cost speed, never pixels.
- **Core 1 must never execute from flash.** BOOTSEL reads and settings
  writes take XIP away. `python3 tools/core1_audit.py
  .pio/build/pizero/firmware.elf` checks this. Run it after touching
  anything core 1 can reach.
- **Nothing the scanline path or an interrupt reads may live in
  PSRAM** (`hal/coldmem.h`). It shares the flash's QSPI bus: slow when
  the XIP cache misses, and gone entirely for the ~45 ms of a settings
  write. PSRAM is the cold store -- scrollback, pictures not on screen,
  fonts being previewed -- and what is to be drawn is copied to SRAM
  first. Anything that changes sysclk calls `coldmem_retime()` beside
  `board_flash_timing()` before touching it again (devlog 041).
- Use fixed-width types (`uint8_t`, `uint32_t`) for hardware and
  wire-format data, and `int`/`size_t` for counts and indices.
- `static_assert` every layout assumption (struct sizes, table lengths).

## 7. Errors

- Functions that can fail return `bool` (true = success) or a negative
  errno-style `int`. Mark them `[[nodiscard]]`.
- Hardware init failures during boot go to `panic()` with a message. A
  terminal that can't show a picture has nothing better to do.
- Malformed input from the host is **never** fatal. Drop it and keep
  going. Terminals must be robust against garbage on the line.

## 8. Commits

Standard Commit format: `<type>: <summary>`, a blank line, then the body.
Use single-word types (`feature`, `fix`, `docs`, `build`, `refactor`,
`test`, `hal`, `term`, `render`). End with the `Co-Authored-By` trailer
when an assistant wrote the change.

## 9. Third-party code

Vendored code lives under `lib/<name>/`, keeps its own style and license
file, and gets a `PATCHES.md` that lists every local modification and the
reason for it. Don't reformat vendored code.
