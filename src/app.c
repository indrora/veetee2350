/*
 * app.c — application glue: USB ports, terminal, SET-UP screen.
 *
 * Bytes from the host arrive on the line port (hal/usbio.h) and go into
 * the terminal emulator (lib/term: libvterm -> cell grid), which the video
 * pipeline draws. Replies (DA, DSR, ...) go back out on the line port.
 *
 * Keys come from a USB keyboard on the board's own port (lib/hal/
 * usbhost.h, lib/input/hidkbd.h), or in debug builds from a script on the
 * host through the automation HID (poll_automation). They're sent to the
 * host as the terminal's modes say (term_key_bytes), except hotkeys
 * (settings.hotkeys): Ctrl+F3 opens the Tools menu (lib/setup/menu.h),
 * F12 takes a screenshot. A tap on the BOOTSEL button opens SET-UP;
 * holding it 5 s resets every setting to factory defaults
 * (factory_reset). The Tools menu is an overlay over the live screen.
 * While SET-UP is open, keys drive the menu instead, and its own grid
 * replaces the terminal's on screen; the terminal keeps processing host
 * output underneath.
 */
#include "app.h"
#include "about.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "automation.h"
#include "automation_hid.h"
#include "board.h"
#include "box.h"
#include "build.h"
#include "button.h"
#include "capture_sd.h"
#include "card.h"
#include "coldmem.h"
#include "ddc.h"
#include "edid.h"
#include "flashcfg.h"
#include "font.h"
#include "hidkbd.h"
#include "keys.h"
#include "machine.h"
#include "render.h"
#include "menu.h"
#include "picker.h"
#include "printer_sd.h"
#include "ps2kbd.h"
#include "ps2link.h"
#include "ps2port.h"
#include "replay_sd.h"
#include "xfer_sd.h"
#include "screenshot.h"
#include "serial.h"
#include "settings.h"
#include "storage.h"
#include "setup.h"
#include "splash.h"
#include "term.h"
#include "usbhost.h"
#include "usbio.h"
#include "video.h"
#include "videomode.h"

#include "pico.h"
#include "pico/time.h"
#include "hardware/irq.h"
#include "hardware/structs/watchdog.h"

static_assert(sizeof(struct settings) <= FLASHCFG_MAX);
/* The renderer is pure and can't include video_modes.h to say so. */
static_assert(RENDER_MAX_WIDTH >= VIDEO_MAX_WIDTH &&
			  RENDER_MAX_HEIGHT >= VIDEO_MAX_HEIGHT);

#define BOOTSEL_POLL_MS 50
#define BOOTSEL_HOLD_MS 1000  /* down this long: a hold, not a tap */
#define BOOTSEL_RESET_MS 5000 /* held this long: factory reset */
#define BOOT_HEALTHY_MS 60000 /* then the crash count clears */
#define CRASHES_MAX 2		  /* in a row: boot with factory defaults */
#define VISUAL_BELL_MS 100
#define TRIAL_MS 15000		 /* to say "keep this video mode" */
#define SPLASH_MS 3000		 /* the boot splash, from first picture */
#define SPLASH_GRACE_MS 2000 /* longer, for a USB device settling */

/*
 * Main-loop stages, for the crash breadcrumb (board.h, board_stage): the
 * last one written says where the main loop was when the board died.
 * Numbered, not named, in the register; named here for the red screen.
 */
enum stage
{
	STAGE_INIT = 1,
	STAGE_VIDEO,
	STAGE_STATUS,
	STAGE_FEED_LINE,
	STAGE_REPLAY,
	STAGE_CAPTURE,
	STAGE_AUTOMATION,
	STAGE_USB_KEYBOARD,
	STAGE_BOOTSEL,
	STAGE_BELL,
	STAGE_PRINTER,
	STAGE_COUNT
};

static const char *const stage_names[STAGE_COUNT] = {
	[STAGE_INIT] = "startup",
	[STAGE_VIDEO] = "video",
	[STAGE_STATUS] = "status line",
	[STAGE_FEED_LINE] = "host input",
	[STAGE_REPLAY] = "replay",
	[STAGE_CAPTURE] = "capture",
	[STAGE_AUTOMATION] = "automation HID",
	[STAGE_USB_KEYBOARD] = "USB keyboard",
	[STAGE_BOOTSEL] = "BOOTSEL",
	[STAGE_BELL] = "bell",
	[STAGE_PRINTER] = "printer",
};

/*
 * The last boot's crash in one line, for the banner and the red screen:
 * what kind, the PC/LR if there is one (look them up with
 * arm-none-eabi-addr2line -e .pio/build/<env>/firmware.elf), the main
 * loop's stage, and any top-priority IRQ that never returned. Empty if
 * the last boot didn't crash.
 */
static void
describe_crash(char *out, size_t size)
{
	struct board_crash crash;
	unsigned stage;
	const char *kind;

	out[0] = '\0';
	if (!board_last_crash(&crash))
		return;
	switch (crash.kind)
	{
	case BOARD_CRASH_FAULT:
		kind = "HardFault";
		break;
	case BOARD_CRASH_HANG:
		kind = "hang";
		break;
	default:
		kind = "hang (no sample)";
		break;
	}
	stage = crash.crumbs & BOARD_CRUMB_STAGE;
	int len = snprintf(out, size, "%s", kind);
	if (crash.kind != BOARD_CRASH_WATCHDOG && len > 0 && (size_t)len < size)
		len += snprintf(out + len, size - (size_t)len,
						" at pc=0x%08lx lr=0x%08lx", (unsigned long)crash.pc,
						(unsigned long)crash.lr);
	if (len > 0 && (size_t)len < size)
		len += snprintf(out + len, size - (size_t)len, "; loop: %s%s%s",
						stage < STAGE_COUNT && stage_names[stage] != nullptr ? stage_names[stage] : "?",
						(crash.crumbs & BOARD_CRUMB_USB) ? "; in USB IRQ" : "",
						(crash.crumbs & BOARD_CRUMB_RENDER) ? "; in render IRQ" : "");
}

static struct render render;
static struct term term;
static struct settings settings;	/* in effect now */
static unsigned running_resolution; /* video mode chosen at boot */
static struct button bootsel;		/* tap: SET-UP; hold: factory reset */

static bool in_setup;
/* The About screen ("About", further down). `about_parked`: the showy
 * one is up and the terminal's screens are in the cold store, so nothing
 * may touch the terminal until close_about has brought them back. */
static bool in_about;
static bool about_parked;
static void close_about(void);
static struct setup setup;
static struct grid setup_grid;
/*
 * SET-UP's screen: at most 80x30, in RAM of its own. It used to be one
 * terminal screen's worth from the heap, which after a save that rebuilt
 * the terminal (new font, size, colours) could be there in total but
 * not in one piece: SET-UP then wouldn't open again until a restart
 * (devlog 028). SET-UP is the way out of bad settings, so it mustn't
 * depend on the heap: 19 KB, always there. On a bigger screen it's a
 * centred 80x30 panel, as on a VT220, and its list scrolls.
 */
#define SETUP_COLS 80
#define SETUP_ROWS 30
static struct cell setup_cells[SETUP_COLS * SETUP_ROWS];

/* Configuration Error screen: problems collected while applying. */
static char problems[512];
static size_t problems_len;
static bool in_config_error;
/*
 * A video mode on trial (see "trying a video mode" below): this boot
 * runs in it, flash still holds trial_previous, and the screen asks
 * whether to keep it until trial_until.
 */
static bool in_trial;
static uint8_t trial_previous;
static uint32_t trial_until;
/* The monitor as its EDID describes it; all zeroes if it gave none. */
static struct edid_info monitor;

/*
 * The boot splash (lib/render/splash.h): a 256x256 test card for the first
 * SPLASH_MS, drawn instead of the terminal, because some capture cards
 * lock onto a busy picture far more readily than onto a fresh boot's
 * nearly-black screen (devlog 032). The terminal runs underneath all the
 * while -- banner, host output and all -- and simply appears when the
 * splash ends, so nothing waits on it.
 */
static struct splash splash;
static bool splash_up;
static uint32_t splash_until;

static uint32_t bells_seen;
static absolute_time_t bell_until;
static bool bell_flashing;

/*
 * The communication line: the USB CDC port or the header's UART
 * (settings.line_port, applied by line_apply). Everything that talks to
 * the host goes through these two, so switching ports is one flag.
 */
static bool line_on_uart;

static size_t
line_read(char *buf, size_t cap)
{
	return line_on_uart ? serial_read((uint8_t *)buf, cap) : usbio_read(USBIO_LINE, buf, cap);
}

static void
line_write(const char *buf, size_t len)
{
	if (line_on_uart)
		serial_write((const uint8_t *)buf, len);
	else
		usbio_write(USBIO_LINE, buf, len);
}

/* Start the port the settings name, with their format; stop the other. */
static void
line_apply(void)
{
	/*
	 * LINE_UART is the board's first UART and LINE_UART2 its second
	 * (machine.h). A stored port this board doesn't have (settings
	 * from the other board's firmware) is USB: serial_begin says no.
	 */
	unsigned uart = settings.line_port == LINE_UART2 ? 1 : 0;

	if (settings.line_port != LINE_UART &&
		settings.line_port != LINE_UART2)
	{
		serial_end();
		line_on_uart = false;
		return;
	}
	struct serial_format format = {
		.baud = settings_bauds[settings.line_baud % SETTINGS_BAUDS],
		.data_bits = settings.line_data_bits,
		.parity = settings.line_parity,
		.stop_bits = settings.line_stop_bits,
		.rts_cts = settings.line_flow == FLOW_RTS_CTS,
	};
	line_on_uart = serial_begin(uart, &format);
}

/*
 * The line as a file transfer wants it (xfer_sd.h): the same two, but
 * the write says how much went. The UART's ring takes what fits and
 * no more (a 1 K YMODEM block is bigger than it), so the transfer
 * offers the rest again; USB CDC takes everything.
 */
static size_t
xfer_line_read(uint8_t *buf, size_t cap)
{
	return line_read((char *)buf, cap);
}

static size_t
xfer_line_write(const uint8_t *buf, size_t len)
{
	if (line_on_uart)
		return serial_write(buf, len);
	usbio_write(USBIO_LINE, (const char *)buf, len);
	return len;
}

/* The line as it is set up now: `paced` goes with the port and its
 * flow control, which SET-UP can change between transfers. */
static struct xfer_line
xfer_line_now(void)
{
	return (struct xfer_line){
		.read = xfer_line_read,
		.write = xfer_line_write,
		.paced = !line_on_uart || settings.line_flow == FLOW_RTS_CTS,
	};
}

static void
send_to_host(const char *bytes, size_t len, void *ctx)
{
	(void)ctx;
	/* A replayed file's queries (DA, DSR) get answers the host never
	 * asked for: drop them. And nothing of the terminal's may land in
	 * the middle of a file transfer's frames. */
	if (replay_sd_active() || xfer_sd_active())
		return;
	line_write(bytes, len);
}

static uint32_t
now_ms(void)
{
	return to_ms_since_boot(get_absolute_time());
}

/* --- Configuration Error ---------------------------------------------- */

/*
 * The screen's two kinds of news. A configuration problem: something
 * saved can't be used and its default stands in (config_problem). A
 * notice: something happened that the user should hear about once, and
 * nothing is standing in for anything (problem_note; today, a video
 * mode that failed its trial). The title and the closing words follow
 * what is on the screen.
 */
static bool problems_defaulted;	   /* a config_problem is listed */
static const char *problems_title; /* nullptr: "Configuration Error" */

static void
problem_note(const char *what, const char *why)
{
	int len = snprintf(problems + problems_len,
					   sizeof(problems) - problems_len, "  \x1b[1m%s\x1b[22m\r\n    %s\r\n",
					   what, why);

	if (len > 0 && problems_len + (size_t)len < sizeof(problems))
		problems_len += (size_t)len;
}

/* Note a problem ("/fonts/x.psf", "not a PSF2 font") for the screen. */
static void
config_problem(const char *what, const char *why)
{
	problem_note(what, why);
	problems_defaulted = true;
}

/*
 * If anything went wrong, take over the screen: white on red, a
 * double-height "Configuration Error", each problem and its reason.
 * Host output is held (not read) until a key or BOOTSEL dismisses it,
 * so nothing scribbles over the message.
 */
static void
show_config_problems(void)
{
	static const char defaulted[] =
		"\r\n  Using the defaults for these instead. Saved settings are\r\n"
		"  unchanged until you save in SET-UP.\r\n";
	static const char tail[] =
		"\r\n  \x1b[1mPress any key to continue.\x1b[22m";
	const char *title = problems_title != nullptr ? problems_title : "Configuration Error";
	char head[128];
	int len;

	if (problems_len == 0)
		return;
	/* Double height: the same line twice, top halves then bottoms. */
	len = snprintf(head, sizeof(head),
				   "\x1b[?25l\x1b[0;1;97;41m\x1b[2J\x1b[H\r\n"
				   "\x1b#3  %s\r\n\x1b#4  %s\r\n\x1b[22m\r\n",
				   title, title);
	term_feed(&term, (const uint8_t *)head, (size_t)len);
	term_feed(&term, (const uint8_t *)problems, problems_len);
	if (problems_defaulted)
		term_feed(&term, (const uint8_t *)defaulted,
				  sizeof(defaulted) - 1);
	term_feed(&term, (const uint8_t *)tail, sizeof(tail) - 1);
	problems_len = 0;
	problems_defaulted = false;
	problems_title = nullptr;
	in_config_error = true;
}

static void
dismiss_config_error(void)
{
	static const char clear[] = "\x1b[0m\x1b[2J\x1b[H\x1b[?25h";

	in_config_error = false;
	term_feed(&term, (const uint8_t *)clear, sizeof(clear) - 1);
}

/* --- trying a video mode ---------------------------------------------- */

/*
 * A monitor's EDID lists modes it promises to show. Ours are mostly not
 * on such lists (800x480, 960x540), and a monitor often shows a mode it
 * never mentioned, so SET-UP offers every mode; but one the monitor
 * didn't list is only tried, the way a PC changes resolution:
 *
 *   1. Saving in SET-UP writes everything except the new mode, and
 *      restarts with the mode in a register that lasts one restart
 *      (board_reboot_trying). Flash still says the old mode.
 *   2. This boot runs in the new mode and asks: Enter keeps it (only
 *      now is it written), any other key or TRIAL_MS of silence
 *      restarts, which is back to the old mode because nothing else
 *      was ever stored.
 *
 * So every way of it going wrong ends in the old mode with no code
 * running to get there: a black screen and no keypress, a monitor that
 * shows garbage, pulling the plug, a crash in the new mode (the
 * register isn't honoured after a watchdog reset). The price is that an
 * unconfirmed mode lasts exactly one boot.
 *
 * Which modes are tried: all the monitor didn't list, i.e. all of them
 * when it gave no EDID, except 640x480 @ 60, which every DVI and HDMI
 * sink must take and which is where a factory reset lands anyway.
 *
 * And every overclocked mode (videomode.h), listed or not, because
 * there the question is not the monitor but the chip: this one may not
 * run at 432 MHz, or may today and not on a warm afternoon. Such a
 * trial is on high alert (trial_alert below):
 *
 *   - the watchdog bites after 3 s without a feed, not 8
 *     (board_watchdog_alert), around the clock change itself and for
 *     as long as the question is up;
 *   - the chip tests itself (trial_selftest: arithmetic, RAM, flash
 *     and, where there is some, PSRAM) straight after the clock change,
 *     twice a second while the question is up, and once more before
 *     Enter is allowed to write the mode to flash.
 *
 * A failed test restarts at once; a lock-up or a HardFault ends in the
 * watchdog. Either way that is the old mode, and nobody had to see the
 * screen or find a key. A chip that passes all this and keeps the mode
 * still has the crash guard behind it: CRASHES_MAX bad boots in a row
 * run on factory defaults.
 */
#define TRIAL_SELFTEST_MS 500
#define TRIAL_COLDMEM_BYTES (64u * 1024u)

static bool trial_alert; /* this trial's mode overclocks */

/*
 * Modes that failed a trial, a bit each, for SET-UP's Resolution page.
 * Only what this boot was told (board_boot_trial_failed): the watchdog
 * registers have no room for a list, so the mark lasts until the next
 * restart. The mode can still be chosen: heat moves the line, and a
 * chip that couldn't at 40 C may at 20.
 */
static uint32_t trial_failed_modes;

/*
 * The boot after a trial that failed: say which mode, say why in words,
 * and say that nothing changed. `crash` is describe_crash's line ("": no
 * crash record), kept for the one case where it is the only clue.
 */
static void
trial_failed_notice(unsigned id, enum board_trial_end why, const char *crash)
{
	const struct video_mode *mode = video_mode(id);
	const struct video_timing *timing = video_mode_timing(id);
	/* A monitor slot is empty if the monitor didn't answer this time. */
	const char *name = mode->width != 0 ? mode->name : "That video mode";
	unsigned mhz = timing != nullptr ? timing->bit_clk_khz / 1000u : 0;
	bool overclocked = timing != nullptr &&
					   video_timing_overclocked(timing);
	char text[160];

	switch (why)
	{
	case BOARD_TRIAL_SELFTEST:
		snprintf(text, sizeof(text), "The chip failed its self-test "
									 "at %u MHz: it can't hold this clock.",
				 mhz);
		break;
	case BOARD_TRIAL_UNSAVED:
		snprintf(text, sizeof(text), "The mode worked, but saving it "
									 "failed: flash would not take it.");
		break;
	default:
		if (overclocked)
			snprintf(text, sizeof(text), "The chip stopped at "
										 "%u MHz: it can't hold this clock.",
					 mhz);
		else
			snprintf(text, sizeof(text), "The board stopped "
										 "while trying it.");
		break;
	}
	problem_note(name, text);
	snprintf(text, sizeof(text), "Still in %s, as before.",
			 video_mode(running_resolution)->name);
	problem_note("Nothing was saved", text);
	/*
	 * An overclock that stops needs no post-mortem; anything else
	 * does. (Debug builds always get one: where it stopped is how to
	 * tell a chip that can't from firmware that got the clock wrong.)
	 */
	if (crash[0] != '\0' && (!overclocked || VEETEE_DEBUG_BUILD))
		problem_note("Last crash", crash);
	problems_title = "Video Mode Not Kept";
	if (id < 32)
		trial_failed_modes |= 1u << id;
	if (VEETEE_DEBUG_BUILD)
		usbio_printf("[trial] failed: %s, why %d%s%s\r\n", name,
					 (int)why, crash[0] != '\0' ? "; " : "", crash);
}

static bool
trial_selftest(void)
{
	bool good = board_selftest();

	if (good && coldmem_size() > 0)
		good = coldmem_test(TRIAL_COLDMEM_BYTES, nullptr) == 0;
	if (!good && VEETEE_DEBUG_BUILD)
		usbio_printf("[trial] self-test failed\r\n");
	return good;
}
static uint32_t
trial_modes(void)
{
	uint32_t modes = 0;

	for (unsigned id = 0; id < VIDEO_MODE_COUNT; id++)
	{
		const struct video_mode *mode = video_mode(id);
		const struct video_timing *timing = video_mode_timing(id);
		/*
		 * (An empty monitor slot is never offered: no matter.) An
		 * interlaced mode is always tried: the monitor listing
		 * that size at that rate means the whole frame at once,
		 * which is not what it would be getting.
		 */
		if (id != VIDEO_MODE_640x480 && (!edid_lists_mode(&monitor,
														  mode->width, mode->height, mode->refresh_hz) ||
										 video_mode_overclocked(id) ||
										 (timing != nullptr && timing->interlaced)))
			modes |= 1u << id;
	}
	return modes;
}

/*
 * Of those, the ones the monitor's range limits rule out: a refresh
 * rate below or above what it says it takes. (Frames a second only:
 * that is what the fixed modes get wrong, 24 to 40 Hz against a
 * typical 56 to 61.) SET-UP says so; they stay on offer, because a
 * range is a promise, not a wall, and the trial costs nothing.
 */
static uint32_t
range_modes(void)
{
	uint32_t modes = 0;

	if (!monitor.has_range)
		return 0;
	for (unsigned id = 0; id < VIDEO_MODE_COUNT; id++)
	{
		unsigned refresh = video_mode(id)->refresh_hz;
		if (refresh < monitor.min_v_hz || refresh > monitor.max_v_hz)
			modes |= 1u << id;
	}
	return modes;
}

/* The question, over the whole screen; the last row counts down. */
static void
show_trial(void)
{
	char text[640];
	char why[2][72] = {"The monitor doesn't list this mode, so it is on "
					   "trial.",
					   ""};
	const struct video_timing *timing =
		video_mode_timing(running_resolution);

	if (trial_alert && timing != nullptr)
	{
		snprintf(why[0], sizeof(why[0]), "This mode overclocks the "
										 "chip (%u MHz), so it is on trial.",
				 (unsigned)(timing->bit_clk_khz / 1000u));
		snprintf(why[1], sizeof(why[1]), "If the chip can't hold "
										 "it, it goes back by itself.");
	}
	int len = snprintf(text, sizeof(text),
					   "\x1b[?25l\x1b[0;1;97;44m\x1b[2J\x1b[H\r\n"
					   "\x1b#3  New video mode\r\n"
					   "\x1b#4  New video mode\r\n\x1b[22m\r\n"
					   "  %s\r\n"
					   "  %s\r\n"
					   "  %s\r\n"
					   "\r\n"
					   "  \x1b[1mPress Enter to keep it.\x1b[22m\r\n"
					   "\r\n"
					   "  Any other key, or no key, goes back to\r\n"
					   "  %s.\r\n",
					   video_mode(running_resolution)->name, why[0], why[1],
					   video_mode(trial_previous)->name);

	term_feed(&term, (const uint8_t *)text, (size_t)len);
}

static void
end_trial(bool keep)
{
	static const char clear[] = "\x1b[0m\x1b[2J\x1b[H\x1b[?25h";

	if (VEETEE_DEBUG_BUILD)
		usbio_printf("[trial] %s %s\r\n", keep ? "kept" : "left",
					 video_mode(running_resolution)->name);
	/*
	 * One more look at the chip before the mode is made to last. From
	 * here on, leaving is a failed trial with a reason, and the next
	 * boot says so (trial_failed_notice): the user pressed Enter and
	 * is owed more than the old mode coming back without a word.
	 */
	if (keep && trial_alert && !trial_selftest())
		board_trial_fail(BOARD_TRIAL_SELFTEST);
	if (keep)
	{
		/* settings is what flash holds, but for the mode. */
		settings_seal(&settings);
		if (!flashcfg_write(&settings, sizeof(settings)))
			board_trial_fail(BOARD_TRIAL_UNSAVED);
	}
	if (!keep)
		board_reboot(); /* flash never heard of it */
	board_trial_over();
	in_trial = false;
	if (trial_alert)
	{
		trial_alert = false;
		board_watchdog_alert(false);
	}
	term_feed(&term, (const uint8_t *)clear, sizeof(clear) - 1);
	show_config_problems(); /* if any were waiting behind us */
}

static void
poll_trial(void)
{
	static uint32_t shown, tested;
	uint32_t now = now_ms();

	if (!in_trial)
		return;
	/* The splash doesn't excuse the chip. */
	if (trial_alert && now - tested >= TRIAL_SELFTEST_MS)
	{
		tested = now;
		if (!trial_selftest())
			board_trial_fail(BOARD_TRIAL_SELFTEST);
		board_watchdog_feed();
	}
	if (splash_up)
		return;
	if ((int32_t)(trial_until - now) <= 0)
		end_trial(false);
	uint32_t seconds = (trial_until - now + 999) / 1000;
	if (seconds != shown)
	{
		char text[48];
		int len = snprintf(text, sizeof(text),
						   "\x1b[14;3HGoing back in %2lu s ", (unsigned long)seconds);
		term_feed(&term, (const uint8_t *)text, (size_t)len);
		shown = seconds;
	}
}

/* --- settings --------------------------------------------------------- */

/*
 * The font `settings` asks for. A card font ("sd:name") is read from
 * /fonts; if that fails, the problem is noted, the setting reverts to
 * the default for this session, and the default font is used.
 */
static const struct font_builtin *
settings_font(void)
{
	const struct font_builtin *builtin = font_builtin_find(settings.font);
	size_t prefix = strlen(SETTINGS_CARD_PREFIX);
	char error[64], what[96];

	if (builtin != nullptr)
		return builtin;
	if (strncmp(settings.font, SETTINGS_CARD_PREFIX, prefix) == 0)
	{
		builtin = card_font(settings.font + prefix, term.font_source,
							error, sizeof(error));
		if (builtin != nullptr)
			return builtin;
		snprintf(what, sizeof(what), "Font /fonts/%.32s.psf",
				 settings.font + prefix);
		/*
		 * A build without the card driver (NDB) reading a record
		 * saved by one with it: not a problem to stop the boot
		 * for, just the default font.
		 */
		if (storage_present())
			config_problem(what, error);
	}
	else
	{
		config_problem("Font", "unknown built-in font name");
	}
	snprintf(settings.font, sizeof(settings.font), "%s",
			 font_builtins[0].name);
	return &font_builtins[0];
}

/* Colours from the scheme setting; a card scheme falls back the same way. */
static void
settings_colours(struct term_options *options)
{
	struct base16_terminal colours;
	char error[64], what[96];

	if (settings.scheme_file[0] != '\0')
	{
		if (card_scheme(settings.scheme_file, &colours, error,
						sizeof(error)))
		{
			memcpy(options->fg_rgb, colours.fg, 3);
			memcpy(options->bg_rgb, colours.bg, 3);
			memcpy(options->ansi, colours.ansi, sizeof(options->ansi));
			options->ansi_set = true;
			return;
		}
		snprintf(what, sizeof(what), "Colour scheme /schemes/%s.yaml",
				 settings.scheme_file);
		if (storage_present()) /* as for the font, above */
			config_problem(what, error);
		settings.scheme_file[0] = '\0';
		settings.scheme = SCHEME_XTERM;
	}
	settings_scheme_rgb(settings.scheme, options->fg_rgb, options->bg_rgb);
	options->ansi_set = false;
}

/* settings.h's status modes are term's, by number. */
static_assert((int)STATUS_HIDDEN == (int)TERM_STATUS_HIDDEN &&
				  (int)STATUS_BOTTOM == (int)TERM_STATUS_BOTTOM &&
				  (int)STATUS_TOP == (int)TERM_STATUS_TOP &&
				  (int)STATUS_PEEK_BOTTOM == (int)TERM_STATUS_PEEK_BOTTOM &&
				  (int)STATUS_PEEK_TOP == (int)TERM_STATUS_PEEK_TOP &&
				  (int)STATUS_MODE_COUNT == (int)TERM_STATUS_MODES,
			  "status line modes differ");

/* The status line's standing text: what's switched on or running. */
static void
show_state(void)
{
	char text[STATUS_TEXT_MAX] = "", part[STATUS_TEXT_MAX];
	size_t len = 0;

	if (replay_sd_active())
	{
		replay_sd_describe(part, sizeof(part));
		len += (size_t)snprintf(text + len, sizeof(text) - len, "%s  ",
								part);
	}
	if (xfer_sd_active())
	{
		xfer_sd_describe(part, sizeof(part));
		len += (size_t)snprintf(text + len, sizeof(text) - len, "%s  ",
								part);
	}
	if (settings.capture && len < sizeof(text))
		len += (size_t)snprintf(text + len, sizeof(text) - len,
								"Rec %s  ", capture_sd_name()[0] != '\0' ? capture_sd_name() : "on");
	if (settings.printer && len < sizeof(text))
		len += (size_t)snprintf(text + len, sizeof(text) - len,
								"Printer  ");
	if (len > sizeof(text) - 1)
		len = sizeof(text) - 1;
	while (len > 0 && text[len - 1] == ' ')
		text[--len] = '\0';
	term_status_text(&term, text);
}

/* Host bytes (and their local echo) to the screen, and to a capture. */
static void
show_bytes(const uint8_t *bytes, size_t len)
{
	term_feed(&term, bytes, len);
	capture_sd_feed(bytes, len, now_ms());
}

static size_t
line_available(void)
{
	return line_on_uart ? serial_available() : usbio_available(USBIO_LINE);
}

/*
 * Host output to the screen without tearing (devlog 031). The render
 * IRQ reads the grid a few lines ahead of the picture; output fed while
 * it does lands in the middle of a frame, the top of the screen showing
 * one moment and the rest the next. So output is fed only while the grid
 * is idle (video.h, video_in_gap): the vertical blanking interval,
 * about 1.2-1.7 ms a frame, in chunks small enough that one straddling its end
 * (the next line read) barely shows.
 *
 * The line keeps arriving meanwhile: the UART ring (8 KiB) and the CDC
 * port (whose host simply waits) hold it. When that backlog passes
 * FEED_BACKLOG -- a flood faster than the gaps can take, a `cat` of a
 * large file over USB -- output is fed mid-frame too, a pass at a time,
 * trading tearing for throughput.
 */
#define FEED_CHUNK 64
#define FEED_BACKLOG 2048
#define FEED_BUSY_MAX 256 /* bytes a pass, mid-frame */

/* Running totals for the stats build's [feed] line. */
static uint32_t feed_idle_bytes, feed_busy_bytes, feed_frames;
static uint32_t feed_passes, feed_idle_passes;

/*
 * Bring-up builds (-DVEETEE_BOOT_HELLO, env:console-bringup): one line
 * on the hardware UART, 115200 8N1, before anything else can go wrong
 * -- video, USB, the card, the settings. It is what says "the chip
 * runs our code" on a board whose USB or picture isn't proven yet.
 *
 * An exception to the rule that debug text never goes down the line
 * (it goes over the automation HID): on a new board there is nothing
 * else yet, and the UART is a bench adapter, not a host. Never in an
 * ordinary build. line_apply(), later in boot, then sets the UART up or
 * shuts it as the settings say; the wait lets the line drain first
 * (about 100 characters, 9 ms at this speed).
 */
/*
 * Reading the monitor's EDID (`monitor`, with the state above), once at
 * boot. It is shown (the boot banner, the stats log) and it decides
 * which video modes are only tried ("trying a video mode").
 * monitor_state says how the read went.
 * The raw blocks are kept for the stats log to dump, so a monitor that
 * parses oddly can become a test case (test/test_edid).
 */
static const char *monitor_state = "not read";
static uint8_t monitor_raw[2][EDID_BLOCK_SIZE];
static uint8_t monitor_raw_blocks;

static void
read_edid(void)
{
	static_assert(DDC_BLOCK_SIZE == EDID_BLOCK_SIZE);

	if (machine.ddc.i2c < 0)
	{
		monitor_state = "no DDC on this board";
		return;
	}
	if (!ddc_read_block(0, monitor_raw[0]))
	{
		monitor_state = "no answer";
		return;
	}
	monitor_raw_blocks = 1;
	switch (edid_parse_base(monitor_raw[0], &monitor))
	{
	case EDID_OK:
		break;
	case EDID_BAD_CHECKSUM:
		monitor_state = "bad checksum";
		return;
	default:
		monitor_state = "not an EDID";
		return;
	}
	monitor_state = "ok";
	/* One extension is all DDC reads (ddc.h); more are ignored. */
	if (monitor.extensions == 0)
		return;
	if (!ddc_read_block(1, monitor_raw[1]))
	{
		monitor_state = "ok, extension unread";
		return;
	}
	monitor_raw_blocks = 2;
	if (edid_parse_extension(monitor_raw[1], &monitor) != EDID_OK)
		monitor_state = "ok, extension not understood";
}

/*
 * The monitor slot the saved settings name, or -1: defined from the
 * size they hold before any EDID is read (app_init), so the monitor's
 * list is fitted around it and never moves it.
 */
static int pinned_slot = -1;

/*
 * Read the monitor's EDID, once, and make video modes for the sizes it
 * lists (videomode.h). With no EDID that leaves just the pinned slot.
 * Normally called behind the splash; a boot that is to try one of
 * those modes needs the list before it has a picture, and calls it
 * first (app_init).
 */
static void
read_monitor(void)
{
	static bool done;

	if (done)
		return;
	done = true;
	read_edid();
	video_modes_from_edid(&monitor, pinned_slot);
}

/*
 * The monitor in words, for SET-UP's Display page (setup_set_monitor):
 * who it is and the range it says it takes. What it lists is the
 * Resolution page's to show (setup_set_edid), mode by mode. Into a
 * static buffer, since SET-UP keeps the pointer.
 */
static const char *
monitor_words(void)
{
	static char words[200];
	size_t size = sizeof(words);

	if (monitor.version == 0)
	{
		snprintf(words, size, "Monitor: %s. Every mode but 640x480 "
							  "@ 60 will ask to be kept.",
				 monitor_state);
		return words;
	}
	int len = snprintf(words, size, "Monitor: %s %s (%s), EDID %u.%u",
					   monitor.vendor, monitor.name[0] != '\0' ? monitor.name : "?",
					   monitor.hdmi ? "HDMI" : "DVI", monitor.version, monitor.revision);
	/* The limits the modes made for it are held to (videomode.h). */
	if (len > 0 && (size_t)len < size)
	{
		if (monitor.has_range)
			snprintf(words + len, size - (size_t)len,
					 ".  Range: %u-%u Hz, %u-%u kHz.  Enter on "
					 "Resolution lists its modes.",
					 monitor.min_v_hz, monitor.max_v_hz,
					 monitor.min_h_khz, monitor.max_h_khz);
		else
			snprintf(words + len, size - (size_t)len,
					 ".  No range given: taken as %u Hz or more.  "
					 "Enter on Resolution lists its modes.",
					 VIDEOMODE_ASSUMED_MIN_REFRESH);
	}
	return words;
}

/*
 * The cold store (coldmem.h), for the boot banner: how much PSRAM the
 * board has. Debug builds also test some of it each time this is asked
 * (a pattern over COLDMEM_TEST_BYTES, written and read back), say how
 * that went, and log it: at boot that is the test after the video
 * mode's sysclk change, and save_work asks again after a flash write,
 * the two things that could unseat it.
 */
#define COLDMEM_TEST_BYTES (4u * 1024u * 1024u)

static void
describe_coldmem(const char *when, char *out, size_t size)
{
	size_t bytes = coldmem_size();

	if (bytes == 0)
	{
		snprintf(out, size, "PSRAM: none");
		return;
	}
	int len = snprintf(out, size, "PSRAM: %u MiB, %u KiB free",
					   (unsigned)(bytes >> 20), (unsigned)(coldmem_free() >> 10));
	if (VEETEE_DEBUG_BUILD && len > 0 && (size_t)len < size)
	{
		uint32_t micros = 0;
		size_t bad = coldmem_test(COLDMEM_TEST_BYTES, &micros);

		if (bad == SIZE_MAX)
			snprintf(out + len, size - (size_t)len,
					 "; test: couldn't allocate");
		else
			snprintf(out + len, size - (size_t)len,
					 "; test of %u MiB: %lu bad words, %lu ms",
					 (unsigned)(COLDMEM_TEST_BYTES >> 20),
					 (unsigned long)bad, (unsigned long)(micros / 1000));
		usbio_printf("[psram] %s: %s\r\n", when, out);
	}
}

/* One line on the monitor for the boot banner. */
static void
describe_monitor(char *out, size_t size)
{
	if (monitor.version == 0)
	{
		snprintf(out, size, "monitor: %s", monitor_state);
		return;
	}
	int len = snprintf(out, size, "monitor: %s %s (%s)",
					   monitor.vendor, monitor.name[0] != '\0' ? monitor.name : "?",
					   monitor.hdmi ? "HDMI" : "DVI");
	if (monitor.detailed_count > 0 && len > 0 && (size_t)len < size)
	{
		const struct edid_timing *best = &monitor.detailed[0];
		len += snprintf(out + len, size - (size_t)len,
						", prefers %ux%u @ %u", best->h_active, best->v_active,
						edid_timing_refresh(best));
	}
	if (len > 0 && (size_t)len < size)
		snprintf(out + len, size - (size_t)len, "; this mode: %s",
				 edid_lists_mode(&monitor,
								 video_mode(running_resolution)->width,
								 video_mode(running_resolution)->height,
								 video_mode(running_resolution)->refresh_hz)
					 ? "listed"
					 : "not listed");
}

static void
boot_hello(void)
{
#ifdef VEETEE_BOOT_HELLO
	static const struct serial_format format = {
		.baud = 115'200,
		.data_bits = 8,
		.parity = PARITY_NONE,
		.stop_bits = 1,
		.rts_cts = false,
	};
	char text[128];
	int len = snprintf(text, sizeof(text),
					   "\r\nVeeTee 2350 boot: %s, last reset: %s\r\n", machine.name,
					   board_reset_kind_to_string());

	(void)serial_begin(0, &format);
	serial_write((const uint8_t *)text, (size_t)len);
	busy_wait_ms(30);
#endif
}

static void
feed_line(void)
{
	char chunk[FEED_CHUNK];
	size_t busy = 0;
	bool backlog = line_available() > FEED_BACKLOG;
	static uint32_t fed_frame;

	feed_passes++;
	if (video_in_gap())
		feed_idle_passes++;

	while (video_in_gap() || (backlog && busy < FEED_BUSY_MAX))
	{
		bool idle = video_in_gap();
		size_t count = line_read(chunk, sizeof(chunk));

		if (count == 0)
			break;
		show_bytes((const uint8_t *)chunk, count);
		if (idle)
		{
			feed_idle_bytes += count;
			if (fed_frame != render.frame)
			{
				fed_frame = render.frame;
				feed_frames++;
			}
		}
		else
		{
			feed_busy_bytes += count;
			busy += count;
		}
	}
}

/* Make the terminal match `settings` (resets it if geometry changed). */
static void
apply_settings(void)
{
	const struct settings_size *size =
		&settings_sizes[settings.term_size % SIZE_COUNT];
	struct term_options options = {
		.max_rows = size->rows,
		.max_cols = size->cols,
		.cursor_shape = settings.cursor_shape,
		.cursor_blink = settings.cursor_blink,
		.autowrap = settings.autowrap,
		.newline_mode = settings.newline_mode,
	};

	options.emulation = settings.emulation;
	options.colour_depth = settings.colour_depth;
	options.utf8 = settings.utf8;
	options.alt_screen = settings.alt_screen;
	options.sixel = settings.sixel != 0;
	options.sixel_bpp = settings.sixel != 0 ? settings.sixel : 8;
	settings_colours(&options);
	memcpy(options.answerback, settings.answerback,
		   sizeof(options.answerback));
	options.status_mode = settings.status_line % STATUS_MODE_COUNT;
	options.peek_seconds = settings_peek_seconds[settings.peek_time %
												 SETTINGS_PEEK_TIMES];
	if (!term_configure(&term, settings_font(), &options))
		panic("term: cannot apply settings (memory)");
	printer_sd_enable(&term, settings.printer != 0);
	capture_sd_enable(settings.capture != 0);
	line_apply();
	show_state();
}

/* Where this boot's settings came from, for the boot banner. */
static char settings_origin[40];

static void
load_settings(void)
{
	struct settings stored;

	flashcfg_read(&stored, sizeof(stored));
	if (settings_valid(&stored))
	{
		settings = stored;
		snprintf(settings_origin, sizeof(settings_origin), "saved");
	}
	else if (settings_upgrade(&settings, &stored))
	{
		snprintf(settings_origin, sizeof(settings_origin),
				 "upgraded from v%u", stored.version);
	}
	else
	{
		settings_defaults(&settings);
		/* Say what was there, to tell "never saved" from "lost". */
		if (stored.magic == SETTINGS_MAGIC)
			snprintf(settings_origin, sizeof(settings_origin),
					 "defaults (v%u record unreadable)",
					 stored.version);
		else
			snprintf(settings_origin, sizeof(settings_origin),
					 "defaults (none saved)");
	}
	/* An upgraded record isn't written back: SET-UP's Save does that. */
}

/*
 * Most heap Sixel tiles may take: 256 KB is ~2000 8x16 cells, 85% of an
 * 80x30 screen. The pool gets less when less is free (720p grids are
 * big); see lib/term/graphics.h.
 */
#define GRAPHICS_BUDGET (256u * 1024u)

/* --- SET-UP ----------------------------------------------------------- */

/* Probe the card and put what we found in SET-UP's title row. */
static void
show_storage_status(void)
{
	struct storage_info info;
	char text[40];

	if (storage_mount() && storage_info(&info))
	{
		unsigned tenths = (unsigned)(info.bytes / 100000000u);
		snprintf(text, sizeof(text), "SD: %u.%u GB %s", tenths / 10,
				 tenths % 10, info.fat_type == 64 ? "exFAT" : info.fat_type == 32 ? "FAT32"
																				  : "FAT");
	}
	else
	{
		snprintf(text, sizeof(text), "SD: %s", storage_error());
	}
	setup_storage(&setup, text);
}

/* card_scan progress -> SET-UP's message line, redrawn at once. */
static void
scan_progress(const char *text, void *ctx)
{
	(void)ctx;
	setup_message(&setup, text);
}

/*
 * Put the terminal back on the screen. render.live goes true only now:
 * render_pause waits for the renderer's frame counter to move, and it
 * doesn't while the splash draws, so until here a pause must not wait.
 */
static void
end_splash(void)
{
	if (!splash_up)
		return;
	splash_up = false;
	video_set_scanline(render_scanline, &render);
	render.while_paused = video_poll; /* render.h: no deadlock */
	render.live = true;
}

/*
 * --- SET-UP's previews ---------------------------------------------------
 *
 * The colour scheme: SET-UP draws a sample under the Display page's
 * settings (setup_set_preview) from colours resolved here, since a card
 * scheme is a file to read.
 *
 * The font: SET-UP itself is redrawn in the font being chosen. The
 * renderer draws one grid in one font, so there is no corner of the
 * screen that could show another; and the whole menu in the candidate
 * is the better sample anyway. preview_font is that font, loaded beside
 * the terminal's own (which the terminal keeps: nothing is applied
 * until SET-UP is left). It costs the font's size in heap a second
 * time, and a card font its 64 KiB slot (card.h: two slots, and ours
 * is never the terminal's). If that can't be had, or the font is too
 * big to draw SET-UP's 64x22 in, SET-UP stays in the font it has and
 * says so.
 *
 * Both follow setup.work after every key (setup_previews), and
 * remember what they last showed so a key that changed neither costs
 * nothing: a card read is tens of milliseconds.
 */
#define SETUP_MIN_COLS 64
#define SETUP_MIN_ROWS 22

static struct font preview_font;
static bool preview_font_loaded;
static char previewed_font[SETTINGS_FONT_MAX];
static char previewed_scheme_file[SETTINGS_SCHEME_MAX];
static uint8_t previewed_scheme;
static bool scheme_previewed;

/* Give SET-UP a grid of `face`-sized cells; false if it'd be too small. */
static bool
setup_grid_in(const struct font *face)
{
	unsigned cols = video_width() / face->width;
	unsigned rows = video_height() / face->height;
	struct cell blank = grid_make_cell(font_glyph_for(face, ' '), 0xffff,
									   0, 0);

	if (cols > SETUP_COLS)
		cols = SETUP_COLS;
	if (rows > SETUP_ROWS)
		rows = SETUP_ROWS;
	if (cols < SETUP_MIN_COLS || rows < SETUP_MIN_ROWS ||
		!grid_init_in(&setup_grid, cols, rows, setup_cells, blank))
		return false;
	setup_grid.cursor_visible = false;
	setup_grid.border2 = grid_dup565(grid_rgb565(16, 40, 120));
	return true;
}

static void
preview_scheme(void)
{
	const struct settings *work = &setup.work;
	struct setup_colours colours;
	struct base16_terminal loaded;
	char error[64];

	if (scheme_previewed && previewed_scheme == work->scheme &&
		strcmp(previewed_scheme_file, work->scheme_file) == 0)
		return;
	scheme_previewed = true;
	previewed_scheme = work->scheme;
	snprintf(previewed_scheme_file, sizeof(previewed_scheme_file), "%s",
			 work->scheme_file);

	if (work->scheme_file[0] == '\0')
	{
		/* A built-in scheme is two colours over xterm's sixteen. */
		settings_scheme_rgb(work->scheme, colours.fg, colours.bg);
		memcpy(colours.ansi, term.ansi_default, sizeof(colours.ansi));
	}
	else if (card_scheme(work->scheme_file, &loaded, error,
						 sizeof(error)))
	{
		memcpy(colours.ansi, loaded.ansi, sizeof(colours.ansi));
		memcpy(colours.fg, loaded.fg, 3);
		memcpy(colours.bg, loaded.bg, 3);
	}
	else
	{
		setup_set_preview(&setup, nullptr);
		setup_message(&setup, error);
		return;
	}
	setup_set_preview(&setup, &colours);
}

static void
preview_font_face(void)
{
	const struct settings *work = &setup.work;
	size_t prefix = strlen(SETTINGS_CARD_PREFIX);
	const struct font_builtin *source = font_builtin_find(work->font);
	const struct font *face = &term.font;
	const char *trouble = nullptr;
	char error[64] = "";

	if (strcmp(previewed_font, work->font) == 0)
		return;
	snprintf(previewed_font, sizeof(previewed_font), "%s", work->font);

	/*
	 * Nothing may be drawing in the old preview font while it is
	 * freed, or while card_font reuses the slot its file was in.
	 */
	render_pause(&render);
	if (preview_font_loaded)
	{
		font_free(&preview_font);
		preview_font_loaded = false;
	}
	if (source == nullptr &&
		strncmp(work->font, SETTINGS_CARD_PREFIX, prefix) == 0)
		source = card_font(work->font + prefix, term.font_source,
						   error, sizeof(error));
	if (source == nullptr)
	{
		trouble = error[0] != '\0' ? error : "No such font.";
	}
	else if (source != term.font_source)
	{
		if (font_load_psf2(&preview_font, source->data, source->len) !=
			FONT_OK)
		{
			trouble = "No memory to preview this font.";
		}
		else
		{
			preview_font_loaded = true;
			face = &preview_font;
		}
	}
	if (!setup_grid_in(face))
	{
		/* Too big for SET-UP's 64x22: back to the terminal's. */
		if (preview_font_loaded)
		{
			font_free(&preview_font);
			preview_font_loaded = false;
		}
		trouble = "Too big to show SET-UP in: not previewed.";
		face = &term.font;
		if (!setup_grid_in(face))
		{
			/* The terminal's own font is too big as well. SET-UP
			 * opened in it all the same (enter_setup), in a grid
			 * no bigger than the terminal's: do as it did. */
			struct grid *screen = term.screen;

			(void)grid_init_in(&setup_grid,
							   screen->cols < SETUP_COLS ? screen->cols : SETUP_COLS,
							   screen->rows < SETUP_ROWS ? screen->rows : SETUP_ROWS,
							   setup_cells, grid_make_cell(term.space_glyph, 0xffff, 0, 0));
			setup_grid.cursor_visible = false;
			setup_grid.border2 = grid_dup565(grid_rgb565(16, 40,
														 120));
		}
	}
	setup_rehome(&setup, &setup_grid, face);
	render_init(&render, face, &setup_grid);
	if (trouble != nullptr)
		setup_message(&setup, trouble);
}

/* After anything that may have changed setup.work: show what it names. */
static void
setup_previews(void)
{
	preview_font_face();
	preview_scheme();
}

/* SET-UP is closing and the renderer is off its grid: drop the previews. */
static void
end_previews(void)
{
	if (preview_font_loaded)
	{
		font_free(&preview_font);
		preview_font_loaded = false;
	}
	scheme_previewed = false;
}

static void
enter_setup(void)
{
	end_splash(); /* SET-UP is never hidden behind it */
	close_about(); /* a BOOTSEL tap: the terminal's screens come back first */

	struct grid *screen = term.screen;
	struct cell blank = grid_make_cell(term.space_glyph, 0xffff, 0, 0);
	/* No bigger than the terminal's grid: that's known to fit. */
	unsigned cols = screen->cols < SETUP_COLS ? screen->cols : SETUP_COLS;
	unsigned rows = screen->rows < SETUP_ROWS ? screen->rows : SETUP_ROWS;

	if (!grid_init_in(&setup_grid, cols, rows, setup_cells, blank))
	{
		/* Can't happen (sizes are capped), but never silently. */
		term_status_message(&term, "SET-UP won't open", now_ms());
		return;
	}
	setup_grid.cursor_visible = false;
	setup_grid.border2 = grid_dup565(grid_rgb565(16, 40, 120));
	setup_begin(&setup, &settings, &setup_grid, &term.font,
				running_resolution);
	setup_set_trial_modes(&setup, trial_modes());
	setup_set_range_modes(&setup, range_modes());
	setup_set_failed_modes(&setup, trial_failed_modes);
	setup_set_ports(&setup, machine.serial[0].label,
					machine.serial[1].label);
	setup_set_monitor(&setup, monitor_words());
	setup_set_edid(&setup, monitor.version != 0 ? &monitor : nullptr);
	/*
	 * Shown first, so the card scan's progress is visible. Laid out
	 * afresh, not just swapped in (render_set_grid): SET-UP's grid can
	 * be smaller than the terminal's (80x30 at most), so it needs its
	 * own centring and row map. Swapped in alone it sat top-left, with
	 * its title row repeated down the rest of the screen.
	 */
	render_pause(&render);
	render_init(&render, &term.font, &setup_grid);
	in_setup = true;
	show_storage_status();
	struct setup_catalogue catalogue;
	(void)card_scan(&catalogue, scan_progress, nullptr);
	setup_catalogue(&setup, &catalogue);
	/* The font in use needs no preview; the scheme's sample does. */
	snprintf(previewed_font, sizeof(previewed_font), "%s", settings.font);
	scheme_previewed = false;
	setup_previews();
}

/*
 * Close SET-UP. `apply`: put its settings in effect (nothing unsaved is
 * left by then: setup_exit asks first). Otherwise it's "discard": the
 * settings stay exactly as they were, as if SET-UP never opened.
 */
static void
leave_setup(bool apply)
{
	in_setup = false;
	/*
	 * Back to the terminal's grid and its own layout in one go: drawn
	 * with SET-UP's (smaller, centred) layout, a wider terminal grid
	 * would run past the end of the scanline.
	 */
	render_pause(&render);
	render_init(&render, &term.font, term.screen);
	end_previews();
	if (apply)
	{
		settings = setup.work;
		settings_seal(&settings);
	}

	/*
	 * A new resolution means a new sysclk, VREG and DVI timing, which are
	 * only set at boot (video_init), so restart. It's saved by now: SET-UP
	 * only lets a new mode out through a save (F4, Y, or S then F3), so
	 * the restart comes back in it. Leaving never saves by itself; it
	 * used to, for a new mode, until that caught the user out.
	 */
	if (settings.resolution != running_resolution)
	{
		/* On trial: flash kept the old mode (save_work). */
		if (trial_modes() >> settings.resolution & 1u)
			board_reboot_trying(settings.resolution);
		board_reboot();
	}

	/*
	 * Paused again while settings apply: a font or size change rebuilds
	 * the terminal's grids under the renderer, and render_init resumes
	 * on whatever they become. (setup_grid's cells are its own, in
	 * setup_cells, so there's nothing of SET-UP's to free.)
	 */
	render_pause(&render);
	card_release(); /* SET-UP's lists: memory for a card font */
	apply_settings();
	render_init(&render, &term.font, term.screen);
	show_config_problems();
}

/* Carry out what SET-UP asked for (a key, or a BOOTSEL tap). */
/*
 * Write SET-UP's settings to flash. All of them but one: a video mode
 * that is to be tried first ("trying a video mode", above) is not
 * stored until the trial is confirmed, so the record keeps the mode
 * that is saved now.
 */
static char save_coldmem[96]; /* debug builds: PSRAM after the last save */

static bool
save_work(void)
{
	struct settings record = setup.work;

	if (setup_mode_on_trial(&setup))
	{
		record.resolution = settings.resolution;
		record.monitor_width = settings.monitor_width;
		record.monitor_height = settings.monitor_height;
	}
	settings_seal(&record);
	bool written = flashcfg_write(&record, sizeof(record));
	if (VEETEE_DEBUG_BUILD)
	{
		/*
		 * Did the PSRAM come through the flash write? Logged, and
		 * kept for SET-UP's message line: the log over the HID
		 * loses lines when the board has just been deaf for a
		 * flash write, and a capture of the screen does not.
		 */
		describe_coldmem("after a save", save_coldmem,
						 sizeof(save_coldmem));
	}
	return written;
}

static void
setup_act(enum setup_action action)
{
	struct settings stored;

	switch (action)
	{
	case SETUP_EXIT:
		leave_setup(true);
		break;
	case SETUP_DISCARD:
		leave_setup(false);
		break;
	case SETUP_SAVE_EXIT:
		if (!save_work())
		{
			setup_message(&setup, "Save FAILED.");
			break;
		}
		leave_setup(true);
		break;
	case SETUP_SAVE:
		if (save_work())
		{
			setup_saved(&setup);
			setup_message(&setup, VEETEE_DEBUG_BUILD ? save_coldmem : "Saved. Applied on exit.");
		}
		else
		{
			setup_message(&setup, "Save FAILED.");
		}
		break;
	case SETUP_RECALL:
		flashcfg_read(&stored, sizeof(stored));
		if (settings_valid(&stored))
		{
			setup.work = stored;
			setup_message(&setup, "Recalled saved settings.");
		}
		else
		{
			setup_message(&setup, "Nothing saved yet.");
		}
		break;
	case SETUP_DEFAULTS:
		settings_defaults(&setup.work);
		setup_message(&setup, "Factory defaults loaded (not saved).");
		break;
	case SETUP_RESET_TERMINAL:
		term_reset(&term);
		setup_message(&setup, "Terminal reset.");
		break;
	case SETUP_NONE:
		break;
	}
}

static void
setup_handle(const struct key_event *key)
{
	setup_act(setup_key(&setup, key));
	/* Still open: its font and colour scheme may have just changed
	 * (a key, Recall, Defaults), and the previews follow them. */
	if (in_setup)
		setup_previews();
}

/* --- scrollback view -------------------------------------------------- */

/*
 * Scrollback, on boards with cold memory (hw2's PSRAM; the Waveshare
 * board has none and Shift+PageUp just says so).
 *
 * Two memories, and the line between them is the rule in coldmem.h:
 * the renderer never reads PSRAM. The HISTORY is there, 3 of its 8 MiB
 * (about 3000 lines at 128 columns, 4800 at 80: scrollback.h), filled a
 * line at a time by the terminal. The VIEW is an ordinary grid in SRAM
 * the size of the screen, allocated when you first page back and freed
 * when you return, which term_scrollback_view fills from the history
 * and the renderer is pointed at exactly as it is at the alternate
 * screen (render_set_grid: same size, so the layout stands).
 *
 * The terminal carries on underneath. Bytes from the host are still
 * parsed into the live screen and lines still enter the history; the
 * view stays on the same text by moving back as many lines as arrived
 * (scroll_tick). Only a view that still has part of the live screen in
 * it needs redrawing for that, and it is, four times a second: paging
 * is for reading, and a full redraw is ~50 KB copied.
 *
 * Keys are xterm's: Shift+PageUp and Shift+PageDown a page (less one
 * line, to keep your place), and once in the view Shift+Home for the
 * oldest line and Shift+End for the newest. Any other key goes back to
 * the live screen and then does what it always does. On the alternate
 * screen (vi, less) there is no history to show and the keys go to the
 * host instead.
 */
#define SCROLLBACK_BYTES (3u * 1024u * 1024u)
#define SCROLL_REFRESH_MS 250
/*
 * How long after the renderer is pointed away from the view its memory
 * is freed. Core 1 picks the grid up once per scanline (render.h), so a
 * line already under way may still be reading it: 64 us at the slowest
 * mode. Freed under it, a recycled cell's glyph index could send the
 * glyph fetch anywhere. 50 ms is that with three orders to spare.
 */
#define SCROLL_FREE_MS 50

static struct grid scroll_grid; /* the view; cells null: none */
static bool in_scroll;
static unsigned scroll_back;   /* lines back from the live screen */
static uint32_t scroll_pushed; /* term_scrollback_pushed at draw */
static uint32_t scroll_drawn_ms;
static uint32_t scroll_closed_ms;

static void
scroll_close(void)
{
	if (!in_scroll)
		return;
	in_scroll = false;
	scroll_closed_ms = now_ms();
	/* Unless something else (SET-UP, the alternate screen) already
	 * took the renderer away. */
	if (render.grid == &scroll_grid)
		render_set_grid(&render, term.screen);
	term_status_message(&term, "Scrollback: end", scroll_closed_ms);
}

/* Fill the view `back` lines back; false if there was nothing to show. */
static bool
scroll_draw(unsigned back)
{
	uint32_t started = time_us_32();

	scroll_pushed = term_scrollback_pushed(&term);
	scroll_back = term_scrollback_view(&term, &scroll_grid, back);
	scroll_drawn_ms = now_ms();
	/*
	 * The one number there is for how slow the cold store is in
	 * practice: a screenful read out of it, and what heap is left
	 * with the view allocated. (Kept, gated: STYLE.md on measuring.)
	 */
	if (VEETEE_DEBUG_BUILD)
		usbio_printf("[scroll] %u back of %u, drawn in %lu us, "
					 "heap %lu free\r\n",
					 scroll_back,
					 term_scrollback_lines(&term),
					 (unsigned long)(time_us_32() - started),
					 (unsigned long)board_free_heap());
	return scroll_back != 0;
}

/* Where a view at `back` belongs now that more lines have arrived. */
static unsigned
scroll_anchored(unsigned back)
{
	uint32_t arrived = term_scrollback_pushed(&term) - scroll_pushed;

	return arrived > UINT32_MAX - back ? UINT32_MAX : back + arrived;
}

/* Show the screen `back` lines back, opening the view if need be. */
static void
scroll_to(unsigned back)
{
	char text[48];

	if (back == 0)
	{
		scroll_close();
		return;
	}
	if (!in_scroll)
	{
		struct grid *screen = term.screen;

		if (term_scrollback_lines(&term) == 0)
		{
			term_status_message(&term, coldmem_size() == 0 ? "No scrollback: no PSRAM" : "Scrollback: nothing yet", now_ms());
			return;
		}
		/* A view left over from another size, not yet freed. */
		if (scroll_grid.cells != nullptr &&
			(scroll_grid.cols != screen->cols ||
			 scroll_grid.rows != screen->rows))
		{
			if (now_ms() - scroll_closed_ms < SCROLL_FREE_MS)
				return;
			grid_free(&scroll_grid);
		}
		if (scroll_grid.cells == nullptr &&
			!grid_init(&scroll_grid, screen->cols, screen->rows,
					   grid_make_cell(0, 0, 0, CELL_ERASED)))
		{
			term_status_message(&term,
								"Scrollback: no memory to show it", now_ms());
			return;
		}
	}
	if (!scroll_draw(back))
	{
		scroll_close();
		return;
	}
	if (!in_scroll)
	{
		render_set_grid(&render, &scroll_grid);
		in_scroll = true;
	}
	snprintf(text, sizeof(text), "Scrollback: %u of %u lines", scroll_back,
			 term_scrollback_lines(&term));
	term_status_message(&term, text, now_ms());
}

/*
 * A key at the terminal: true if it was a scrollback key and is spent.
 * Anything else closes the view and is left for its usual handling.
 */
static bool
scroll_key(const struct key_event *key)
{
	unsigned page = term.screen->rows > 1 ? term.screen->rows - 1u : 1u;
	unsigned back = in_scroll ? scroll_anchored(scroll_back) : 0;
	bool ours = key->mods == KEY_MOD_SHIFT && !splash_up &&
				(in_scroll || term.screen == &term.primary);

	if (ours && key->code == KEY_PAGE_UP)
	{
		scroll_to(back > UINT32_MAX - page ? UINT32_MAX : back + page);
	}
	else if (ours && key->code == KEY_PAGE_DOWN)
	{
		scroll_to(back > page ? back - page : 0);
	}
	else if (ours && in_scroll && key->code == KEY_HOME)
	{
		scroll_to(UINT32_MAX);
	}
	else if (ours && in_scroll && key->code == KEY_END)
	{
		scroll_to(0);
	}
	else
	{
		scroll_close();
		return false;
	}
	return true;
}

/* From the main loop: keep an open view honest, free a closed one. */
static void
scroll_tick(void)
{
	uint32_t now = now_ms();

	if (!in_scroll)
	{
		if (scroll_grid.cells != nullptr &&
			now - scroll_closed_ms >= SCROLL_FREE_MS)
			grid_free(&scroll_grid);
		return;
	}
	/*
	 * Displaced: SET-UP or a menu opened, the host switched to the
	 * alternate screen or changed the font or width. Each of those
	 * points the renderer at a grid of its own, so that is the test,
	 * and the view (perhaps the wrong size now) is just let go.
	 */
	if (render.grid != &scroll_grid)
	{
		in_scroll = false;
		scroll_closed_ms = now;
		return;
	}
	unsigned back = scroll_anchored(scroll_back);
	if (back == scroll_back && scroll_back >= scroll_grid.rows)
		return; /* all history, and nothing has arrived */
	/*
	 * All history and still all held: the same text is `back` lines
	 * away now, and nothing on screen changes.
	 */
	if (scroll_back >= scroll_grid.rows &&
		back <= term_scrollback_lines(&term))
	{
		scroll_back = back;
		scroll_pushed = term_scrollback_pushed(&term);
		return;
	}
	/* Part live screen, or the ring has dropped lines under it. */
	if (now - scroll_drawn_ms < SCROLL_REFRESH_MS)
		return;
	if (!scroll_draw(back))
		scroll_close();
}

/* --- keyboard path ---------------------------------------------------- */

static void
forward_key(const struct key_event *key)
{
	/*
	 * A USB keyboard's key (no raw bytes: hidkbd.h): the terminal is
	 * the one that encodes it, by its modes, LNM included.
	 */
	if (key->raw_len == 0)
	{
		uint8_t bytes[KEYS_RAW_MAX];
		size_t len = term_key_bytes(&term, key, bytes, sizeof(bytes));
		term_send(&term, (const char *)bytes, len);
		if (settings.local_echo)
			show_bytes(bytes, len);
		return;
	}
	/* LNM: Enter sends CR LF. Only a bare CR is translated. */
	if (settings.newline_mode && key->code == KEY_ENTER &&
		key->raw_len == 1 && key->raw[0] == '\r')
	{
		term_send(&term, "\r\n", 2);
		if (settings.local_echo)
			show_bytes((const uint8_t *)"\r\n", 2);
		return;
	}
	term_send(&term, (const char *)key->raw, key->raw_len);
	if (settings.local_echo)
		show_bytes(key->raw, key->raw_len);
}

/*
 * F12: save the screen to the card. Success flashes the screen (or, in
 * SET-UP, names the file on the message line); failure gets the
 * Configuration Error treatment, since a silent failure would look like
 * success.
 */
static void
take_screenshot(void)
{
	char path[32], error[64];
	uint32_t start = now_ms();

	bool saved = screenshot_save(&render, settings.screenshot_format, path,
								 sizeof(path), error, sizeof(error));
	/* Debug builds say so over the HID too: the only way to know on a
	 * board with no picture (video_none.c), and handy in scripts. */
	if (VEETEE_DEBUG_BUILD)
		usbio_printf("[shot] %s %s (%lu ms)\r\n",
					 saved ? "saved" : "failed:", saved ? path : error,
					 (unsigned long)(now_ms() - start));
	if (!saved)
	{
		if (in_setup)
		{
			char text[96];
			snprintf(text, sizeof(text), "Screenshot failed: %s",
					 error);
			setup_message(&setup, text);
			return;
		}
		config_problem("Screenshot", error);
		show_config_problems();
		return;
	}
	if (in_setup)
	{
		char text[64];
		snprintf(text, sizeof(text), "Saved %s (%lu ms)", path,
				 (unsigned long)(now_ms() - start));
		setup_message(&setup, text);
	}
	else
	{
		char text[48];
		snprintf(text, sizeof(text), "Saved %s", path);
		term_status_message(&term, text, now_ms());
		if (!bell_flashing)
		{
			term.screen->reverse_video = !term.reverse_video;
			bell_flashing = true;
			bell_until = make_timeout_time_ms(VISUAL_BELL_MS);
		}
	}
}

/* --- the Tools menu and hotkeys (lib/setup/menu.h) -------------------- */

/* The Tools menu and the file picker are never open together. */
static union
{
	struct menu menu;
	struct picker picker;
} ui;
static bool in_menu, in_picker;

static void
close_menu(void)
{
	render.overlay[RENDER_OVERLAY_MENU] = nullptr;
	in_menu = false;
	in_picker = false;
	render_plan(&render); /* gone now, not next frame: screenshots */
}

static uint16_t
theme_rgb565(const uint8_t rgb[3])
{
	return grid_rgb565(rgb[0], rgb[1], rgb[2]);
}

/* --- capture and replay (capture_sd.h, replay_sd.h) ------------------- */

static void
toggle_capture(void)
{
	char text[48];

	if (settings.capture && capture_sd_name()[0] != '\0')
	{
		snprintf(text, sizeof(text), "Saved /capture/%s",
				 capture_sd_name());
		term_status_message(&term, text, now_ms());
	}
	settings.capture = !settings.capture;
	capture_sd_enable(settings.capture);
	show_state();
}

/* Capturing stopped by itself (card pulled or full): say why. */
static void
check_capture(void)
{
	char text[64];

	if (!settings.capture || capture_sd_enabled())
		return;
	settings.capture = false;
	snprintf(text, sizeof(text), "Capture stopped: %s",
			 capture_sd_error());
	term_status_message(&term, text, now_ms());
	show_state();
}

static bool
list_entry(const char *name, uint32_t size, bool is_dir,
		   const uint8_t *head, size_t head_len, void *ctx)
{
	(void)head;
	(void)head_len;
	board_watchdog_feed();
	/* Dot names are hidden, as in ls: on a card that's been in a Mac,
	 * .Trashes, .Spotlight-V100 and a "._" twin of every file. */
	if (name[0] == '.')
		return true;
	return picker_add(ctx, name, size, is_dir);
}

/*
 * --- the picker's uses (lib/setup/picker.h) ---------------------------
 *
 * There is one file picker and one way to it. Whatever wants a place
 * on the card from the user is a row of `picker_uses`: what to call
 * the thing in a message, the hint line, whether a folder is wanted
 * rather than a file (`here`, the label of the "this folder" row),
 * whether one may be made on the way (`create`, the label of that
 * row), and what to do with the answer. open_picker shows it, picker_key_pressed
 * walks the directories and hands the result to `picked`. Each use
 * remembers the folder it was last in, so Replay comes back to
 * /capture and Receive to wherever the last files went.
 *
 * To add a use: an enum value, a row, a function taking the path. Not
 * another picker, and not another copy of these two functions.
 *
 * The file manager (Tools > Files) is the row that asks for all of it:
 * Enter on a file sends it (ZMODEM or YMODEM, whichever the host
 * answers), S sends it straight (no protocol), the first row receives
 * into the folder shown, and New folder, R (rename, which is also
 * move) and Del do the housekeeping. When a transfer started from it
 * ends, it comes back (files_return).
 */
enum picker_use
{
	PICK_REPLAY,  /* a file, to play into the terminal */
	PICK_SEND,	  /* a file, to send to the host */
	PICK_RECEIVE, /* a folder, for what the host sends */
	PICK_FILES,	  /* the file manager */
	PICK_USES
};

static void start_replay(const char *path);
static void start_send(const char *path);
static void start_receive(const char *dir);
static void files_send(const char *path);
static void files_send_raw(const char *path);
static void files_receive(const char *dir);

static struct picker_use_def
{
	const char *verb;		   /* "Replay: no card" */
	struct picker_wants wants; /* what the picker shows and takes */
	void (*picked)(const char *path);	/* Enter on a file */
	void (*here)(const char *dir);		/* Enter on wants.here */
	void (*other)(const char *path);	/* wants.other on a file */
	char dir[PICKER_NAME]; /* where it opens: where it last was */
} picker_uses[PICK_USES] = {
	[PICK_REPLAY] = {
		.verb = "Replay",
		.wants = {.hint = "Enter: play / open  Del: delete  Esc: close"},
		.picked = start_replay,
		.dir = "/capture",
	},
	[PICK_SEND] = {
		.verb = "Send",
		.wants = {.hint = "Enter: send / open  Del: delete  Esc: close"},
		.picked = start_send,
		.dir = XFER_DOWNLOAD_DIR,
	},
	[PICK_RECEIVE] = {
		.verb = "Receive",
		.wants = {.hint = "Enter: choose / open  Del: delete  Esc: close",
				  .here = "Save here",
				  .create = "New folder...",
				  .folders_only = true},
		.here = start_receive,
		.dir = XFER_DOWNLOAD_DIR,
	},
	[PICK_FILES] = {
		.verb = "Files",
		.wants = {.hint = "Enter: send / open   S: send straight",
				  .hint2 = "R: rename / move   Del: delete   Esc: close",
				  .here = "Receive files here",
				  .create = "New folder...",
				  .rename = true,
				  .other = 's'},
		.picked = files_send,
		.here = files_receive,
		.other = files_send_raw,
		.dir = "/",
	},
};
static enum picker_use picker_use; /* what the open picker is for */
/* A transfer was started from the file manager: show it again after. */
static bool files_return;

/*
 * Show the picker for `use`, at `dir` or (nullptr) where that use last
 * was; the root if that isn't there.
 */
static void
open_picker(enum picker_use use, const char *dir)
{
	struct picker_use_def *def = &picker_uses[use];
	char text[64];

	if (!storage_mount())
	{
		snprintf(text, sizeof(text), "%s: %s", def->verb, storage_error());
		term_status_message(&term, text, now_ms());
		return;
	}
	if (dir == nullptr)
		dir = def->dir;
	if (!storage_exists(dir))
		dir = "/";
	/* `dir` may be def->dir itself: snprintf onto itself is undefined. */
	if (dir != def->dir)
		snprintf(def->dir, sizeof(def->dir), "%s", dir);
	picker_use = use;
	picker_begin(&ui.picker, def->dir, &def->wants);
	(void)storage_list(def->dir, 0, list_entry, &ui.picker);
	picker_show(&ui.picker, &term.font, theme_rgb565(term.options.fg_rgb),
				theme_rgb565(term.options.bg_rgb), term.screen->cols,
				term.screen->rows);
	render.overlay[RENDER_OVERLAY_MENU] = &ui.picker.overlay;
	in_picker = true;
	render_plan(&render);
}

static void
start_replay(const char *path)
{
	static const char clean[] = "\x1b[!p\x1b[H\x1b[2J";
	char error[48], text[96];

	if (!replay_sd_start(path, now_ms(), settings.replay_newlines,
						 error, sizeof(error)))
	{
		snprintf(text, sizeof(text), "Replay: %s", error);
		term_status_message(&term, text, now_ms());
		return;
	}
	/* A clean slate to play onto: soft reset, home, clear. */
	term_feed(&term, (const uint8_t *)clean, sizeof(clean) - 1);
	show_state();
}

/*
 * --- file transfer (xfer_sd.h, lib/ymodem) ----------------------------
 *
 * Tools > Send file / Receive file: ZMODEM or YMODEM between the card
 * and the host, which runs lrzsz's `rz`/`rb` or `sz file`/`sb file`;
 * whichever it runs is what is spoken (xfer_sd.c). Either order works:
 * each side keeps asking for about a minute. Both tools open the picker
 * first ("the picker's uses"): Send for the file, Receive for the
 * folder the files are to land in.
 *
 * For as long as it runs the line is the transfer's: app_poll gives
 * the terminal nothing from it, send_to_host sends nothing down it,
 * and every key is swallowed; Esc and q cancel
 * (the host is told). Progress is the status line's standing text
 * (show_state); the outcome is a status message.
 *
 * Both protocols need all eight bits: a UART set to fewer can't carry it, so
 * that is refused here rather than failing a minute later.
 */
static bool
xfer_line_ok(const char *what)
{
	char text[96];

	if (replay_sd_active())
		snprintf(text, sizeof(text), "%s: stop the replay first", what);
	else if (line_on_uart && settings.line_data_bits != 8)
		snprintf(text, sizeof(text),
				 "%s: the line must be 8 data bits (SET-UP)", what);
	else
		return true;
	term_status_message(&term, text, now_ms());
	return false;
}

/* Send `path`: by protocol, or `straight` (its bytes and no more). */
static void
send_file(const char *path, bool straight)
{
	char error[48], text[96];
	struct xfer_line with = xfer_line_now();

	if (!(straight ? xfer_sd_send_raw(&with, path, error, sizeof(error))
				   : xfer_sd_send(&with, path, now_ms(), error,
								  sizeof(error))))
	{
		snprintf(text, sizeof(text), "Send: %s", error);
		if (VEETEE_DEBUG_BUILD)
			usbio_printf("[xfer] %s\r\n", text);
		term_status_message(&term, text, now_ms());
		return;
	}
	if (VEETEE_DEBUG_BUILD)
		usbio_printf("[xfer] send started: %s%s\r\n", path,
					 straight ? " (straight)" : "");
	show_state();
}

static void
start_send(const char *path)
{
	send_file(path, false);
}

/* Receive into `dir`, the folder the picker was asked for. */
static void
start_receive(const char *dir)
{
	char error[48], text[96];
	struct xfer_line with = xfer_line_now();

	if (!xfer_sd_receive(&with, dir, now_ms(), error, sizeof(error)))
	{
		snprintf(text, sizeof(text), "Receive: %s", error);
		if (VEETEE_DEBUG_BUILD)
			usbio_printf("[xfer] %s\r\n", text);
		term_status_message(&term, text, now_ms());
		return;
	}
	if (VEETEE_DEBUG_BUILD)
		usbio_printf("[xfer] receive started: %s\r\n", dir);
	show_state();
}

/*
 * The file manager's three ways into a transfer. Tools > Send and
 * Receive ask xfer_line_ok before the picker opens; here the picker is
 * already open when the user decides, so it is asked now.
 */
static void
files_send(const char *path)
{
	if (xfer_line_ok("Send"))
		send_file(path, false);
}

static void
files_send_raw(const char *path)
{
	if (xfer_line_ok("Send"))
		send_file(path, true);
}

static void
files_receive(const char *dir)
{
	if (xfer_line_ok("Receive"))
		start_receive(dir);
}

/* A key while a transfer runs. All are the transfer's; Esc and q
 * cancel it, the rest do nothing. */
static void
xfer_key(const struct key_event *key)
{
	if (key->code == KEY_ESCAPE ||
		(key->code == KEY_CHAR && key->byte == 'q'))
		xfer_sd_cancel();
}

static void
picker_key_pressed(const struct key_event *key)
{
	char path[PICKER_TEXT];
	struct picker_use_def *def = &picker_uses[picker_use];
	void (*act)(const char *path);
	int picked = picker_key(&ui.picker, key);

	if (picked == PICKER_STAY)
		return;
	if (picked == PICKER_CLOSE)
	{
		close_menu();
		return;
	}
	if (picked == PICKER_CREATE)
	{
		/*
		 * A new folder was named (the picker only collects the
		 * name; the card is ours). Made, it is where the picker
		 * goes next, "this folder" chosen: Enter saves there. Not
		 * made (a full card, a name FAT won't have), the picker
		 * stays where it was and the status line says so.
		 */
		picker_new_path(&ui.picker, path, sizeof(path));
		if (storage_mkdir(path))
		{
			open_picker(picker_use, path);
		}
		else
		{
			char text[sizeof(path) + 32];

			snprintf(text, sizeof(text), "%s: can't create %s",
					 picker_uses[picker_use].verb, path);
			term_status_message(&term, text, now_ms());
			open_picker(picker_use, nullptr);
		}
		return;
	}
	if (picked == PICKER_DELETE)
	{
		/*
		 * The user said y to "Delete this?" (the picker asks; the
		 * card is ours). Gone or not, the folder is listed again,
		 * with the selection back where it was so that the next
		 * entry has moved up under it. A refusal (a folder with
		 * things in it, a capture running) goes on the status line.
		 */
		unsigned at = ui.picker.selected;
		bool gone;
		char text[sizeof(path) + 48];

		picker_path(&ui.picker, (int)at, path, sizeof(path));
		gone = storage_remove(path);
		if (!gone)
			snprintf(text, sizeof(text), "Can't delete %s: %s", path,
					 storage_error());
		open_picker(picker_use, nullptr);
		if (in_picker)
			picker_select(&ui.picker, at);
		if (!gone)
			term_status_message(&term, text, now_ms());
		return;
	}
	if (picked == PICKER_RENAME)
	{
		/*
		 * A new path was typed for the entry: a new name, a new
		 * folder, or both (storage_rename moves). As with delete,
		 * the folder is listed again either way; if the entry has
		 * moved out of it, it is simply no longer there.
		 */
		unsigned at = ui.picker.selected;
		char to[PICKER_TEXT], text[PICKER_TEXT + 48];
		bool moved;

		picker_path(&ui.picker, (int)at, path, sizeof(path));
		snprintf(to, sizeof(to), "%s", picker_text(&ui.picker));
		moved = storage_rename(path, to);
		if (moved)
			snprintf(text, sizeof(text), "Now %s", to);
		else
			snprintf(text, sizeof(text), "Can't rename to %s: %s", to,
					 storage_error());
		open_picker(picker_use, nullptr);
		if (in_picker)
			picker_select(&ui.picker, at);
		term_status_message(&term, text, now_ms());
		return;
	}
	if (picked == PICKER_OTHER)
	{
		/* The use's second thing to do with a file. */
		picked = (int)ui.picker.selected;
		act = def->other;
	}
	else if (picker_is_here(&ui.picker, picked))
	{
		act = def->here; /* the folder itself is the answer */
	}
	else if (picker_entry(&ui.picker, picked)->dir)
	{
		picker_path(&ui.picker, picked, path, sizeof(path));
		open_picker(picker_use, path); /* into it, or up */
		return;
	}
	else
	{
		act = def->picked;
	}
	picker_path(&ui.picker, picked, path, sizeof(path));
	close_menu();
	if (act == nullptr)
		return;
	act(path);
	/* From the file manager, and something did start: come back to
	 * it when the transfer is over (app_poll). */
	files_return = picker_use == PICK_FILES && xfer_sd_active();
}

static void
replay_sink(const uint8_t *bytes, size_t len, void *ctx)
{
	(void)ctx;
	term_feed(&term, bytes, len);
}

/*
 * --- About (lib/render/about.h, lib/term/park.c; devlog 053) -------------
 *
 * Tools > About. On a board with PSRAM it is the showy one: the splash's
 * logo turning over a plasma, four facts and the credits scrolling by,
 * drawn into a 320x240 framebuffer the terminal could never afford. It
 * can here because, for as long as it is up, the terminal's big memory
 * -- both screens' cells and the Sixel tile pool -- is parked in the
 * cold store (term_park) and the heap is the picture's. Everything it
 * shows is then in SRAM: the framebuffer, a copy of the logo out of
 * flash, a small font of its own. Nothing the scanline reads is in
 * PSRAM or flash (STYLE.md section 6); the PSRAM only holds what is NOT
 * being looked at, which is what it is for.
 *
 * Opening, in order, and why that order:
 *
 *	render_pause		the renderer lets go of the grids
 *	term_park		cells and pool: SRAM -> PSRAM, SRAM freed
 *	about_open		framebuffer, logo, mask: malloc, first
 *				picture drawn whole
 *	video_set_scanline	about_scanline takes the screen
 *
 * The screen is the border colour between the first and the last (the
 * time is in the debug log). Closing is the same backwards, with a wait
 * of a few lines after the scanline is swapped back so the one that may
 * still be reading the framebuffer has finished before it is freed.
 * render.live is false in between, as during the boot splash and for
 * the same reason: render_pause waits for the renderer's frame counter,
 * which stands still while another callback draws.
 *
 * The line while it is up: the terminal is not fed (app_poll), because
 * it has no screens to write on. Nothing is lost by that. Over USB the
 * host just waits, as it does behind SET-UP's card scan; over the UART
 * with RTS/CTS the receive ring fills and RTS stops the host. Over the
 * UART with no flow control nothing can stop the host, so About gives
 * way instead: once FEED_BACKLOG bytes are waiting (a quarter of the
 * ring) it closes itself and the terminal takes them. So a quiet line
 * may be watched for as long as you like and a busy one wins.
 *
 * Any key closes it; the key goes no further. So does a BOOTSEL tap, on
 * its way to SET-UP (enter_setup).
 *
 * Without PSRAM (the Waveshare board), or if any of the memory can't be
 * had, About is a box over the screen with the same four facts, like
 * the Tools menu's: the terminal carries on underneath and nothing is
 * parked.
 */
#define ABOUT_FONT "fmtowns-8x16" /* 40 columns of the framebuffer */
#define ABOUT_BOX_COLS 40
#define ABOUT_BOX_ROWS (ABOUT_FACTS + 4) /* border, facts, gap, hint, border */
/*
 * After the scanline callback is swapped back, how long before the
 * framebuffer is freed: the callback changes between lines (video.h),
 * and a line is 64 us at the slowest mode. Three of them.
 */
#define ABOUT_SETTLE_US 200

static struct about about;
static struct term_park about_park;
static const struct term_cold about_cold = {coldmem_alloc, coldmem_release};
static struct font about_font;
static bool about_font_loaded;
static char about_facts[ABOUT_FACTS][ABOUT_FACT_MAX];
static struct cell about_box_cells[ABOUT_BOX_COLS * ABOUT_BOX_ROWS];
static struct render_overlay about_box;
/* For the debug log's account of how it went. */
static uint32_t about_opened_ms;
static uint32_t about_starved;

/*
 * The credits: who wrote what this is built from. One line; it scrolls.
 * Names as each project gives them (the vendored LICENSE files, and
 * tools/fonts.toml for the fonts).
 */
static const char about_credits[] =
	"VeeTee 2350 by indrora *** "
	"Built with libvterm, PicoDVI, Pico-PIO-USB, arduino-pico, TinyUSB, SdFat, and fonts from The Ultimate Oldschool PC Font Pack, Not Jam Mono, Arbata Compact. *** "
	"This software is open source (MIT + others)";

/* The plain About: a box over the terminal, which carries on under it. */
static void
about_show_box(void)
{
	struct grid *screen = term.screen;
	const struct box box = {
		.font = &term.font,
		.cells = about_box_cells,
		.stride = ABOUT_BOX_COLS,
		.cols = ABOUT_BOX_COLS,
		.rows = ABOUT_BOX_ROWS,
		.fg = theme_rgb565(term.options.fg_rgb),
		.bg = theme_rgb565(term.options.bg_rgb),
	};

	box_frame(&box, "About");
	for (unsigned line = 0; line < ABOUT_FACTS; line++)
		(void)box_text(&box, 1 + line, 2, ABOUT_BOX_COLS - 1,
					   about_facts[line], false);
	(void)box_text(&box, ABOUT_BOX_ROWS - 2, 2, ABOUT_BOX_COLS - 1,
				   "Any key closes", false);
	about_box = (struct render_overlay){
		.row = (uint8_t)(screen->rows > ABOUT_BOX_ROWS ? (screen->rows - ABOUT_BOX_ROWS) / 2 : 0),
		.rows = ABOUT_BOX_ROWS,
		.col = (uint16_t)(screen->cols > ABOUT_BOX_COLS ? (screen->cols - ABOUT_BOX_COLS) / 2 : 0),
		.cols = ABOUT_BOX_COLS,
		.cells = about_box_cells,
	};
	render.overlay[RENDER_OVERLAY_MENU] = &about_box;
	render_plan(&render);
}

/*
 * Give the terminal its screens back and the renderer the terminal.
 * The renderer is paused and About's own memory already freed. A
 * failure here cannot be shrugged off -- there is no screen to say so
 * on -- and cannot happen unless something allocated behind our back
 * (park.c says why), so it is a panic, with a name.
 */
static void
about_restore(void)
{
	if (about_font_loaded)
	{
		font_free(&about_font);
		about_font_loaded = false;
	}
	if (!term_unpark(&term, &about_park, &about_cold))
		panic("About: no memory to bring the screens back");
	render_init(&render, &term.font, term.screen);
}

static void
open_about(void)
{
	const struct font_builtin *builtin = font_builtin_find(ABOUT_FONT);
	const struct font *face = &term.font;
	const struct about_text text = {
		.facts = {about_facts[0], about_facts[1], about_facts[2],
				  about_facts[3]},
		.credits = about_credits,
	};
	const char *why = nullptr;
	struct video_stats stats;

	if (in_about)
		return;
	end_splash();
	scroll_close();
	snprintf(about_facts[0], ABOUT_FACT_MAX, "VeeTee 2350 by @indrora");
	snprintf(about_facts[1], ABOUT_FACT_MAX, "%s", VEETEE_REPO);
	snprintf(about_facts[2], ABOUT_FACT_MAX, "%s build %s",
			 VEETEE_BUILD_KIND, build_id);
	//snprintf(about_facts[2], ABOUT_FACT_MAX, "%s", machine.name);
	snprintf(about_facts[3], ABOUT_FACT_MAX, " built %s", __DATE__ " " __TIME__);
	in_about = true;
	if (coldmem_size() == 0)
	{
		about_show_box();
		return;
	}

	uint32_t started = time_us_32();
	size_t heap_before = board_free_heap();

	/* The text renderer's own cost on this screen, to set About's
	 * scanline beside in the log (close_about). */
	video_get_stats(&stats);
	uint32_t text_avg = stats.avg_render_cycles;
	uint32_t text_max = stats.max_render_cycles;

	render_pause(&render);
	/* The scrollback's view, if one is waiting to be freed (scroll_tick):
	 * with the renderer paused it can go now, and its 19-49 KB with it. */
	if (scroll_grid.cells != nullptr)
		grid_free(&scroll_grid);
	if (!term_park(&term, &about_park, &about_cold))
	{
		why = "the cold store is full";
	}
	else
	{
		if (builtin != nullptr &&
			font_load_psf2(&about_font, builtin->data, builtin->len) ==
				FONT_OK)
		{
			about_font_loaded = true;
			face = &about_font;
		}
		if (!about_open(&about, video_width(), video_height(), face,
						splash_pixels, splash_background, &text, now_ms()))
			why = "no memory for the picture";
	}
	if (why != nullptr)
	{
		size_t heap_parked = board_free_heap();

		about_restore();
		about_show_box();
		if (VEETEE_DEBUG_BUILD)
			usbio_printf("[about] plain: %s (heap %lu free, %lu "
						 "parked; the picture wants %lu)\r\n",
						 why, (unsigned long)heap_before,
						 (unsigned long)heap_parked,
						 (unsigned long)about_bytes(face));
		return;
	}
	render.live = false; /* as behind the splash: see end_splash */
	video_set_scanline(about_scanline, &about);
	about_parked = true;
	about_opened_ms = now_ms();
	video_get_stats(&stats);
	about_starved = stats.starved;
	/* Two lines each, here and in close_about: usbio_printf's buffer
	 * is 160 characters and a line cut short loses its newline. */
	if (VEETEE_DEBUG_BUILD)
	{
		usbio_printf("[about] open in %lu us: parked %lu + %lu + %lu "
					 "bytes; text scanline was %lu avg %lu max\r\n",
					 (unsigned long)(time_us_32() - started),
					 (unsigned long)about_park.bytes[0],
					 (unsigned long)about_park.bytes[1],
					 (unsigned long)about_park.bytes[2],
					 (unsigned long)text_avg, (unsigned long)text_max);
		usbio_printf("[about] heap %lu free before, %lu now; PSRAM %lu "
					 "free\r\n",
					 (unsigned long)heap_before,
					 (unsigned long)board_free_heap(),
					 (unsigned long)coldmem_free());
	}
}

static void
close_about(void)
{
	struct video_stats stats;

	if (!in_about)
		return;
	in_about = false;
	if (!about_parked)
	{
		render.overlay[RENDER_OVERLAY_MENU] = nullptr;
		render_plan(&render);
		return;
	}
	about_parked = false;

	uint32_t started = time_us_32();
	uint32_t shown_ms = now_ms() - about_opened_ms;

	video_get_stats(&stats);
	/* The renderer is still paused: it draws border until render_init. */
	video_set_scanline(render_scanline, &render);
	busy_wait_us(ABOUT_SETTLE_US);
	about_close(&about);
	about_restore();
	render.live = true;
	/*
	 * How it went: pictures drawn and the rate, how many the beam
	 * caught the main loop on (a seam), what the scanline cost against
	 * the line's budget, and lines the video ring ran dry. (Kept,
	 * gated: STYLE.md on measuring.)
	 */
	if (VEETEE_DEBUG_BUILD)
	{
		usbio_printf("[about] shown %lu ms: %lu pictures (%lu.%lu a "
					 "second), %lu lapped; scanline %lu avg %lu max of %u "
					 "cycles\r\n",
					 (unsigned long)shown_ms,
					 (unsigned long)about.passes,
					 (unsigned long)(shown_ms ? about.passes * 1000u / shown_ms : 0),
					 (unsigned long)(shown_ms ? about.passes * 10000u / shown_ms % 10 : 0),
					 (unsigned long)about.lapped,
					 (unsigned long)stats.avg_render_cycles,
					 (unsigned long)stats.max_render_cycles,
					 video_line_budget());
		usbio_printf("[about] closed in %lu us; %lu lines starved; heap "
					 "%lu free\r\n",
					 (unsigned long)(time_us_32() - started),
					 (unsigned long)(stats.starved - about_starved),
					 (unsigned long)board_free_heap());
	}
}

/*
 * Main loop, while the showy About is up: draw what the beam has
 * passed, and give way to a line nothing else can hold back (above).
 */
static void
about_tick(void)
{
	if (!about_parked)
		return;
	about_draw(&about, now_ms());
	if (line_on_uart && settings.line_flow == FLOW_NONE &&
		serial_available() > FEED_BACKLOG)
	{
		close_about();
		term_status_message(&term, "About closed: the host is sending",
							now_ms());
	}
}

static void
open_menu(void)
{
	bool available[TOOL_COUNT] = {false};
	const char *state[TOOL_COUNT] = {nullptr};
	/* False in the NDB builds: the card's tools are never offered. */
	bool card = storage_present();

	available[TOOL_SETUP] = true;
	available[TOOL_SCREENSHOT] = card;
	available[TOOL_PRINT_SCREEN] = card && settings.printer;
	available[TOOL_PRINTER] = card;
	available[TOOL_CAPTURE] = card;
	available[TOOL_REPLAY] = card;
	available[TOOL_CLEAR] = true;
	available[TOOL_SOFT_RESET] = true;
	available[TOOL_HARD_RESET] = true;
	available[TOOL_SEND] = card;
	available[TOOL_RECEIVE] = card;
	/* Not over a replay: it feeds the terminal, which About parks. */
	available[TOOL_ABOUT] = !replay_sd_active();
	available[TOOL_FILES] = card;
	if (card)
	{
		state[TOOL_PRINTER] = settings.printer ? "on" : "off";
		state[TOOL_CAPTURE] = settings.capture ? "on" : "off";
	}
	state[TOOL_REPLAY] = replay_sd_active() ? "playing" : nullptr;
	menu_open(&ui.menu, &term.font, theme_rgb565(term.options.fg_rgb),
			  theme_rgb565(term.options.bg_rgb), term.screen->cols,
			  term.screen->rows, available, state, settings.hotkeys);
	render.overlay[RENDER_OVERLAY_MENU] = &ui.menu.overlay;
	in_menu = true;
	render_plan(&render);
}

/* Whether `tool` reads or writes the SD card (lib/hal/storage.h). */
static bool
tool_needs_card(enum tool tool)
{
	switch (tool)
	{
	case TOOL_SCREENSHOT:
	case TOOL_PRINT_SCREEN:
	case TOOL_PRINTER:
	case TOOL_CAPTURE:
	case TOOL_REPLAY:
	case TOOL_SEND:
	case TOOL_RECEIVE:
	case TOOL_FILES:
		return true;
	default:
		return false;
	}
}

/*
 * Run a tool, from the menu or its hotkey. Local only: none of these
 * send anything to the host. Settings changed here (the printer) last
 * for the session; SET-UP's Save makes them stick.
 *
 * In a build without the card driver (NDB, storage_present() false) the
 * menu never offers the card's tools, but their hotkeys are still in
 * the settings record: those say why nothing happened and change
 * nothing, so "printer on" can't be toggled into a state that only
 * fails later.
 */
static void
run_tool(enum tool tool)
{
	static const char clear[] = "\x1b[H\x1b[2J";
	static const char soft_reset[] = "\x1b[!p";

	if (tool_needs_card(tool) && !storage_present())
	{
		term_status_message(&term, "No card support in this build",
							now_ms());
		return;
	}
	switch (tool)
	{
	case TOOL_MENU:
		open_menu();
		break;
	case TOOL_SETUP:
		enter_setup();
		break;
	case TOOL_SCREENSHOT:
		take_screenshot();
		break;
	case TOOL_PRINT_SCREEN:
		printer_print_screen(&term);
		break;
	case TOOL_PRINTER:
		settings.printer = !settings.printer;
		printer_sd_enable(&term, settings.printer);
		show_state();
		break;
	case TOOL_CAPTURE:
		toggle_capture();
		break;
	case TOOL_REPLAY:
		if (replay_sd_active())
		{
			replay_sd_stop();
			term_status_message(&term, "Replay stopped", now_ms());
			show_state();
		}
		else
		{
			open_picker(PICK_REPLAY, nullptr);
		}
		break;
	case TOOL_SEND:
		if (xfer_line_ok("Send"))
			open_picker(PICK_SEND, nullptr);
		break;
	case TOOL_RECEIVE:
		if (xfer_line_ok("Receive"))
		{
			/*
			 * Asked where to save, starting at /download -- made
			 * if it isn't there, so that Enter straight away is
			 * the old behaviour -- or wherever the last ones went.
			 */
			if (strcmp(picker_uses[PICK_RECEIVE].dir,
					   XFER_DOWNLOAD_DIR) == 0 &&
				storage_mount())
				(void)storage_mkdir(XFER_DOWNLOAD_DIR);
			open_picker(PICK_RECEIVE, nullptr);
		}
		break;
	case TOOL_CLEAR:
		term_feed(&term, (const uint8_t *)clear, sizeof(clear) - 1);
		break;
	case TOOL_SOFT_RESET:
		term_feed(&term, (const uint8_t *)soft_reset,
				  sizeof(soft_reset) - 1);
		break;
	case TOOL_HARD_RESET:
		term_reset(&term);
		break;
	case TOOL_ABOUT:
		open_about();
		break;
	case TOOL_FILES:
		open_picker(PICK_FILES, nullptr);
		break;
	default:
		break; /* not built yet */
	}
}

/* The tool bound to `key`, or -1. */
static int
hotkey_tool(const struct key_event *key)
{
	for (unsigned tool = 0; tool < TOOL_COUNT; tool++)
	{
		const struct hotkey *hotkey =
			settings_hotkey(&settings, (enum tool)tool);

		/* nullptr: a tool with no hotkey to have. */
		if (hotkey != nullptr && hotkey_matches(hotkey, key))
			return (int)tool;
	}
	return -1;
}

static void
handle_key(const struct key_event *key)
{
	if (VEETEE_DEBUG_BUILD)
	{
		/* Where every key goes: the first thing to know when a key
		 * "does nothing" (devlog 027). */
		char name[24];
		keys_name(key->code, key->byte, key->mods, name, sizeof(name));
		usbio_printf("[key] %s -> %s\r\n", name, in_trial ? "mode trial" : in_config_error	   ? "config error"
																	   : in_about			   ? "about"
																	   : in_setup			   ? "set-up"
																	   : in_menu			   ? "menu"
																	   : in_scroll			   ? "scrollback"
																	   : in_picker			   ? "picker"
																	   : hotkey_tool(key) >= 0 ? "hotkey"
																	   : replay_sd_active()	   ? "replay"
																							   : "host");
	}
	if (in_trial)
	{
		/* Not during the splash: the question isn't on screen. */
		if (!splash_up)
			end_trial(key->code == KEY_ENTER);
	}
	else if (in_config_error)
	{
		dismiss_config_error();
	}
	else if (in_about)
	{
		close_about(); /* any key, and it goes no further */
	}
	else if (in_setup)
	{
		setup_handle(key);
	}
	else if (in_menu)
	{
		int picked = menu_key(&ui.menu, key);
		if (picked == MENU_STAY)
			return;
		close_menu(); /* before the tool: not in screenshots */
		if (picked != MENU_CLOSE)
			run_tool((enum tool)picked);
	}
	else if (in_picker)
	{
		picker_key_pressed(key);
	}
	else if (scroll_key(key))
	{
		/* Paged the scrollback; any other key has just closed it. */
	}
	else if (xfer_sd_active())
	{
		/* Before the hotkeys: no tool may run over a transfer. */
		xfer_key(key);
	}
	else
	{
		int tool = hotkey_tool(key);
		if (tool >= 0)
		{
			run_tool((enum tool)tool);
		}
		else if (replay_sd_active())
		{
			/* Keys are the replay's while it runs. */
			if (!replay_sd_key(key))
				term_status_message(&term, "Replay stopped",
									now_ms());
			show_state();
		}
		else
		{
			forward_key(key);
		}
	}
}

#if VEETEE_DEBUG_BUILD
/*
 * The automation HID (debug builds; include/automation_hid.h): a script
 * on the host typing, pressing keys and BOOTSEL. Its keys take the same
 * road as a person's (handle_key: hotkeys, menus, SET-UP, the host), and
 * its BOOTSEL joins the real one in bootsel_down().
 */
static struct automation automation;

static void
poll_automation(void)
{
	uint8_t report[AUTOMATION_REPORT_SIZE];
	struct key_event events[AUTOMATION_REPORT_SIZE];

	while (usbio_automation_read(report))
	{
		unsigned count = automation_report(&automation, report,
										   sizeof(report), now_ms(), events, AUTOMATION_REPORT_SIZE);
		for (unsigned i = 0; i < count; i++)
			handle_key(&events[i]);
	}
	unsigned count = automation_poll(&automation, now_ms(), events);
	for (unsigned i = 0; i < count; i++)
		handle_key(&events[i]);
	usbio_poll(); /* debug text queued for the host */
}
#endif

/*
 * Has a script asked us not to read the line (AUTOMATION_HOLD_LINE,
 * debug builds)? The bench's way to fill the receive buffer and watch
 * RTS stop the host. Each change is logged with the UART's error
 * counts: an overrun while held means the host wasn't stopped.
 */
static bool
line_held(void)
{
#if VEETEE_DEBUG_BUILD
	static bool was_held;

	if (automation.hold_line != was_held)
	{
		struct serial_errors errors;

		was_held = automation.hold_line;
		serial_errors(&errors);
		usbio_printf("[line] %s; %u waiting; errors: %lu framing, "
					 "%lu parity, %lu overrun\r\n",
					 was_held ? "held" : "released",
					 line_on_uart ? (unsigned)serial_available() : 0u,
					 (unsigned long)errors.framing,
					 (unsigned long)errors.parity,
					 (unsigned long)errors.overrun);
	}
	return was_held;
#else
	return false;
#endif
}

/*
 * Is BOOTSEL down: the real button, or (debug builds) the automation
 * HID's. `fresh` reads the HID's reports first, but only for BOOTSEL
 * (keys in them are dropped): for factory_reset's wait, where the main
 * loop isn't running and nothing may act on a key.
 */
static bool
bootsel_down(bool fresh)
{
	bool down = board_bootsel_pressed();

#if VEETEE_DEBUG_BUILD
	uint8_t report[AUTOMATION_REPORT_SIZE];
	struct key_event dropped[AUTOMATION_REPORT_SIZE];

	while (fresh && usbio_automation_read(report))
		(void)automation_report(&automation, report, sizeof(report),
								now_ms(), dropped, AUTOMATION_REPORT_SIZE);
	down = down || automation.bootsel;
#else
	(void)fresh;
#endif
	return down;
}

/* --- the USB keyboard (lib/hal/usbhost.h, lib/input/hidkbd.h) -------- */

static struct hidkbd usb_keyboard;

/* A report (from usbhost_poll): its new keys, as from the CDC port. */
static void
usb_keyboard_report(const uint8_t *report, size_t len, void *ctx)
{
	struct key_event events[HIDKBD_KEYS];
	uint8_t leds = hidkbd_leds(&usb_keyboard);

	(void)ctx;
	if (VEETEE_DEBUG_BUILD)
	{
		usbio_printf("[hid] keyboard");
		for (size_t i = 0; i < len; i++)
			usbio_printf(" %02x", report[i]);
		usbio_printf("\r\n");
	}
	unsigned count = hidkbd_report(&usb_keyboard, report, len, now_ms(),
								   events, HIDKBD_KEYS);
	for (unsigned i = 0; i < count; i++)
		handle_key(&events[i]);
	if (hidkbd_leds(&usb_keyboard) != leds)
		usbhost_set_leds(hidkbd_leds(&usb_keyboard));
}

static void
usb_keyboard_event(const char *text, void *ctx)
{
	(void)ctx;
	if (VEETEE_DEBUG_BUILD)
		usbio_printf("[usb] %s (%s)\r\n", text, usbhost_refresh());
	/*
	 * A keyboard came or went: no key is down any more, whatever the
	 * last report said. A keyboard that goes away with a key held (or
	 * is dropped as a ghost, usbhost.c) never sends the release, and
	 * the key would auto-repeat for ever. An empty report says "all
	 * up" to hidkbd; releases make no events.
	 */
	static const uint8_t all_up[8];
	struct key_event unused[HIDKBD_KEYS];
	(void)hidkbd_report(&usb_keyboard, all_up, sizeof(all_up), now_ms(),
						unused, HIDKBD_KEYS);
	term_status_message(&term, text, now_ms());
}

static void
poll_usb_keyboard(void)
{
	struct key_event key;

	usbhost_poll();
	if (hidkbd_poll(&usb_keyboard, now_ms(), &key))
		handle_key(&key);
}

/* --- the PS/2 socket (lib/hal/ps2port.h, lib/input/ps2kbd.h) --------- */

/*
 * The board's own PS/2 keyboard port, where there is one (machine.ps2;
 * devlog 050). Bytes from the PIO receiver become boot reports
 * (ps2kbd), and those become keys in a hidkbd of this port's own: a
 * report is "everything that is down", so two keyboards sharing one
 * hidkbd would each release the other's keys. The cost is that each
 * keyboard has its own Caps/Num/Scroll Lock state -- as two keyboards
 * on a PC don't, but nobody types on both at once.
 *
 * Whether a keyboard is there at all is ps2link's to say (devlog 051):
 * it has us send Echo when the port has been quiet for a second, and
 * turns the answers, their absence, and a new keyboard's power-up byte
 * into "attached" and "removed". Either way no key is down any more:
 * one pulled out with a key held never sends the release, and would
 * auto-repeat for ever. It also sends this hidkbd's lock lights to the
 * keyboard whenever they differ from what it shows (devlog 052).
 */
static struct ps2port ps2_port;
static struct ps2kbd ps2_decoder;
static struct ps2link ps2_link;
static struct hidkbd ps2_keyboard;

static void
ps2_keyboard_init(void)
{
	ps2port_init(&ps2_port);
	ps2kbd_init(&ps2_decoder);
	ps2link_init(&ps2_link, now_ms());
	hidkbd_init(&ps2_keyboard);
	/* False on a board with no socket: then every poll finds nothing. */
	(void)ps2port_start_own(&ps2_port);
}

/*
 * A keyboard came or went. The decoder starts over (a prefix byte of
 * the old keyboard's must not colour the new one's first key) and an
 * empty report says "all up" to hidkbd, which keeps its lock states;
 * releases make no events.
 */
static void
ps2_keyboard_event(enum ps2link_event event)
{
	static const uint8_t all_up[PS2KBD_REPORT];
	struct key_event unused[HIDKBD_KEYS];
	const char *text;

	if (event == PS2LINK_NOTHING)
		return;
	text = event == PS2LINK_ATTACHED ? "PS/2 keyboard attached" : "PS/2 keyboard removed";
	ps2kbd_init(&ps2_decoder);
	(void)hidkbd_report(&ps2_keyboard, all_up, sizeof(all_up), now_ms(),
						unused, HIDKBD_KEYS);
	if (VEETEE_DEBUG_BUILD)
	{
		char state[128];
		usbio_printf("[ps2] %s (%s)\r\n", text,
					 ps2port_describe(&ps2_port, state, sizeof(state)));
	}
	term_status_message(&term, text, now_ms());
}

static void
poll_ps2_keyboard(void)
{
	struct key_event events[HIDKBD_KEYS];
	struct key_event key;
	uint8_t byte, report[PS2KBD_REPORT];
	bool send;

	if (!ps2port_running(&ps2_port))
		return;
	while (ps2port_read(&ps2_port, &byte))
	{
		/* Not the Echo answers: one a second, for ever. */
		if (VEETEE_DEBUG_BUILD && byte != PS2LINK_ECHO)
			usbio_printf("[ps2] %02x\r\n", byte);
		ps2_keyboard_event(ps2link_byte(&ps2_link, byte, now_ms()));
		if (!ps2kbd_byte(&ps2_decoder, byte, report))
			continue;
		unsigned count = hidkbd_report(&ps2_keyboard, report,
									   sizeof(report), now_ms(), events, HIDKBD_KEYS);
		for (unsigned i = 0; i < count; i++)
			handle_key(&events[i]);
	}
	if (hidkbd_poll(&ps2_keyboard, now_ms(), &key))
		handle_key(&key);
	/*
	 * After the bytes, so an answer already in the FIFO is seen first,
	 * and so that a lock key in them has changed the lights wanted.
	 */
	ps2link_set_leds(&ps2_link, hidkbd_leds(&ps2_keyboard));
	ps2_keyboard_event(ps2link_tick(&ps2_link, now_ms(), &send, &byte));
	if (!send)
		return;
	if (!ps2port_send(&ps2_port, byte))
	{
		/* The keyboard is talking: ask again next time round. */
		ps2link_unsent(&ps2_link);
		return;
	}
	if (VEETEE_DEBUG_BUILD && byte != PS2LINK_ECHO)
		usbio_printf("[ps2] -> %02x\r\n", byte);
}

/*
 * BOOTSEL held for BOOTSEL_RESET_MS: every setting back to factory
 * defaults, saved, and a restart into them. The way out of a setting
 * you can't undo without a keyboard, or a video mode the monitor can't
 * show (it works blind). "Every setting" is the whole settings record:
 * mode, font, colours, hotkeys, lights, printer, capture. Files on the
 * SD card aren't touched, and the restart is a deliberate one, so it
 * doesn't count towards the crash fallback (board_boot_begin).
 */
static void
factory_reset(void)
{
	struct settings defaults;

	settings_defaults(&defaults);
	settings_seal(&defaults);
	bool saved = flashcfg_write(&defaults, sizeof(defaults));
	if (in_setup)
		setup_message(&setup, saved ? "Factory defaults saved. Let go of BOOTSEL to restart." : "Factory reset FAILED to save. Let go of BOOTSEL.");
	/*
	 * Wait for the button to be let go. The bootrom reads BOOTSEL at
	 * reset, and finding it held, would come up as a USB drive instead
	 * of the VeeTee. Video carries on meanwhile (it's interrupts and
	 * core 1); only the main loop waits, so feed the watchdog.
	 */
	while (bootsel_down(true))
	{
		board_watchdog_feed();
		sleep_ms(BOOTSEL_POLL_MS);
	}
	if (saved)
		board_reboot();
}

static void
poll_bootsel(void)
{
	static absolute_time_t next_poll;
	static uint32_t shown_seconds; /* countdown on screen, 0: none */
	uint32_t left_ms;

	if (!time_reached(next_poll) || !video_flash_safe())
		return;
	next_poll = make_timeout_time_ms(BOOTSEL_POLL_MS);
	switch (button_sample(&bootsel, bootsel_down(false), now_ms(),
						  &left_ms))
	{
	case BUTTON_TAP:
		if (in_trial)
			end_trial(false); /* "any other key" */
		else if (in_config_error)
			dismiss_config_error();
		else if (in_setup)
			setup_act(setup_exit(&setup)); /* asks, if changed */
		else
			enter_setup();
		break;
	case BUTTON_HOLDING:
	{
		/*
		 * Show the countdown in SET-UP's message line, opening
		 * SET-UP for it if need be. If that fails (no memory) the
		 * reset still happens, just without a countdown.
		 */
		if (in_trial)
			end_trial(false);
		if (!in_setup)
		{
			if (in_config_error)
				dismiss_config_error();
			enter_setup();
			shown_seconds = 0;
		}
		uint32_t seconds = (left_ms + 999) / 1000;
		if (in_setup && seconds != shown_seconds)
		{
			char text[64];
			snprintf(text, sizeof(text), "Keep holding BOOTSEL: "
										 "factory reset in %lu s",
					 (unsigned long)seconds);
			setup_message(&setup, text);
			shown_seconds = seconds;
		}
		break;
	}
	case BUTTON_CANCELLED:
		if (in_setup)
			setup_message(&setup, "Factory reset cancelled.");
		shown_seconds = 0;
		break;
	case BUTTON_FIRED:
		factory_reset();
		shown_seconds = 0; /* only if the save failed */
		break;
	case BUTTON_NONE:
		break;
	}
}

/* Visual bell: invert the screen briefly on BEL. */
static void
poll_bell(void)
{
	if (term.bells != bells_seen)
	{
		bells_seen = term.bells;
		if (settings.visual_bell && !in_setup && !bell_flashing)
		{
			term.screen->reverse_video = !term.reverse_video;
			bell_flashing = true;
			bell_until = make_timeout_time_ms(VISUAL_BELL_MS);
		}
	}
	if (bell_flashing && time_reached(bell_until))
	{
		term.screen->reverse_video = term.reverse_video;
		bell_flashing = false;
	}
}

#ifdef VEETEE_SERIAL_STATS
/*
 * The monitor's EDID for the stats log: the summary every time, then
 * in turn its timings, the modes it lists and the raw blocks in hex (paste
 * them into test/test_edid to make a monitor a test case).
 */
static void
report_monitor(void)
{
	static unsigned reports;

	usbio_printf("[edid] %s: %s \"%s\" %04x, 1.%u, %u cm x %u cm, %s, "
				 "%u ext, range %s %u-%u Hz %u-%u kHz max %u MHz, tmds max %u "
				 "MHz%s\r\n",
				 monitor_state, monitor.vendor, monitor.name,
				 monitor.product, monitor.revision, monitor.width_cm,
				 monitor.height_cm, monitor.hdmi ? "HDMI" : "DVI",
				 monitor.extensions, monitor.has_range ? "yes" : "no",
				 monitor.min_v_hz, monitor.max_v_hz, monitor.min_h_khz,
				 monitor.max_h_khz, monitor.max_pixel_mhz, monitor.max_tmds_mhz,
				 monitor.truncated ? ", lists truncated" : "");
	/*
	 * The rest a piece a second, ten seconds a lap: all of it at once
	 * overflows the debug text queue (usbio.h) and arrives as none.
	 */
	unsigned step = reports++ % 10;
	if (step == 0)
	{
		for (unsigned i = 0; i < monitor.detailed_count; i++)
		{
			const struct edid_timing *timing =
				&monitor.detailed[i];
			usbio_printf("[edid] timing %u: %lu kHz, h "
						 "%u+%u+%u+%u %c, v %u+%u+%u+%u %c%s, %u Hz\r\n",
						 i, (unsigned long)timing->pixel_khz,
						 timing->h_active, timing->h_front,
						 timing->h_sync, timing->h_back,
						 timing->h_sync_positive ? '+' : '-',
						 timing->v_active, timing->v_front,
						 timing->v_sync, timing->v_back,
						 timing->v_sync_positive ? '+' : '-',
						 timing->interlaced ? " interlaced" : "",
						 edid_timing_refresh(timing));
		}
	}
	else if (step == 1)
	{
		/* width x height @ Hz / enum edid_source */
		usbio_printf("[edid] modes:");
		for (unsigned i = 0; i < monitor.mode_count; i++)
			usbio_printf(" %ux%u%s@%u/%u", monitor.modes[i].width,
						 monitor.modes[i].height,
						 monitor.modes[i].interlaced ? "i" : "",
						 monitor.modes[i].refresh_hz,
						 monitor.modes[i].source);
		usbio_printf("\r\n");
	}
	else
	{
		/* Steps 2-9: the two blocks, 32 bytes a line. */
		unsigned line = step - 2, block = line / 4;
		if (block >= monitor_raw_blocks)
			return;
		usbio_printf("[edid] raw %u.%u:", block, line % 4);
		for (unsigned i = 0; i < 32; i++)
			usbio_printf(" %02x",
						 monitor_raw[block][line % 4 * 32 + i]);
		usbio_printf("\r\n");
	}
}

/*
 * Debug builds only (-DVEETEE_SERIAL_STATS): print scanout statistics to
 * the host once a second, on the line port.
 */
static void
report_stats(void)
{
	static absolute_time_t next_report;
	struct video_stats stats;

	if (!time_reached(next_report))
		return;
	next_report = make_timeout_time_ms(1000);
	video_get_stats(&stats);
	uint32_t fault_pc, fault_lr;
	if (board_last_fault(&fault_pc, &fault_lr))
		usbio_printf("\r\n[fault] last boot: pc=0x%08lx lr=0x%08lx "
					 "r0=0x%08lx r2=0x%08lx r5=0x%08lx",
					 (unsigned long)fault_pc, (unsigned long)fault_lr,
					 (unsigned long)watchdog_hw->scratch[5],
					 (unsigned long)watchdog_hw->scratch[6],
					 (unsigned long)watchdog_hw->scratch[7]);
	usbio_printf("\r\n[mem] term cells=%p/%p sixel cells=%u",
				 (void *)term.primary.cells, (void *)term.alternate.cells,
				 term.graphics.tiles);
	usbio_printf("\r\n[stats] frames=%lu encode avg=%lu max=%lu "
				 "render avg=%lu max=%lu starved=%lu yields=%lu budget=%u\r\n",
				 (unsigned long)stats.frames, (unsigned long)stats.avg_encode_cycles,
				 (unsigned long)stats.max_encode_cycles,
				 (unsigned long)stats.avg_render_cycles,
				 (unsigned long)stats.max_render_cycles,
				 (unsigned long)stats.starved, (unsigned long)stats.yields,
				 video_line_budget());
	usbio_printf("[usb] keyboard port %s\r\n", usbhost_refresh());
	if (machine.ps2.clk >= 0)
	{
		char text[128];
		usbio_printf("[ps2] %s\r\n", ps2port_describe(&ps2_port,
													  text, sizeof(text)));
	}
	report_monitor();
	/* Host output this second: fed in the blanking gap (frames that
	 * had some), fed mid-frame because of a backlog (devlog 031). */
	static uint32_t seen_idle, seen_busy, seen_frames, seen_passes,
		seen_idle_passes;
	usbio_printf("[blank] longest pause before line %lu, %lu cycles\r\n",
				 (unsigned long)stats.gap_line, (unsigned long)stats.gap_cycles);
	usbio_printf("[feed] gap=%lu bytes in %lu frames, mid-frame=%lu bytes, "
				 "waiting=%u; loop passes=%lu, in the gap=%lu\r\n",
				 (unsigned long)(feed_idle_bytes - seen_idle),
				 (unsigned long)(feed_frames - seen_frames),
				 (unsigned long)(feed_busy_bytes - seen_busy),
				 (unsigned)line_available(),
				 (unsigned long)(feed_passes - seen_passes),
				 (unsigned long)(feed_idle_passes - seen_idle_passes));
	seen_idle = feed_idle_bytes;
	seen_busy = feed_busy_bytes;
	seen_frames = feed_frames;
	seen_passes = feed_passes;
	seen_idle_passes = feed_idle_passes;
#ifdef VEETEE_RENDER_PROFILE
	/* Overlay composition (Tools menu, user lights), per composed line. */
	/* Running totals (render.h): this second's share is the change. */
	static uint32_t seen_lines, seen_cycles, seen_loop_lines,
		seen_loop_cycles;
	uint32_t lines = render.profile_compose_lines - seen_lines;
	uint32_t cycles = render.profile_compose_cycles - seen_cycles;
	uint32_t loop_lines = render.profile_loop_lines - seen_loop_lines;
	uint32_t loop_cycles = render.profile_loop_cycles - seen_loop_cycles;
	seen_lines = render.profile_compose_lines;
	seen_cycles = render.profile_compose_cycles;
	seen_loop_lines = render.profile_loop_lines;
	seen_loop_cycles = render.profile_loop_cycles;
	usbio_printf("[profile] overlay lines=%lu compose avg=%lu cycles; "
				 "column loop avg=%lu cycles over %lu lines\r\n",
				 (unsigned long)lines, (unsigned long)(lines ? cycles / lines : 0),
				 (unsigned long)(loop_lines ? loop_cycles / loop_lines : 0),
				 (unsigned long)loop_lines);
#endif
#ifdef VEETEE_RENDER_EXPERIMENTS
	/* render.c's loop variants, average cycles a run. */
	static uint32_t seen_runs, seen_exp[8];
	uint32_t runs = render.experiment_runs - seen_runs;
	seen_runs = render.experiment_runs;
	usbio_printf("[experiments] runs=%lu", (unsigned long)runs);
	for (unsigned i = 0; i < 6; i++)
	{
		uint32_t total = render.experiment_cycles[i] - seen_exp[i];
		seen_exp[i] = render.experiment_cycles[i];
		usbio_printf(" %u:%lu", i,
					 (unsigned long)(runs ? total / runs : 0));
	}
	usbio_printf("\r\n");
#endif
}
#endif

void app_init(void)
{
	load_settings();
#if VEETEE_DEBUG_BUILD
	automation_init(&automation);
#endif
	button_init(&bootsel, BOOTSEL_HOLD_MS, BOOTSEL_RESET_MS);
	/*
	 * If the last boots ended in watchdog resets (a crash or hang, e.g.
	 * an overclocked mode this chip can't hold), run this session on
	 * factory defaults. The saved settings stay in flash untouched, so
	 * nothing is lost to a transient fault; saving from SET-UP makes the
	 * defaults stick.
	 */
	unsigned crashes = board_boot_begin();
	board_stage(STAGE_INIT);
	boot_hello();				/* bring-up builds only */
	board_hang_catcher_start(); /* debug builds: board.h */
	bool fell_back = crashes >= CRASHES_MAX;
	if (fell_back)
		settings_defaults(&settings);
	/*
	 * Asked to try a video mode for this boot only ("trying a video
	 * mode", above)? Never on the boot that fell back to defaults.
	 */
	int trying = board_boot_trial();
	/*
	 * Overclocked modes are a debug build's toy: on the chip they were
	 * tried on none held (devlog 046), so a release build has none.
	 * Settings saved by a debug build may still name one; such a mode
	 * is not offered here, and the boot goes to 640x480 @ 60 without
	 * touching what is saved.
	 */
	videomode_offer_overclock(VEETEE_DEBUG_BUILD);
	/* Interlace likewise, and only where the driver sends fields. */
	videomode_offer_interlace(VEETEE_DEBUG_BUILD && video_can_interlace());
	if (!video_mode_is_monitor(settings.resolution) &&
		!video_mode_offered(settings.resolution))
		settings_set_mode(&settings, VIDEO_MODE_640x480);
	/*
	 * A saved monitor mode: make its slot from the size saved with it.
	 * No EDID needed, so the picture doesn't wait for one, and a
	 * monitor that won't answer today still gets yesterday's mode.
	 * (settings_valid saw to it that a timing exists.)
	 */
	if (video_mode_is_monitor(settings.resolution))
	{
		if (video_mode_define(settings.resolution,
							  settings.monitor_width, settings.monitor_height,
							  settings.monitor_overclock != 0))
			pinned_slot = settings.resolution;
		else
			settings_set_mode(&settings, VIDEO_MODE_640x480);
	}
	bool try_it = !fell_back && trying >= 0 &&
				  video_mode_exists((unsigned)trying) &&
				  (video_mode_is_monitor((unsigned)trying) ||
				   video_mode_offered((unsigned)trying)) &&
				  trying != settings.resolution;
	/*
	 * A monitor mode on trial crossed the restart as a slot number
	 * only. What is in that slot is the monitor's to say, so ask it
	 * now (25 ms, on this one boot); the same EDID around the same
	 * pinned slot gives the table SET-UP chose from. If the slot comes
	 * up empty (no answer this time), there is nothing to try.
	 */
	if (try_it && video_mode_is_monitor((unsigned)trying))
	{
		read_monitor();
		try_it = video_mode((unsigned)trying)->width != 0;
	}
	if (!try_it && trying >= 0)
		board_trial_over(); /* nothing is being tried after all */
	if (try_it)
	{
		in_trial = true;
		trial_previous = settings.resolution;
		/* Size too: Enter writes `settings` as they stand. */
		settings_set_mode(&settings, (unsigned)trying);
		trial_alert = video_mode_overclocked((unsigned)trying);
	}
	running_resolution = settings.resolution;
	const struct video_mode *mode = video_mode(running_resolution);
	render_set_screen(&render, mode->width, mode->height);
	/*
	 * Video first, SD card second. Start on a built-in font, bring the
	 * picture up, and only then apply the saved settings, which may name
	 * fonts and schemes on the card (a second rebuild at boot, cheap).
	 * A missing or slow card then can't delay or interfere with the
	 * first picture, and its Configuration Error has a screen to go on.
	 */
	const struct font_builtin *boot_font = font_builtin_find(settings.font);
	if (!term_init(&term, boot_font != nullptr ? boot_font : &font_builtins[0], &render, send_to_host, nullptr))
		panic("term: cannot start (font or memory)");
	/*
	 * The first picture is the splash; render.live stays false until it
	 * ends (end_splash), since the renderer isn't drawing until then.
	 */
	splash_layout(&splash, mode->width, mode->height);
	splash_up = true;
	board_led(true); /* lit through boot: app_poll takes it over */
	/*
	 * An overclocked mode on trial: the clock change is where a chip
	 * that can't do it stops, so the short watchdog goes on first, and
	 * the first thing the chip does at its new clock is prove it can
	 * still count. The rest of start-up then has the usual 8 s (the
	 * card can be slow); the alert is back on with the question.
	 */
	if (trial_alert)
		board_watchdog_alert(true);
	video_init(running_resolution, splash_scanline, &splash);
	if (trial_alert)
	{
		if (!trial_selftest())
			board_trial_fail(BOARD_TRIAL_SELFTEST);
		board_watchdog_alert(false);
	}
	splash_until = now_ms() + SPLASH_MS;
	/* ~25 ms, behind the splash; the picture is already up. */
	read_monitor();
	/* After video_init: its TMDS buffers come off the heap first. */
	term_set_graphics_budget(&term, GRAPHICS_BUDGET, board_free_heap);
	term_set_keepalive(&term, board_watchdog_feed);
	/*
	 * The scrollback's history, from the cold store. After video_init
	 * as well: the allocator's own bookkeeping lives in the PSRAM, and
	 * that can't be touched between a sysclk change and its retime
	 * (coldmem.h). No PSRAM, no history: term_set_scrollback takes the
	 * nullptr and the terminal simply keeps nothing.
	 */
	term_set_scrollback(&term, coldmem_alloc(SCROLLBACK_BYTES),
						SCROLLBACK_BYTES);
	/*
	 * After video_init, whose DMA channels and PIO 0 it must not take.
	 * Once it runs, its frame timer is the one interrupt the renderer
	 * yields to (usbhost.h).
	 */
	hidkbd_init(&usb_keyboard);
	if (usbhost_init(usb_keyboard_report, usb_keyboard_event, nullptr))
		video_set_priority(PICO_HIGHEST_IRQ_PRIORITY + 0x40);
	/* The LEDs each keyboard gets as it attaches (Num Lock starts on). */
	usbhost_set_leds(hidkbd_leds(&usb_keyboard));
	/* After video_init as well: on the Waveshare board PIO 0 is DVI's. */
	ps2_keyboard_init();
	/*
	 * Behind the splash too: find the card now (~0.1 s with one, less
	 * without), not at the first SET-UP, screenshot or capture.
	 */
	(void)storage_mount();
	apply_settings(); /* may read the card */

	static const char banner[] =
		"\x1b[1mVeeTee 2350\x1b[0m ready. Ctrl+F3: Tools. BOOTSEL: "
		"SET-UP (hold 5 s: factory reset)\r\n";
	term_feed(&term, (const uint8_t *)banner, sizeof(banner) - 1);
	char detail[320];
	char line[32];
	settings_line_summary(&settings, line, sizeof(line));
#if VEETEE_DEBUG_BUILD
	// Debug builds show a more detailed banner with reset reason and settings

	enum board_reset_kind reset_kind = board_reset_reason();
	int len = snprintf(detail, sizeof(detail), "%s\r\n%s, %s, %ux%u, "
											   "sixel %u cells\r\nsettings: %s; line: %s; USB keyboard port: "
											   "%s\r\nlast reset: %s%s\r\n",
					   machine.name, mode->name, term.font_source->name, term.screen->cols,
					   term.screen->rows, term.graphics.tiles, settings_origin, line,
					   usbhost_describe(), board_reset_kind_to_string(reset_kind),
					   reset_kind == BOARD_RESET_BROWN_OUT ? "  (the supply dipped: a USB device plugged in?)" : "");

#else
	int len = snprintf(detail, sizeof(detail),
					  "hw: %s; video %s / %ux%u "
					  "(%d sixel tiles),\r\nConfiguration: %s\r\n",
					   machine.name, mode->name, term.screen->cols, term.screen->rows,
					   term.graphics.tiles, line);
	// If we browned-out, show a warning to the user
	switch (board_reset_reason())
	{
	case BOARD_RESET_BROWN_OUT:
		config_problem("Warning", "The supply dipped: a USB device plugged in?");
		break;
	case BOARD_RESET_WATCHDOG:
		config_problem("Warning", "The watchdog triggered a reset");
		break;
	case BOARD_RESET_UNKNOWN:
		config_problem("Warning", "The reset reason is unknown");
		break;
	default:
		term_feed(&term, (const uint8_t *)detail, (size_t)len);
	}
#endif
	if (VEETEE_DEBUG_BUILD)
	{

/* Only where there is a socket; "off" is PIO 0 having had no room. */
	if (machine.ps2.clk >= 0)
	{
		len = snprintf(detail, sizeof(detail),
					   "PS/2 keyboard port: %s\r\n",
					   ps2port_running(&ps2_port) ? "on" : "off: no PIO free");
		term_feed(&term, (const uint8_t *)detail, (size_t)len);
	}
	describe_monitor(detail, sizeof(detail));
	term_feed(&term, (const uint8_t *)detail, strlen(detail));
	term_feed(&term, (const uint8_t *)"\r\n", 2);
	describe_coldmem("boot", detail, sizeof(detail));
	term_feed(&term, (const uint8_t *)detail, strlen(detail));
	term_feed(&term, (const uint8_t *)"\r\n", 2);
		static const char debug[] = "\x1b[1mdebug build:\x1b[22m" VEETEE_DEBUG_FEATURES "\r\n";
		term_feed(&term, (const uint8_t *)debug, sizeof(debug) - 1);
	}
#ifdef VEETEE_FLASH_PROBE
	extern struct board_flash_probe video_flash_probe_result;
	const struct board_flash_probe *probe = &video_flash_probe_result;
	len = snprintf(detail, sizeof(detail), "flash probe @%lu MHz: div %u "
										   "rxdelay ok mask 0x%02x, div %u mask 0x%02x\r\n",
				   (unsigned long)(probe->sys_hz / 1000000), probe->divider,
				   probe->pass[0], probe->divider + 1, probe->pass[1]);
	term_feed(&term, (const uint8_t *)detail, (size_t)len);
#endif
	char crash[128];
	describe_crash(crash, sizeof(crash));
	if (crash[0] != '\0')
	{
		len = snprintf(detail, sizeof(detail), "\x1b[1;31mLast boot "
											   "crashed: %s\x1b[0m\r\n",
					   crash);
		term_feed(&term, (const uint8_t *)detail, (size_t)len);
		line_write(detail, (size_t)len);
	}
	enum board_trial_end trial_end;
	int trial_failed = board_boot_trial_failed(&trial_end);
	if (trial_failed >= 0)
		trial_failed_notice((unsigned)trial_failed, trial_end, crash);
	if (fell_back)
	{
		config_problem("Startup", "the last boots crashed or hung "
								  "repeatedly: running on factory defaults");
		/* The banner above is about to be cleared: say it here too. */
		if (crash[0] != '\0')
			config_problem("Last crash", crash);
	}
	if (in_trial)
	{
		/* The question first; problems wait their turn (end_trial). */
		if (trial_alert)
			board_watchdog_alert(true);
		trial_until = now_ms() + SPLASH_MS + TRIAL_MS;
		show_trial();
	}
	else
	{
		show_config_problems();
	}
}

/*
 * The profiler bar (SET-UP, render.h): once a frame, last frame's numbers
 * from hal/video's stats into the renderer. Overlay composing is only
 * timed in VEETEE_RENDER_PROFILE builds; elsewhere its share is 0 and
 * the whole average shows as rendering.
 */
static void
update_meter(void)
{
	static uint32_t last_frame, last_compose;
	struct render_meter *meter = &render.meter;
	struct video_stats stats;

	meter->on = settings.profiler_bar == PROFILER_ON ||
				(settings.profiler_bar == PROFILER_DEBUG && VEETEE_DEBUG_BUILD);
	if (!meter->on || render.frame == last_frame)
		return;
	last_frame = render.frame;
	video_get_stats(&stats);

	/* Compose cycles this frame, spread over the frame's lines. */
	uint32_t compose_total = render.profile_compose_cycles;
	uint32_t compose = (compose_total - last_compose) / render.height;
	last_compose = compose_total;
	if (compose > stats.avg_render_cycles)
		compose = stats.avg_render_cycles;

	meter->budget = (uint16_t)video_line_budget();
	meter->bar[0] = (struct render_meter_bar){
		.max = (uint16_t)stats.max_render_cycles,
		.count = 2,
		.segment = {
			{(uint16_t)compose, grid_rgb565(240, 200, 0)},
			{(uint16_t)(stats.avg_render_cycles - compose),
			 grid_rgb565(40, 200, 80)},
		},
	};
	meter->bar[1] = (struct render_meter_bar){
		.max = (uint16_t)stats.max_encode_cycles,
		.count = 1,
		.segment = {
			{(uint16_t)stats.avg_encode_cycles,
			 grid_rgb565(60, 120, 255)},
		},
	};
}

void app_poll(void)
{
	static bool boot_marked_ok;

	board_watchdog_feed();
	/*
	 * The board's light, if it has one: on through boot (app_init lit
	 * it; the splash is boot's end), then an activity light for the
	 * card (storage_sd.cpp). It was a 1 Hz heartbeat while the boards
	 * were being brought up.
	 */
	if (!splash_up)
		board_led_poll();
	board_stage(STAGE_VIDEO);
	video_poll();
	update_meter();
	/* The status line and lights, once a frame (lib/term/status.h). */
	static uint32_t status_frame;
	if (render.frame != status_frame && !about_parked)
	{
		status_frame = render.frame;
		board_stage(STAGE_STATUS);
		show_state(); /* the capture's file name appears late */
		term_status_poll(&term, now_ms(), !in_setup);
		/* The frame plan (render.h): after the lights overlay above. */
		render_plan(&render);
	}
#ifdef VEETEE_FLASH_PROBE
	static absolute_time_t next_probe_report;
	if (time_reached(next_probe_report))
	{
		extern struct board_flash_probe video_flash_probe_result;
		extern uint32_t board_boot_qmi_timing;
		const struct board_flash_probe *p = &video_flash_probe_result;
		next_probe_report = make_timeout_time_ms(1000);
		usbio_printf("[probe] %lu MHz boot_timing=0x%08lx div%u mask=0x%02x "
					 "div%u mask=0x%02x took %lu us\r\n",
					 (unsigned long)(p->sys_hz / 1000000),
					 (unsigned long)board_boot_qmi_timing, p->divider, p->pass[0],
					 p->divider + 1, p->pass[1], (unsigned long)p->probe_us);
	}
#endif
	/*
	 * The splash comes down when its time is up, unless a USB device
	 * is still being set up: then a little longer (SPLASH_GRACE_MS at
	 * most), so the terminal appears with its keyboard working. (The
	 * boot banner is written before any of this and still says what
	 * the port was at that moment: usually "no device".)
	 */
	if (splash_up && (int32_t)(now_ms() - splash_until) >= 0 &&
		(!usbhost_settling() ||
		 (int32_t)(now_ms() - splash_until) >= SPLASH_GRACE_MS))
		end_splash();
	scroll_tick();
	if (!boot_marked_ok && now_ms() > BOOT_HEALTHY_MS)
	{
		board_boot_ok();
		boot_marked_ok = true;
	}
	/* Host output waits while the Configuration Error is showing,
	 * while a replay has the screen (it stays in the USB buffers), and
	 * while About has the terminal's screens parked ("About"). */
	board_stage(STAGE_FEED_LINE);
	if (!in_config_error && !in_trial && !replay_sd_active() &&
		!line_held() && !about_parked && !xfer_sd_active())
		feed_line();
	/* A file transfer has the line instead ("file transfer"). */
	if (xfer_sd_poll(now_ms()) == XFER_FINISHED)
	{
		char outcome[STATUS_TEXT_MAX];

		xfer_sd_describe(outcome, sizeof(outcome));
		/* For the automation (tools/sendkeys.py 'wait:\[xfer\]'). */
		if (VEETEE_DEBUG_BUILD)
			usbio_printf("[xfer] %s\r\n", outcome);
		term_status_message(&term, outcome, now_ms());
		show_state();
		/* Started from the file manager: back to it, the new file
		 * (or the gap where one was) in the list. */
		if (files_return)
		{
			files_return = false;
			open_picker(PICK_FILES, nullptr);
		}
	}
	about_tick();
	poll_trial();
	/* On the UART, what a program sends the idle CDC port goes
	 * nowhere: drain it rather than let it back up into the host. */
	if (line_on_uart)
	{
		char discard[64];
		while (usbio_read(USBIO_LINE, discard, sizeof(discard)) > 0)
			;
	}

	board_stage(STAGE_REPLAY);
	if (replay_sd_active() && !in_config_error &&
		!replay_sd_poll(now_ms(), replay_sink, nullptr))
	{
		term_status_message(&term, "Replay finished", now_ms());
		show_state();
	}
	board_stage(STAGE_CAPTURE);
	capture_sd_poll(now_ms());
	check_capture();
#if VEETEE_DEBUG_BUILD
	board_stage(STAGE_AUTOMATION);
	poll_automation();
#endif
	board_stage(STAGE_USB_KEYBOARD);
	poll_usb_keyboard();
	poll_ps2_keyboard();
	board_stage(STAGE_BOOTSEL);
	poll_bootsel();
	board_stage(STAGE_BELL);
	poll_bell();
	board_stage(STAGE_PRINTER);
	printer_sd_poll();
#ifdef VEETEE_SERIAL_STATS
	report_stats();
#endif
}
