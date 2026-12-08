/*
 * setup.h — the SET-UP screen, VT-terminal style.
 *
 * Layering: pure module above render/ (grid) and font/. It edits a working
 * copy of the settings and draws into a grid of its own, which the app
 * shows in place of the terminal's screen while SET-UP is open, so the
 * terminal session underneath is left exactly as it was.
 *
 * The module never touches hardware or the terminal: setup_key() returns
 * what the user asked for (save, exit, ...) and the app carries it out,
 * then reports back with setup_message().
 */
#ifndef SETUP_H
#define SETUP_H

#include <stdbool.h>

#include "font.h"
#include "grid.h"
#include "keys.h"
#include "settings.h"

enum setup_action {
	SETUP_NONE,		/* key handled inside the menu (or ignored) */
	/*
	 * Leave with nothing unsaved: `work` is as SET-UP opened, or as
	 * saved with S (applied now, restarting for a saved new mode).
	 */
	SETUP_EXIT,
	SETUP_SAVE_EXIT,	/* write `work` to flash, apply it, leave */
	SETUP_DISCARD,		/* leave as if never here: nothing applied */
	SETUP_SAVE,		/* apply `work` and write it to flash */
	SETUP_RECALL,		/* replace `work` with the saved settings */
	SETUP_DEFAULTS,		/* replace `work` with factory defaults */
	SETUP_RESET_TERMINAL,	/* hard-reset the terminal (RIS) */
};

/*
 * Every line SET-UP shows, on any page. The order is only what pages and
 * tests refer to; nothing here is stored. Settings come first, then the
 * directory's entries (pages and actions).
 */
enum setup_item {
	ITEM_RESOLUTION,
	ITEM_FONT,
	ITEM_SIZE,
	ITEM_EMULATION,
	ITEM_DEPTH,
	ITEM_UTF8,
	ITEM_ALTSCREEN,
	ITEM_SIXEL,
	ITEM_SCHEME,
	ITEM_CURSOR,
	ITEM_BLINK,
	ITEM_WRAP,
	ITEM_NEWLINE,
	ITEM_ECHO,
	ITEM_BELL,
	ITEM_SCREENSHOT,
	ITEM_PRINTER,
	ITEM_CAPTURE,
	ITEM_NEWLINES,
	ITEM_STATUS,
	ITEM_PEEK,
	ITEM_PROFILER,
	ITEM_ANSWERBACK,
	ITEM_LINE_PORT,
	ITEM_BAUD,
	ITEM_DATA_BITS,
	ITEM_PARITY,
	ITEM_STOP_BITS,
	ITEM_FLOW,
	ITEM_SETTINGS_END,	/* not an item: the settings end here */
	/* The directory's entries. */
	ITEM_PAGE_DISPLAY = ITEM_SETTINGS_END,
	ITEM_PAGE_TERMINAL,
	ITEM_PAGE_COMMS,
	ITEM_PAGE_CARD,
	ITEM_HOTKEYS,		/* opens the Hotkeys page */
	ITEM_SAVE,
	ITEM_RECALL,
	ITEM_DEFAULTS,
	ITEM_RESET,
	ITEM_SAVE_EXIT,
	ITEM_EXIT,
	ITEM_COUNT
};

/*
 * SET-UP opens on a directory of pages, as a VT420/VT520 does: Enter
 * opens one, Esc comes back. S, R, D, F3 and F4 work on every page.
 */
enum setup_page {
	PAGE_DIRECTORY,
	PAGE_DISPLAY,
	PAGE_TERMINAL,
	PAGE_COMMS,
	PAGE_CARD,
	PAGE_HOTKEYS,
	PAGE_RESOLUTION,	/* opened from the Display page, not here */
	PAGE_COUNT
};

/*
 * What's on the SD card, scanned by the app when SET-UP opens: fonts
 * from /fonts (name without ".psf", with the cell size from its PSF2
 * header) and base16 schemes from /schemes (name without ".yaml"). They
 * follow the built-in fonts and schemes in their SET-UP lists, and are
 * stored in the settings as "sd:name" / the scheme name.
 */
#define SETUP_CARD_NAME_MAX	(SETTINGS_FONT_MAX - 3)	/* minus "sd:" */

struct setup_card_font {
	char		name[SETUP_CARD_NAME_MAX];
	uint8_t		width;
	uint8_t		height;
};

struct setup_catalogue {
	unsigned	font_count;
	const struct setup_card_font *fonts;
	unsigned	scheme_count;
	const char	(*schemes)[SETTINGS_SCHEME_MAX];
};

/*
 * A colour scheme as the Display page previews it: the terminal's
 * default foreground and background and its 16 ANSI colours, 8-bit RGB.
 * (base16.h has the same shape; this layer doesn't know that module.)
 */
struct setup_colours {
	uint8_t		ansi[16][3];
	uint8_t		fg[3];
	uint8_t		bg[3];
};

struct edid_info;	/* edid.h; only pointed at here */

struct setup {
	struct settings	 work;		/* the settings being edited */
	/* As SET-UP opened, or as last saved: "changed" is against this. */
	struct settings	 baseline;
	bool		 confirming;	/* leaving asked "Save changes?" */
	struct grid	*grid;
	const struct font *font;	/* to look up glyphs while drawing */
	unsigned	 page;		/* enum setup_page */
	unsigned	 selected;	/* enum setup_item, on `page` */
	unsigned	 running_resolution;	/* mode the hardware is in now */
	/* Bit n: video mode n is taken on trial (setup_set_trial_modes). */
	uint32_t	 trial_modes;
	/* Bit n: mode n is outside the monitor's stated range
	 * (setup_set_range_modes). */
	uint32_t	 range_modes;
	/* Bit n: mode n failed a trial lately (setup_set_failed_modes). */
	uint32_t	 failed_modes;
	/* How each Port choice reads; nullptr: not offered (setup_set_ports). */
	const char	*ports[LINE_PORT_COUNT];
	const char	*monitor;	/* setup_set_monitor; may be nullptr */
	const struct edid_info *edid;	/* setup_set_edid; may be nullptr */
	struct setup_colours preview;	/* setup_set_preview */
	bool		 preview_shown;
	bool		 editing;	/* typing into the answerback field */
	unsigned	 scroll;	/* first item shown (short screens) */
	/* The Hotkeys page: a list of tools, Enter to press a new key. */
	unsigned	 hotkey_selected;	/* index into the page's list */
	bool		 capturing;	/* waiting for the key to bind */
	char		 message[64];
	char		 storage[36];	/* SD card status, title row */
	struct setup_catalogue card;	/* empty without a card */
};

/*
 * Open SET-UP on `grid` (any size >= 64x22) editing a copy of `current`.
 * `running_resolution` is the video mode actually in use, so the menu can
 * flag a pending change (which needs a restart).
 */
void	setup_begin(struct setup *setup, const struct settings *current,
	    struct grid *grid, const struct font *font,
	    unsigned running_resolution);

/*
 * Which video modes (bit n: enum video_mode_id n) the monitor hasn't
 * said it takes. SET-UP still offers them all; it says of these that
 * the restart will ask whether to keep the mode. The asking itself is
 * the caller's (app.c). None, until this is called.
 */
void	setup_set_trial_modes(struct setup *setup, uint32_t modes);
/*
 * Which of those the monitor goes further about: its range limits
 * exclude them (too few or too many frames a second). Still offered,
 * still on trial, and the Resolution line says so: a capture box locks
 * to such a mode while the monitor behind it shows "out of range".
 */
void	setup_set_range_modes(struct setup *setup, uint32_t modes);
/*
 * Which modes were tried and didn't work (the chip stopped, or failed
 * its self-test): the Resolution page says so on their rows. They stay
 * selectable and still go on trial.
 */
void	setup_set_failed_modes(struct setup *setup, uint32_t modes);
/* Would saving this SET-UP's video mode start such a trial? */
bool	setup_mode_on_trial(const struct setup *setup);

/*
 * The board's UARTs, as the Port setting should show them: `uart` for
 * LINE_UART, `uart2` for LINE_UART2; nullptr for one the board lacks,
 * which is then skipped when stepping through the choices. Until this
 * is called: one UART, described as the Waveshare header's. The strings
 * must outlive SET-UP.
 */
void	setup_set_ports(struct setup *setup, const char *uart,
	    const char *uart2);

/*
 * What the monitor says of itself, for the Display page: one string of
 * words ("Monitor: ACME 24.  It lists: 640x480@60 ..."), which is
 * wrapped into the space under the page's settings, and cut short with
 * "..." if that isn't enough. nullptr (the default): nothing is shown.
 * Words, not a list of modes, so that this layer needn't know EDID.
 * The string must outlive SET-UP.
 */
void	setup_set_monitor(struct setup *setup, const char *text);

/*
 * The monitor's EDID, for the Resolution page: its second list is what
 * the monitor lists, each with the mode made for it or the reason there
 * is none. nullptr (the default): no EDID was read. Kept as a pointer:
 * it must outlive SET-UP.
 */
void	setup_set_edid(struct setup *setup, const struct edid_info *edid);

/*
 * The colours of the scheme `work` names now, for the sample the
 * Display page draws under its settings: a few lines as a terminal in
 * that scheme would show them, and the 16 ANSI colours. The caller
 * resolves the scheme (a card scheme is a file to read) and calls this
 * again whenever work's scheme changes; nullptr: no sample (the scheme
 * couldn't be read). Copied.
 */
void	setup_set_preview(struct setup *setup,
	    const struct setup_colours *colours);

/*
 * SET-UP has been moved to another font, another grid, or both (the
 * app's font preview: SET-UP itself is drawn in the font being
 * chosen). Glyphs are looked up afresh and everything is redrawn. The
 * grid must be at least as big as setup_begin asks.
 */
void	setup_rehome(struct setup *setup, struct grid *grid,
	    const struct font *font);

/*
 * Handle one key; redraws as needed. F4 saves and leaves; F3 and Esc
 * leave via setup_exit().
 */
enum setup_action setup_key(struct setup *setup, const struct key_event *key);

/*
 * Leave (F3, Esc, Exit, or a BOOTSEL tap). Nothing changed: SETUP_EXIT.
 * Changed (setup_dirty): ask "Save changes?" (and "...and restart?" if
 * setup_dirty_reset) and return SETUP_NONE; the answer is the next key:
 * Y or F4 is SETUP_SAVE_EXIT, N is SETUP_DISCARD, anything else goes
 * back to the menu.
 */
enum setup_action setup_exit(struct setup *setup);

/*
 * Has anything changed since SET-UP opened, or since the last save? The
 * user's two flags, worked out rather than kept, so changing a setting
 * back clears them: "dirty" for any change, "dirty reset" for a new
 * resolution (saving it means a restart).
 */
bool	setup_dirty(const struct setup *setup);
bool	setup_dirty_reset(const struct setup *setup);

/* The app wrote `work` to flash: changes are counted from here now. */
void	setup_saved(struct setup *setup);

/* Offer the card's fonts and schemes (the arrays must outlive SET-UP). */
void	setup_catalogue(struct setup *setup,
	    const struct setup_catalogue *card);
/* Set the SD card status shown in the title row ("SD: 7.4 GB FAT32"). */
void	setup_storage(struct setup *setup, const char *text);
/* Show a status line message (e.g. "Saved.") and redraw. */
void	setup_message(struct setup *setup, const char *text);

void	setup_draw(struct setup *setup);

/*
 * The grid a font gives on a width x height screen with terminal size
 * setting `size` (enum terminal_size): full, or the fixed size clamped to
 * what fits. Returns true if the fixed size had to be clamped.
 */
bool	setup_grid_for(const struct font_builtin *builtin, unsigned size,
	    unsigned width, unsigned height, unsigned *cols, unsigned *rows);
/* The same, from a cell size (for fonts on the card). */
bool	setup_grid_for_cell(unsigned cell_w, unsigned cell_h, unsigned size,
	    unsigned width, unsigned height, unsigned *cols, unsigned *rows);

#endif /* SETUP_H */
