/*
 * settings.h — the terminal's user settings (what SET-UP edits and saves).
 *
 * Layering: pure module. The record is a plain struct written to flash
 * as-is (hal/flashcfg), so its layout is versioned: bump SETTINGS_VERSION
 * whenever fields change, and stale records fall back to defaults.
 * A CRC-32 over everything before `crc` rejects erased (0xff) or torn
 * flash.
 */
#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

#define SETTINGS_MAGIC		0x45455456u	/* "VTEE" little-endian */
#define SETTINGS_VERSION	16	/* 2 resolution, 3 size, 4 emulation, 5 sixel,
				   6 card fonts and schemes, 7 screenshots,
				   8 printer, 9 sixel depth, 10 hotkeys,
				   status line, capture, 11 profiler bar,
				   12 replay newlines, 13 serial line,
				   14 monitor modes, 15 their ids moved,
				   16 overclocked ones */
/*
 * Oldest record settings_upgrade() can read: from version 9 on, fields
 * were only ever appended (just before `crc`), so an older record is a
 * prefix of today's. Keep it that way, or extend settings_upgrade().
 */
#define SETTINGS_UPGRADE_FROM	9
#define SETTINGS_FONT_MAX	32	/* built-in name, or "sd:" + card file */
#define SETTINGS_SCHEME_MAX	32	/* card scheme file name, no ".yaml" */
#define SETTINGS_CARD_PREFIX	"sd:"
#define SETTINGS_ANSWERBACK_MAX	32

/*
 * Things a hotkey (or the Tools menu) can do, in the Tools menu's
 * order. The order is free: put a new tool where it reads best. What a
 * tool's hotkey is stored under is its slot (tool_hotkey_slot, the
 * table in settings.c), not its place here.
 */
enum tool {
	TOOL_MENU,		/* open the Tools menu itself */
	TOOL_SETUP,
	TOOL_SCREENSHOT,
	TOOL_PRINT_SCREEN,
	TOOL_PRINTER,		/* printer on/off */
	TOOL_CAPTURE,		/* capture to the card on/off */
	TOOL_REPLAY,
	TOOL_SEND,
	TOOL_RECEIVE,
	TOOL_FILES,		/* the file manager: no hotkey */
	TOOL_CLEAR,		/* clear the screen, home the cursor */
	TOOL_SOFT_RESET,	/* DECSTR */
	TOOL_HARD_RESET,	/* RIS */
	TOOL_ABOUT,		/* the About screen: no hotkey */
	TOOL_COUNT
};
/*
 * settings.hotkeys[] has this many slots, and that is part of the
 * stored record's layout: the array sits in the middle of the record,
 * and records upgrade by being a prefix of today's
 * (SETTINGS_UPGRADE_FROM), so it cannot grow without moving every field
 * after it. All twelve are taken. A new tool therefore has no hotkey
 * (TOOL_NO_HOTKEY in the slot table); giving one a hotkey means a new
 * array at the record's end and slots numbered on from here.
 */
#define HOTKEY_SLOTS	12	/* as stored since version 10 */
/* tool_hotkey_slot() of a tool that has, and can have, no hotkey. */
#define TOOL_NO_HOTKEY	(-1)

/*
 * A key that runs a tool: enum key_code (keys.h, KEY_NONE = unbound),
 * the byte for KEY_CHAR keys (Ctrl+] is KEY_CHAR 0x1d), and enum key_mod
 * bits.
 */
struct hotkey {
	uint8_t		code;
	uint8_t		byte;
	uint8_t		mods;
};

struct settings;
/*
 * Where `tool`'s hotkey lives in settings.hotkeys[]: 0 to HOTKEY_SLOTS
 * - 1, or TOOL_NO_HOTKEY. Slots are the stored layout: never renumber
 * one.
 */
int	tool_hotkey_slot(enum tool tool);
/* `tool`'s hotkey in `settings`, or nullptr if it has none to bind. */
struct hotkey *settings_hotkey(struct settings *settings, enum tool tool);

/* Where the status line goes; peeking ones show only after a change. */
enum status_line_mode {
	STATUS_HIDDEN,
	STATUS_BOTTOM,
	STATUS_TOP,
	STATUS_PEEK_BOTTOM,
	STATUS_PEEK_TOP,
	STATUS_MODE_COUNT
};

/*
 * Replay: a bare LF as CR LF, as a Unix tty's onlcr does for `cat`.
 * Text files and some ANSI art end lines with LF alone and staircase
 * without it; but LF alone can be meant (cursor down, in art and in
 * curses output), so it's a choice, and off by default.
 */
enum replay_newlines {
	NEWLINES_AS_IS,
	NEWLINES_RAW,		/* raw files only, not ttyrec recordings */
	NEWLINES_ALL,
	NEWLINES_COUNT
};

/*
 * The profiler bar (render.h): off, on, or on only in a debug build
 * (build.h) -- the default, so a debug build shows its numbers without
 * a debug build's boot ever changing what's saved (forcing the setting
 * on at boot did: a save in a debug build carried it into normal ones,
 * devlog 025).
 */
enum profiler_bar_mode {
	PROFILER_OFF,
	PROFILER_ON,
	PROFILER_DEBUG,
	PROFILER_MODES
};

/*
 * The communication line: the native USB's CDC port ("VeeTee line"), or
 * the hardware UART on the 40-pin header (UART1: TX GPIO 4 = pin 8, RX
 * GPIO 5 = pin 10, CTS GPIO 6 = pin 31, RTS GPIO 7 = pin 26; see
 * docs/hat.md). Baud, data bits, parity, stop bits and flow control only
 * mean something on the UART: a CDC port takes whatever the host sets.
 */
enum line_port {
	LINE_USB,
	LINE_UART,
	/*
	 * A board's second UART, where it has one (the RP2350 Pi Console:
	 * UART is its 3.3 V header, this its RS-232 port). Which boards do
	 * is not this layer's to know: SET-UP is told (setup_set_ports)
	 * and offers only what exists, and the app falls back to USB for a
	 * stored value its board can't honour.
	 */
	LINE_UART2,
	LINE_PORT_COUNT
};

enum line_parity {
	PARITY_NONE,
	PARITY_EVEN,
	PARITY_ODD,
	PARITY_COUNT
};

enum line_flow {
	FLOW_NONE,
	FLOW_RTS_CTS,
	FLOW_COUNT
};

/* The classic speeds, 300 to 115200; line_baud indexes this. */
#define SETTINGS_BAUDS		10
#define SETTINGS_BAUD_DEFAULT	9	/* 115200 */
extern const uint32_t settings_bauds[SETTINGS_BAUDS];

/* How long a peeking status line stays up: 3, 5, 7 or 10 seconds. */
#define SETTINGS_PEEK_TIMES	4
extern const uint8_t settings_peek_seconds[SETTINGS_PEEK_TIMES];

/* F12 saves the screen to /screens on the card in this format. */
enum screenshot_format {
	SHOT_BMP,		/* 16-bit RGB565, opens anywhere */
	SHOT_QOI,		/* lossless, a fraction of the size */
	SHOT_COUNT
};

enum colour_scheme {
	SCHEME_XTERM,		/* light grey on black (xterm default) */
	SCHEME_GREEN,		/* P1 green phosphor */
	SCHEME_AMBER,		/* P3 amber phosphor */
	SCHEME_WHITE,		/* P4 white phosphor */
	SCHEME_PAPER,		/* black on off-white */
	SCHEME_COUNT
};

/*
 * Terminal size choices. SIZE_FULL uses every cell the font and resolution
 * give; the fixed sizes are letterboxed, and clamped if they don't fit.
 */
enum terminal_size {
	SIZE_FULL,
	SIZE_80x24,
	SIZE_80x25,
	SIZE_80x43,
	SIZE_80x50,
	SIZE_132x24,
	SIZE_132x43,
	SIZE_COUNT
};

struct settings_size {
	uint16_t	cols;		/* 0 = as many as fit */
	uint16_t	rows;
};

extern const struct settings_size settings_sizes[SIZE_COUNT];

struct settings {
	uint32_t	magic;
	uint16_t	version;
	uint16_t	size;		/* sizeof(struct settings) when sealed */
	uint8_t		resolution;	/* enum video_mode_id (video_modes.h) */
	char		font[SETTINGS_FONT_MAX];	/* built-in or "sd:name" */
	uint8_t		term_size;	/* enum terminal_size */
	uint8_t		scheme;		/* enum colour_scheme */
	/* A base16 scheme from the card's /schemes, overriding `scheme`
	 * when not empty. */
	char		scheme_file[SETTINGS_SCHEME_MAX];
	uint8_t		cursor_shape;	/* enum cursor_shape (grid.h) */
	uint8_t		cursor_blink;
	uint8_t		autowrap;	/* DECAWM */
	uint8_t		newline_mode;	/* LNM: Enter sends CR LF, LF does CR */
	uint8_t		local_echo;
	uint8_t		visual_bell;
	char		answerback[SETTINGS_ANSWERBACK_MAX];	/* ENQ reply */
	uint8_t		emulation;	/* enum term_emulation (term.h) */
	uint8_t		colour_depth;	/* enum colour_depth (term.h) */
	uint8_t		utf8;
	uint8_t		alt_screen;
	uint8_t		sixel;		/* 0 off, else bits per pixel: 8/4/2/1 */
	uint8_t		screenshot_format;	/* enum screenshot_format */
	uint8_t		printer;	/* Media Copy to /print on the card */
	uint8_t		status_line;	/* enum status_line_mode */
	uint8_t		peek_time;	/* index into settings_peek_seconds */
	uint8_t		capture;	/* host output to /capture on the card */
	struct hotkey	hotkeys[HOTKEY_SLOTS];	/* by tool_hotkey_slot */
	uint8_t		profiler_bar;	/* enum profiler_bar_mode */
	uint8_t		replay_newlines;	/* enum replay_newlines */
	uint8_t		line_port;	/* enum line_port */
	uint8_t		line_baud;	/* index into settings_bauds */
	uint8_t		line_data_bits;	/* 5 to 8 */
	uint8_t		line_parity;	/* enum line_parity */
	uint8_t		line_stop_bits;	/* 1 or 2 */
	uint8_t		line_flow;	/* enum line_flow */
	/*
	 * When `resolution` is a monitor slot (videomode.h): the size
	 * that slot held, since what a slot holds depends on the monitor.
	 * The boot defines the slot from these before reading any EDID.
	 * 0 for a fixed mode. Set them with settings_set_mode().
	 */
	uint16_t	monitor_width;
	uint16_t	monitor_height;
	uint8_t		monitor_overclock;	/* 1: the slot's timing
						   overclocks (videomode.h) */
	uint32_t	crc;
};

void	settings_defaults(struct settings *settings);
/* Fill magic/version/size and the CRC; call before saving. */
void	settings_seal(struct settings *settings);
/* True if `settings` is a sealed record of this version. */
bool	settings_valid(const struct settings *settings);
/*
 * Choose video mode `id`: `resolution`, and for a monitor slot the size
 * it holds now (monitor_width, monitor_height). The only way those
 * three should be written.
 */
void	settings_set_mode(struct settings *settings, unsigned id);
/*
 * True if `a` and `b` hold the same settings: what saving one over the
 * other would change nothing of. Text fields compare up to their NUL
 * (what follows it is leftovers of a longer, earlier value), and the
 * seal (magic, version, size, CRC) isn't a setting.
 */
bool	settings_same(const struct settings *a, const struct settings *b);
/*
 * Read `raw` (a record as flashcfg returned it, sizeof(struct settings)
 * bytes) if it's a sealed record of an older version, from
 * SETTINGS_UPGRADE_FROM on: its fields are kept and the newer ones take
 * their defaults. False if it isn't one (then use the defaults).
 */
bool	settings_upgrade(struct settings *out, const void *raw);

/*
 * The line in a few words: "USB" or "UART 9600 8N1" (plus " RTS/CTS"),
 * for SET-UP's directory and the boot banner.
 */
void	settings_line_summary(const struct settings *settings, char *out,
	    unsigned len);

const char *settings_scheme_name(unsigned scheme);
/* Default foreground/background of a scheme, as 8-bit RGB triples. */
void	settings_scheme_rgb(unsigned scheme, uint8_t fg[3], uint8_t bg[3]);

#endif /* SETTINGS_H */
