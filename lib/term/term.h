/*
 * term.h — the terminal emulator: host bytes in, cell grid out.
 *
 * Layering: pure module above render/ and font/ (STYLE.md §4).
 *
 * Escape-sequence parsing and terminal state (cursor, modes, margins,
 * charsets, SGR pen, tab stops, DA/DSR replies...) are libvterm's state
 * layer. This module is the glue: libvterm's state callbacks become writes
 * into our render-ready grid (lib/render/grid.h), and its output callback
 * (device replies) goes back to the host through `output`.
 *
 * libvterm's own screen layer is deliberately NOT used: it keeps ~36 bytes
 * per cell for two screens, where our grid needs 12 (docs/spike-libghostty-
 * vt.md has the memory budget). The cost is that this file implements
 * scrolling, rectangle moves and erases itself.
 *
 * The primary and alternate screens are two grids; switching (DECSET
 * 47/1047/1049) just points the renderer at the other one.
 *
 * Fonts: the terminal owns its font. xterm's OSC 50 changes it:
 *   ESC ] 50 ; <name> BEL   switch to built-in font <name> (fonts.toml)
 *   ESC ] 50 ; #+ BEL       next built-in font (#- previous)
 *   ESC ] 50 ; ? BEL        reply ESC ] 50 ; <current name> BEL
 * A switch changes the grid size, so it rebuilds both screens and does a
 * full terminal reset (RIS-equivalent); the host is expected to re-read
 * the size (tools/setfont does it the resize(1) way) and redraw.
 *
 * Size: the host can ask (xterm window ops CSI 14/16/18/19 t), or enable
 * in-band resize notifications (DECSET 2048, as in contour/kitty/foot):
 * the terminal then sends CSI 48 ; rows ; cols ; height ; width t at once
 * and after every change (font, size setting, resolution).
 *
 * Runs on core 0. Not reentrant; one struct term per screen.
 */
#ifndef TERM_H
#define TERM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "font.h"
#include "graphics.h"
#include "grid.h"
#include "keys.h"
#include "render.h"
#include "scrollback.h"
#include "status.h"
#include "vterm.h"

/* Sink for bytes the terminal sends to the host (DA/DSR replies, ...). */
typedef void (*term_output_fn)(const char *bytes, size_t len, void *ctx);

/*
 * Emulation level: what the terminal claims to be (DA1/DA2 replies) and
 * the default feature set. SET-UP picks a level, then lets each feature be
 * overridden. term_emulation_preset() gives a level's defaults.
 */
enum term_emulation {
	EMU_VT100,
	EMU_VT220,
	EMU_VT340,
	EMU_XTERM,
	EMU_COUNT
};

enum colour_depth {
	DEPTH_MONO,		/* SGR colours ignored (VT100/VT220) */
	DEPTH_16,		/* ANSI 16 */
	DEPTH_256,		/* xterm 256 */
	DEPTH_TRUE,		/* 24-bit (shown as RGB565) */
	DEPTH_COUNT
};

struct term_emulation_info {
	const char	*name;
	const char	*term_hint;	/* TERM to use on the host */
	const char	*da1;		/* reply to CSI c, without CSI */
	const char	*da2;		/* reply to CSI > c, or nullptr */
	uint8_t		 depth;		/* defaults: */
	bool		 utf8;
	bool		 alt_screen;
	uint8_t		 sixel;		/* 0: none; else default bits/pixel */
};

extern const struct term_emulation_info term_emulations[EMU_COUNT];

/*
 * User-configurable behaviour (from SET-UP). Geometry and colours need a
 * screen rebuild + reset to apply; the rest are terminal modes applied in
 * place.
 */
struct term_options {
	uint8_t		fg_rgb[3];	/* default foreground */
	uint8_t		bg_rgb[3];	/* default background */
	unsigned	max_rows;	/* 0 = as many as the font fits */
	unsigned	max_cols;	/* 0 = as many as the font fits */
	uint8_t		cursor_shape;	/* enum cursor_shape */
	bool		cursor_blink;
	bool		autowrap;	/* DECAWM */
	bool		newline_mode;	/* LNM */
	char		answerback[32];	/* sent in reply to ENQ */
	uint8_t		emulation;	/* enum term_emulation */
	uint8_t		colour_depth;	/* enum colour_depth */
	bool		utf8;		/* off: 8-bit bytes, C1 + Latin-1 GR */
	bool		alt_screen;	/* off: ignore DECSET 47/1047/1049 */
	bool		sixel;		/* off: DCS q ignored, no ;4 in DA1 */
	uint8_t		sixel_bpp;	/* tile depth: 8, 4, 2 or 1 */
	bool		ansi_set;	/* use `ansi`, not xterm's 16 colours */
	uint8_t		ansi[16][3];	/* ANSI colours 0-15 (base16 schemes) */
	uint8_t		status_mode;	/* enum term_status_mode (status.h) */
	uint8_t		peek_seconds;	/* how long a peeking status line stays */
};

/* Current SGR state, as libvterm reports it through setpenattr. */
struct term_pen {
	VTermColor	fg;
	VTermColor	bg;
	bool		bold;
	bool		underline;
	bool		italic;
	bool		blink;
	bool		reverse;
	bool		conceal;
	bool		strike;
};

/*
 * A printer for Media Copy (MC, "CSI ... i"). The terminal turns print
 * screen, print line and auto print into text -- UTF-8, trailing blanks
 * trimmed, CR LF after each line, as a VT sends to its printer port --
 * and passes printer-controller data through untouched. Where it goes
 * is the embedder's business (VeeTee: a file on the SD card).
 */
enum term_printer_status {
	TERM_PRINTER_READY,
	TERM_PRINTER_NOT_READY,		/* e.g. no card in the slot */
	TERM_PRINTER_NONE,		/* switched off */
};

struct term_printer {
	/* Bytes for the printer; false if they couldn't be printed. */
	bool	(*write)(const uint8_t *bytes, size_t len, void *ctx);
	/* A print job (screen, line, controller session) is complete. */
	void	(*job_done)(void *ctx);
	enum term_printer_status (*status)(void *ctx);
	void	*ctx;
};

#define TERM_TITLE_MAX		64
#define TERM_TITLE_STACK	10	/* as xterm */

struct term {
	VTerm		*vt;
	VTermState	*state;
	struct font	 font;
	const struct font_builtin *font_source;
	const struct font_builtin *pending_font; /* OSC 50, applied after feed */
	struct render	*render;
	struct grid	 primary;
	struct grid	 alternate;
	struct grid	*screen;	/* the grid being written and shown */
	/* Lines gone off the top of `primary` (scrollback.h). */
	struct scrollback scrollback;
	struct term_pen	 pen;
	struct term_options options;
	uint8_t		 palette16[16][3];	/* for DEPTH_16 mapping */
	uint8_t		 ansi_default[16][3];	/* libvterm's own, from init */
	uint16_t	 default_fg;	/* RGB565 */
	uint16_t	 default_bg;
	uint16_t	 space_glyph;
	term_output_fn	 output;
	void		*output_ctx;
	uint32_t	 bells;		/* BEL count, for a future visual bell */

	/* DECSET 2048: report the size in-band whenever it changes. */
	bool		 resize_reports;

	/* Modes accepted and reported (DECRQM) but with no visible effect
	 * here, e.g. DECARM, DECNKM, KAM. Index into term.c's table. */
	uint8_t		 stored_modes[40];
	/* XTSAVE of stored modes: 0 = never saved, else 1 set / 2 reset. */
	uint8_t		 saved_stored_modes[40];
	uint8_t		 decsace;	/* DECSACE, reported by DECRQSS only */
	uint8_t		 conformance;	/* DECSCL level: 61 (VT100) .. 65 */

	/* OSC colour state (4/5/10-19 and their resets). */
	uint8_t		 palette_initial[256][3];	/* for OSC 104 */
	uint8_t		 special_colours[5][3];		/* OSC 5: bold..italic */
	uint8_t		 dynamic_colours[10][3];	/* OSC 10..19 */

	/* OSC argument, reassembled from libvterm's string fragments. */
	char		 osc_buf[160];
	size_t		 osc_len;
	bool		 osc_overflow;

	/* Presentation modes kept here so both grids can be updated
	 * when the screen switches. */
	bool		 cursor_visible;
	bool		 cursor_blink;
	uint8_t		 cursor_shape;
	bool		 reverse_video;

	/* Sixel images as graphic cells (graphics.c). */
	struct graphics	 graphics;

	/*
	 * xterm window state, for the window ops (CSI ... t) and their
	 * reports. There is no window: titles, the title stack, iconified
	 * and position are kept so the reports agree with the requests.
	 */
	char		 title[TERM_TITLE_MAX];		/* OSC 2 (and 0) */
	char		 icon_label[TERM_TITLE_MAX];	/* OSC 1 (and 0) */
	/* As xterm: every push saves both names; a pop restores the ones
	 * asked for and always consumes the entry. */
	struct {
		char	 title[TERM_TITLE_MAX];
		char	 icon_label[TERM_TITLE_MAX];
	}		 title_stack[TERM_TITLE_STACK];
	uint8_t		 title_depth;
	bool		 iconified;
	uint16_t	 window_x;
	uint16_t	 window_y;

	/* Media Copy (printer.c). */
	struct term_printer printer;
	bool		 has_printer;
	bool		 print_controller;	/* CSI 5 i ... CSI 4 i */
	bool		 auto_print;		/* CSI ? 5 i */
	uint8_t		 mc_held[4];	/* a possible CSI 4/5 i, held back */
	uint8_t		 mc_held_len;
	/* term_key_bytes: libvterm's keyboard output, caught. */
	uint8_t		*key_capture;
	size_t		 key_capture_len;
	size_t		 key_capture_cap;
	/* The status line and user lights (status.c). */
	uint8_t		 status_lights;	/* DECLL: bit n is L(n+1) */
	uint8_t		 status_type;	/* DECSSDT, enum term_status_type */
	struct term_status status;
};

/*
 * Build a terminal using built-in font `builtin`, sized to fit the screen
 * (see render_grid_size), and point `render` at its primary screen.
 * Returns false if the font is bad or memory runs out.
 */
[[nodiscard]] bool term_init(struct term *term,
	    const struct font_builtin *builtin, struct render *render,
	    term_output_fn output, void *output_ctx);

/*
 * Switch font: rebuild both screens at the new grid size and reset the
 * terminal. On a font load failure nothing changes and false is returned.
 * Allocation failure after the old screens are freed also returns false,
 * leaving the renderer paused (blank screen); callers treat that as fatal.
 */
[[nodiscard]] bool term_set_font(struct term *term,
	    const struct font_builtin *builtin);

/*
 * Apply a font + options together (SET-UP exit/recall). Rebuilds and
 * resets only if the font, row limit or default colours changed;
 * otherwise just applies the modes. Same failure contract as
 * term_set_font.
 */
[[nodiscard]] bool term_configure(struct term *term,
	    const struct font_builtin *builtin,
	    const struct term_options *options);

/*
 * Let Sixel images use up to `budget` bytes of heap for tiles, measured
 * with `heap_free` (see graphics.h for how the pool coexists with grid
 * rebuilds). Without this, Sixel images are parsed and dropped. Call
 * after term_init.
 */
void	term_set_graphics_budget(struct term *term, size_t budget,
	    graphics_heap_fn heap_free);
/* Called now and then during long image work (dithering a big image). */
void	term_set_keepalive(struct term *term, void (*keepalive)(void));

/*
 * Keep the lines that scroll off the top of the primary screen in
 * `bytes` at `memory` (scrollback.h; on hw2 that is PSRAM, so nothing
 * here hands it to the renderer). Call after term_init, once; the
 * memory is the caller's and is never freed here. nullptr: none.
 */
void	term_set_scrollback(struct term *term, void *memory, size_t bytes);
/* Lines held, and lines ever pushed (wraps: for anchoring a view). */
unsigned term_scrollback_lines(const struct term *term);
uint32_t term_scrollback_pushed(const struct term *term);
/*
 * Draw into `view` the screen as it would look scrolled `back` lines
 * into the history: history above, and below it whatever of the live
 * screen is still in the window. `view` is an ordinary grid of the
 * screen's size (the caller's, in SRAM: this is the copy-out that
 * lets the renderer show cold memory). Its cursor is hidden. Returns
 * the `back` used: clamped to the lines held; 0 with no history, on
 * the alternate screen, or if `view` is the wrong size, and then
 * nothing is drawn.
 */
unsigned term_scrollback_view(struct term *term, struct grid *view,
	    unsigned back);

/* Attach a printer (nullptr: none -- MC is ignored, DSR says so). */
/*
 * Parking (park.c): move the terminal's big memory -- both screens'
 * cells and the Sixel tile pool -- out of the heap into a cold store,
 * and bring it back. It is how something else (the About screen) gets
 * to use most of the SRAM for a while and the session comes back
 * exactly as it was: every cell, the cursor, the alternate screen, the
 * pictures. The scrollback is not touched; it is cold already.
 *
 * WHILE PARKED THE TERMINAL HAS NO SCREENS. The caller must have the
 * renderer off its grids before term_park (render_pause, or another
 * scanline callback), and between the two calls must not feed it, reset
 * it, configure it, poll its status line or read its grids. Keys may
 * still be encoded (term_key_bytes). Core 0, thread code.
 *
 * term_park: false if the cold store can't hold it all, and then
 * nothing has moved. term_unpark: false if the screens can't be had
 * back from the heap, and then it is still parked -- free something and
 * call again. A pool that can't be had back is not a failure: the
 * pictures are dropped and the text returns. Unparking what isn't
 * parked is a harmless yes.
 */
#define TERM_PARK_BLOCKS	3

struct term_cold {
	void	*(*alloc)(size_t bytes);	/* nullptr: none to be had */
	void	 (*release)(void *block);
};

struct term_park {
	void		*cold[TERM_PARK_BLOCKS];	/* where each went */
	size_t		 bytes[TERM_PARK_BLOCKS];	/* 0: nothing to move */
	bool		 tiles_shown;	/* the renderer had the pool */
	bool		 parked;
};

[[nodiscard]] bool term_park(struct term *term, struct term_park *park,
	    const struct term_cold *cold);
[[nodiscard]] bool term_unpark(struct term *term, struct term_park *park,
	    const struct term_cold *cold);

void	term_set_printer(struct term *term,
	    const struct term_printer *printer);

/* Hard reset (like RIS), then re-apply the configured modes. */
void	term_reset(struct term *term);
void	term_free(struct term *term);

/* Feed bytes received from the host. Any amount, any split. */
void	term_feed(struct term *term, const uint8_t *bytes, size_t len);

/*
 * What a key from the board's own keyboard (USB, hidkbd.h) sends to the
 * host: the bytes this terminal's modes call for (cursor keys DECCKM,
 * keypad DECKPAM, new line LNM), from libvterm's keyboard encoder. Puts
 * them in `out` rather than sending them, so the caller can echo or
 * record them too. 0 for keys that send nothing (Print Screen, Pause).
 */
size_t	term_key_bytes(struct term *term, const struct key_event *key,
	    uint8_t *out, size_t cap);
/* Media Copy print screen (CSI i), for the Tools menu; needs a printer. */
void	printer_print_screen(struct term *term);

/* Send keyboard input towards the host (encoded by the caller). */
static inline void
term_send(struct term *term, const char *bytes, size_t len)
{
	term->output(bytes, len, term->output_ctx);
}

#endif /* TERM_H */
