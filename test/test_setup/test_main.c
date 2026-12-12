/*
 * test_setup — settings record, SET-UP navigation, and applying options.
 */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <unity.h>

#include "base16.h"
#include "font.h"
#include "grid.h"
#include "keys.h"
#include "menu.h"
#include "picker.h"
#include "render.h"
#include "settings.h"
#include "setup.h"
#include "term.h"
#include "video_modes.h"
#include "videomode.h"

static struct font font;
static struct grid grid;
static struct setup setup;
static struct settings settings;

void
setUp(void)
{
	TEST_ASSERT_EQUAL(FONT_OK, font_load_psf2(&font, font_builtin_find("notjam-clean-16")->data,
	    font_builtin_find("notjam-clean-16")->len));
	TEST_ASSERT_TRUE(grid_init(&grid, 80, 30, grid_make_cell(0, 0, 0, 0)));
	settings_defaults(&settings);
	videomode_offer_overclock(true);	/* as a debug build */
	videomode_offer_interlace(true);
	setup_begin(&setup, &settings, &grid, &font, VIDEO_MODE_640x480);
}

void
tearDown(void)
{
	grid_free(&grid);
	font_free(&font);
}

static enum setup_action
press(enum key_code code, uint8_t byte)
{
	struct key_event key = {.code = code, .byte = byte};

	return setup_key(&setup, &key);
}

static void
test_settings_crc(void)
{
	TEST_ASSERT_TRUE(settings_valid(&settings));
	struct settings erased;
	memset(&erased, 0xff, sizeof(erased));
	TEST_ASSERT_FALSE(settings_valid(&erased));
	settings.autowrap = !settings.autowrap;	/* changed, not resealed */
	TEST_ASSERT_FALSE(settings_valid(&settings));
	settings_seal(&settings);
	TEST_ASSERT_TRUE(settings_valid(&settings));
}

static bool on_screen(const char *needle);	/* below */

/*
 * Modes made for the monitor (lib/videomode) follow the fixed ones in
 * the Resolution list, and choosing one records its size: a slot's
 * number alone means nothing to the next boot.
 */
static void
test_monitor_modes(void)
{
	struct edid_info info = {.has_range = true, .min_v_hz = 24,
	    .max_v_hz = 75, .min_h_khz = 15, .max_h_khz = 80};

	info.modes[info.mode_count++] = (struct edid_mode){
		.width = 1152, .height = 864, .refresh_hz = 60};
	video_modes_from_edid(&info, -1);

	press(KEY_ENTER, 0);		/* Display, on Resolution */
	/* The selected mode's timing is spelt out under the settings. */
	TEST_ASSERT_TRUE(on_screen("Timing: 60.00 Hz, 31.5 kHz, 25.20 MHz."));
	TEST_ASSERT_TRUE(on_screen("H 640 fp 16 sync 96- bp 48 = 800."));
	press(KEY_LEFT, 0);		/* wraps to the last: the slot */
	TEST_ASSERT_TRUE(on_screen("H 1152 fp 48 sync 32+ bp 80 = 1312."));
	TEST_ASSERT_EQUAL(VIDEO_MODE_MONITOR_0, setup.work.resolution);
	TEST_ASSERT_EQUAL(1152, setup.work.monitor_width);
	TEST_ASSERT_EQUAL(864, setup.work.monitor_height);
	TEST_ASSERT_TRUE(on_screen("1152x864 @ 32 Hz (monitor)"));
	settings_seal(&setup.work);
	TEST_ASSERT_TRUE(settings_valid(&setup.work));
	/* A slot with a size no timing can be made for is not valid. */
	setup.work.monitor_width = 1920;
	settings_seal(&setup.work);
	TEST_ASSERT_FALSE(settings_valid(&setup.work));
	setup.work.monitor_width = 1152;

	press(KEY_LEFT, 0);		/* back among the fixed modes */
	TEST_ASSERT_EQUAL(VIDEO_MODE_1280x800, setup.work.resolution);
	/* A number between the fixed modes and the slots is no mode. */
	setup.work.resolution = VIDEO_MODE_FIXED_COUNT;
	settings_seal(&setup.work);
	TEST_ASSERT_FALSE(settings_valid(&setup.work));
	settings_set_mode(&setup.work, VIDEO_MODE_1280x800);
	TEST_ASSERT_EQUAL(0, setup.work.monitor_width);
	TEST_ASSERT_EQUAL(0, setup.work.monitor_height);

	info.mode_count = 0;		/* leave no slots for other tests */
	video_modes_from_edid(&info, -1);
}

static void
test_navigation_and_values(void)
{
	/* Opens on the directory; Enter on Display opens it on
	 * Resolution. Right picks the next mode in SET-UP's order
	 * (640x480 @ 72 is listed second, though stored last). */
	TEST_ASSERT_EQUAL(PAGE_DIRECTORY, setup.page);
	TEST_ASSERT_EQUAL(ITEM_PAGE_DISPLAY, setup.selected);
	press(KEY_ENTER, 0);
	TEST_ASSERT_EQUAL(PAGE_DISPLAY, setup.page);
	TEST_ASSERT_EQUAL(ITEM_RESOLUTION, setup.selected);
	TEST_ASSERT_EQUAL(VIDEO_MODE_640x480, setup.work.resolution);
	press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL(VIDEO_MODE_640x480_72, setup.work.resolution);
	press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL(VIDEO_MODE_720x480, setup.work.resolution);
	press(KEY_LEFT, 0);
	press(KEY_LEFT, 0);
	TEST_ASSERT_EQUAL(VIDEO_MODE_640x480, setup.work.resolution);
	press(KEY_LEFT, 0);	/* wraps to the last mode listed */
	TEST_ASSERT_EQUAL(VIDEO_MODE_1280x800, setup.work.resolution);
	/* Font: Right steps to the next built-in font. */
	press(KEY_DOWN, 0);
	TEST_ASSERT_EQUAL(SETUP_NONE, press(KEY_RIGHT, 0));
	TEST_ASSERT_EQUAL_STRING(font_builtins[1].name, setup.work.font);
	/* Colour scheme: Left wraps around to the last scheme. */
	setup.selected = ITEM_SCHEME;
	press(KEY_LEFT, 0);
	TEST_ASSERT_EQUAL(SCHEME_COUNT - 1, setup.work.scheme);
	/* Up from the top of a page wraps to its last line; Esc goes
	 * back to the directory, on the entry for that page. */
	setup.selected = ITEM_RESOLUTION;
	press(KEY_UP, 0);
	TEST_ASSERT_EQUAL(ITEM_PROFILER, setup.selected);
	TEST_ASSERT_EQUAL(SETUP_NONE, press(KEY_ESCAPE, 0));
	TEST_ASSERT_EQUAL(PAGE_DIRECTORY, setup.page);
	TEST_ASSERT_EQUAL(ITEM_PAGE_DISPLAY, setup.selected);
	/* Up from the top of the directory wraps to Exit. */
	press(KEY_UP, 0);
	TEST_ASSERT_EQUAL(ITEM_EXIT, setup.selected);
	/* Things changed, so Exit asks first (test_exit_prompt). */
	TEST_ASSERT_EQUAL(SETUP_NONE, press(KEY_ENTER, 0));
	TEST_ASSERT_TRUE(setup.confirming);
	TEST_ASSERT_EQUAL(SETUP_DISCARD, press(KEY_CHAR, 'n'));
	/* The original settings are untouched until the app applies. */
	TEST_ASSERT_EQUAL_STRING(font_builtins[0].name, settings.font);
}

static void
test_toggles_and_actions(void)
{
	setup.selected = ITEM_WRAP;
	press(KEY_CHAR, ' ');
	TEST_ASSERT_FALSE(setup.work.autowrap);
	TEST_ASSERT_EQUAL(SETUP_SAVE, press(KEY_CHAR, 's'));
	setup_saved(&setup);		/* as the app does when the write works */
	TEST_ASSERT_EQUAL(SETUP_EXIT, press(KEY_F3, 0));
	TEST_ASSERT_EQUAL(SETUP_EXIT, press(KEY_ESCAPE, 0));
}

/*
 * Leaving: F3/Esc/Exit go straight out with nothing changed, and ask
 * "Save changes?" otherwise (with "and restart" for a new resolution):
 * Y or F4 saves, N discards, anything else goes back. F4 always saves.
 */
static void
test_exit_prompt(void)
{
	/* Nothing changed: out, no question. */
	TEST_ASSERT_FALSE(setup_dirty(&setup));
	TEST_ASSERT_EQUAL(SETUP_EXIT, press(KEY_F3, 0));

	/* A change: asked, and Esc goes back with the change kept. */
	setup.selected = ITEM_WRAP;
	press(KEY_CHAR, ' ');
	TEST_ASSERT_TRUE(setup_dirty(&setup));
	TEST_ASSERT_FALSE(setup_dirty_reset(&setup));
	TEST_ASSERT_EQUAL(SETUP_NONE, press(KEY_ESCAPE, 0));
	TEST_ASSERT_TRUE(setup.confirming);
	TEST_ASSERT_EQUAL_STRING("Save changes? Y: yes  N: discard  Esc: back",
	    setup.message);
	TEST_ASSERT_EQUAL(SETUP_NONE, press(KEY_ESCAPE, 0));
	TEST_ASSERT_FALSE(setup.confirming);
	TEST_ASSERT_EQUAL_STRING("", setup.message);
	TEST_ASSERT_FALSE(setup.work.autowrap);

	/* Asked again; N discards, Y saves, and F4 answers yes too. */
	TEST_ASSERT_EQUAL(SETUP_NONE, press(KEY_F3, 0));
	TEST_ASSERT_EQUAL(SETUP_DISCARD, press(KEY_CHAR, 'N'));
	TEST_ASSERT_EQUAL(SETUP_NONE, press(KEY_F3, 0));
	TEST_ASSERT_EQUAL(SETUP_SAVE_EXIT, press(KEY_CHAR, 'y'));
	TEST_ASSERT_EQUAL(SETUP_NONE, press(KEY_F3, 0));
	TEST_ASSERT_EQUAL(SETUP_SAVE_EXIT, press(KEY_F4, 0));

	/* Changed back: clean again, so out without asking. */
	press(KEY_CHAR, ' ');
	TEST_ASSERT_TRUE(setup.work.autowrap);
	TEST_ASSERT_FALSE(setup_dirty(&setup));
	TEST_ASSERT_EQUAL(SETUP_EXIT, press(KEY_F3, 0));

	/* A new resolution: the question says it restarts. */
	setup.selected = ITEM_RESOLUTION;
	press(KEY_RIGHT, 0);
	TEST_ASSERT_TRUE(setup_dirty_reset(&setup));
	TEST_ASSERT_EQUAL(SETUP_NONE, press(KEY_F3, 0));
	TEST_ASSERT_EQUAL_STRING("Save changes and restart? Y: yes  N: discard"
	    "  Esc: back", setup.message);
	/* Not an answer: back to the menu, nothing done. */
	TEST_ASSERT_EQUAL(SETUP_NONE, press(KEY_CHAR, 'q'));
	TEST_ASSERT_FALSE(setup.confirming);

	/* F4 saves and leaves without asking; Save and exit is the same. */
	TEST_ASSERT_EQUAL(SETUP_SAVE_EXIT, press(KEY_F4, 0));
	setup.selected = ITEM_SAVE_EXIT;
	TEST_ASSERT_EQUAL(SETUP_SAVE_EXIT, press(KEY_ENTER, 0));

	/* Once the app has saved, nothing is unsaved. */
	setup_saved(&setup);
	TEST_ASSERT_FALSE(setup_dirty(&setup));
	TEST_ASSERT_FALSE(setup_dirty_reset(&setup));
	TEST_ASSERT_EQUAL(SETUP_EXIT, press(KEY_ESCAPE, 0));
}

/* Text compares up to its NUL: leftovers of a longer name don't count. */
static void
test_settings_same(void)
{
	struct settings other = settings;

	TEST_ASSERT_TRUE(settings_same(&settings, &other));
	snprintf(other.font, sizeof(other.font), "%s", "a-much-longer-name");
	TEST_ASSERT_FALSE(settings_same(&settings, &other));
	/* Back to the original name, with the long one's tail behind it. */
	memcpy(other.font, settings.font, strlen(settings.font) + 1);
	TEST_ASSERT_TRUE(settings_same(&settings, &other));
	other.crc ^= 1;			/* the seal isn't a setting */
	TEST_ASSERT_TRUE(settings_same(&settings, &other));
	other.visual_bell = !other.visual_bell;
	TEST_ASSERT_FALSE(settings_same(&settings, &other));
}

static void
test_emulation_presets(void)
{
	setup.selected = ITEM_EMULATION;
	TEST_ASSERT_EQUAL(EMU_XTERM, setup.work.emulation);
	press(KEY_RIGHT, 0);			/* wraps to VT100 */
	TEST_ASSERT_EQUAL(EMU_VT100, setup.work.emulation);
	TEST_ASSERT_EQUAL(DEPTH_MONO, setup.work.colour_depth);
	TEST_ASSERT_FALSE(setup.work.utf8);
	TEST_ASSERT_FALSE(setup.work.alt_screen);
	/* Toggles can still be overridden after choosing a level. */
	setup.selected = ITEM_DEPTH;
	press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL(DEPTH_16, setup.work.colour_depth);
}

static void
test_answerback_editing(void)
{
	setup.selected = ITEM_ANSWERBACK;
	press(KEY_ENTER, 0);
	TEST_ASSERT_TRUE(setup.editing);
	for (size_t i = strlen(setup.work.answerback); i > 0; i--)
		press(KEY_BACKSPACE, 0);
	press(KEY_CHAR, 'h');
	press(KEY_CHAR, 'i');
	/* While editing, 's' is text, not "save". */
	TEST_ASSERT_EQUAL(SETUP_NONE, press(KEY_CHAR, 's'));
	press(KEY_ENTER, 0);
	TEST_ASSERT_FALSE(setup.editing);
	TEST_ASSERT_EQUAL_STRING("his", setup.work.answerback);
}

static void
test_size_resolution(void)
{
	const struct font_builtin *clean16 = font_builtin_find("notjam-clean-16");
	const struct font_builtin *prophet8 =
	    font_builtin_find("notjam-prophet-8");
	unsigned cols, rows;

	TEST_ASSERT_FALSE(setup_grid_for(prophet8, SIZE_FULL, 640, 480, &cols,
	    &rows));
	TEST_ASSERT_EQUAL(80, cols);
	TEST_ASSERT_EQUAL(60, rows);
	TEST_ASSERT_FALSE(setup_grid_for(prophet8, SIZE_80x24, 640, 480, &cols,
	    &rows));
	TEST_ASSERT_EQUAL(24, rows);
	/* 720 lines / 8 = 90 rows, capped at what the grid supports. */
	setup_grid_for(prophet8, SIZE_FULL, 1280, 720, &cols, &rows);
	TEST_ASSERT_EQUAL(GRID_MAX_ROWS, rows);
	/* 132 columns don't fit 640 px of 8-px cells: clamped to 80. */
	TEST_ASSERT_TRUE(setup_grid_for(clean16, SIZE_132x24, 640, 480, &cols,
	    &rows));
	TEST_ASSERT_EQUAL(80, cols);
	TEST_ASSERT_EQUAL(24, rows);
	/* ...but they do at 1280x720. */
	TEST_ASSERT_FALSE(setup_grid_for(clean16, SIZE_132x43, 1280, 720, &cols,
	    &rows));
	TEST_ASSERT_EQUAL(132, cols);
	TEST_ASSERT_EQUAL(43, rows);
}

/*
 * The Resolution page: Enter on the Display page's Resolution line.
 * The fixed modes, then what the monitor lists, each with the mode made
 * for it or the reason there is none, in words.
 */
static void
test_resolution_page(void)
{
	struct edid_info info = {.version = 1, .has_range = true,
	    .min_v_hz = 56, .max_v_hz = 61, .min_h_khz = 24, .max_h_khz = 80};

	info.modes[info.mode_count++] = (struct edid_mode){
		.width = 1920, .height = 1080, .refresh_hz = 60};
	info.modes[info.mode_count++] = (struct edid_mode){
		.width = 1024, .height = 640, .refresh_hz = 60};
	info.modes[info.mode_count++] = (struct edid_mode){
		.width = 1920, .height = 1080, .refresh_hz = 60,
		.interlaced = true};
	info.modes[info.mode_count++] = (struct edid_mode){
		.width = 1024, .height = 768, .refresh_hz = 60};
	info.modes[info.mode_count++] = (struct edid_mode){
		.width = 1280, .height = 1024, .refresh_hz = 60};
	video_modes_from_edid(&info, -1);
	setup_set_edid(&setup, &info);
	setup_set_trial_modes(&setup, 1u << VIDEO_MODE_640x480_72 |
	    1u << VIDEO_MODE_MONITOR_0);
	setup_set_range_modes(&setup, 1u << VIDEO_MODE_640x480_72);

	press(KEY_ENTER, 0);		/* Display, on Resolution */
	press(KEY_ENTER, 0);		/* its page */
	TEST_ASSERT_EQUAL(PAGE_RESOLUTION, setup.page);
	TEST_ASSERT_TRUE(on_screen("SET-UP: Resolution"));
	TEST_ASSERT_TRUE(on_screen("Fixed modes"));
	TEST_ASSERT_TRUE(on_screen("in use now"));
	TEST_ASSERT_TRUE(on_screen("outside monitor's range: asks to keep"));
	TEST_ASSERT_TRUE(on_screen("overclock, 432 MHz: asks to keep"));
	/* A mode that failed its trial says so, and says it instead. */
	setup_set_failed_modes(&setup, 1u << VIDEO_MODE_1024x576_60 |
	    1u << VIDEO_MODE_640x480_72);
	TEST_ASSERT_TRUE(on_screen("432 MHz: this chip couldn't hold it"));
	TEST_ASSERT_FALSE(on_screen("overclock, 432 MHz: asks to keep"));
	TEST_ASSERT_TRUE(on_screen("failed when last tried"));
	setup_set_failed_modes(&setup, 0);
	TEST_ASSERT_TRUE(on_screen("overclock, 432 MHz: asks to keep"));
	/* The longest name and its note, both whole at 80 columns. */
	TEST_ASSERT_TRUE(on_screen("800x600 @ 60 Hz (reduced blanking)  "
	    "listed by the monitor"));
	/* The selected mode's timing is under the list here too. */
	TEST_ASSERT_TRUE(on_screen("Timing: 60.00 Hz, 31.5 kHz, 25.20 MHz."));

	/* Down is the next mode, in SET-UP's order: the setting itself. */
	press(KEY_DOWN, 0);
	TEST_ASSERT_EQUAL(VIDEO_MODE_640x480_72, setup.work.resolution);
	press(KEY_UP, 0);
	TEST_ASSERT_EQUAL(VIDEO_MODE_640x480, setup.work.resolution);
	/* Up from the first goes round to the last: the monitor's one
	 * mode of ours, past the rows that are only reasons. */
	press(KEY_UP, 0);
	TEST_ASSERT_EQUAL(VIDEO_MODE_MONITOR_0, setup.work.resolution);
	TEST_ASSERT_EQUAL(1024, setup.work.monitor_width);
	TEST_ASSERT_EQUAL(1, setup.work.monitor_overclock);
	TEST_ASSERT_TRUE(on_screen("EDID modes: what the monitor lists"));
	TEST_ASSERT_TRUE(on_screen("1024x640 @ 60 Hz (overclock)"));
	TEST_ASSERT_TRUE(on_screen("overclock, 480 MHz: asks to keep"));
	TEST_ASSERT_TRUE(on_screen("too big: over 1280x1080"));
	TEST_ASSERT_TRUE(on_screen("1920x1080i @ 60 Hz"));
	TEST_ASSERT_TRUE(on_screen("interlaced: not sent"));
	TEST_ASSERT_TRUE(on_screen("52 Hz at most; slower ones in Fixed"));
	TEST_ASSERT_TRUE(on_screen("too slow: 32 Hz at most, overclocked"));
	TEST_ASSERT_TRUE(on_screen("Sysclk 480 MHz."));
	settings_seal(&setup.work);
	TEST_ASSERT_TRUE(settings_valid(&setup.work));

	/* S saves from here; keys that mean nothing here do nothing. */
	TEST_ASSERT_EQUAL(SETUP_SAVE, press(KEY_CHAR, 's'));
	TEST_ASSERT_EQUAL(SETUP_NONE, press(KEY_RIGHT, 0));
	TEST_ASSERT_EQUAL(VIDEO_MODE_MONITOR_0, setup.work.resolution);
	/* Esc is back on the line it came from, with the choice made. */
	press(KEY_ESCAPE, 0);
	TEST_ASSERT_EQUAL(PAGE_DISPLAY, setup.page);
	TEST_ASSERT_EQUAL(ITEM_RESOLUTION, setup.selected);
	TEST_ASSERT_TRUE(on_screen("(overclock; asks to keep)"));
	/* Left and Right still step through the modes there. */
	press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL(VIDEO_MODE_640x480, setup.work.resolution);
	TEST_ASSERT_EQUAL(0, setup.work.monitor_overclock);

	/* Without an EDID the second list says so. */
	info.mode_count = 0;
	video_modes_from_edid(&info, -1);
	setup_set_edid(&setup, nullptr);
	press(KEY_ENTER, 0);
	press(KEY_UP, 0);		/* the last fixed mode: list's end */
	TEST_ASSERT_TRUE(on_screen("The monitor gave no EDID"));
}

/*
 * Modes the monitor doesn't list are still offered; SET-UP knows which
 * they are so it can say the restart will ask (the asking is app.c's).
 */
static void
test_trial_modes(void)
{
	press(KEY_ENTER, 0);		/* Display: on Resolution */
	TEST_ASSERT_FALSE(setup_mode_on_trial(&setup));
	setup_set_trial_modes(&setup, 1u << VIDEO_MODE_640x480_72 |
	    1u << VIDEO_MODE_640x480);
	/* The running mode is never on trial, whatever the mask says. */
	TEST_ASSERT_FALSE(setup_mode_on_trial(&setup));
	press(KEY_RIGHT, 0);		/* 640x480 @ 72: in the mask */
	TEST_ASSERT_TRUE(setup_mode_on_trial(&setup));
	/* ...and said to be out of the monitor's range, once it is. */
	TEST_ASSERT_TRUE(on_screen("(restarts, then asks to keep)"));
	setup_set_range_modes(&setup, 1u << VIDEO_MODE_640x480_72);
	TEST_ASSERT_TRUE(on_screen("(out of its range; asks to keep)"));
	press(KEY_RIGHT, 0);		/* 720x480: not in it */
	TEST_ASSERT_FALSE(setup_mode_on_trial(&setup));
}

/*
 * Row `row` of SET-UP's grid as text: each cell's glyph looked up among
 * the printable ASCII ones ('?' for anything else), trailing blanks cut.
 */
static const char *
row_text(unsigned row)
{
	static char text[128];
	unsigned end = 0;

	for (unsigned col = 0; col < grid.cols && col < sizeof(text) - 1;
	    col++) {
		uint16_t glyph = grid_row(&grid, row)[col].glyph;

		text[col] = '?';
		for (int c = ' '; c <= '~'; c++) {
			if (font_glyph_for(&font, (uint8_t)c) == glyph) {
				text[col] = (char)c;
				break;
			}
		}
		if (text[col] != ' ')
			end = col + 1;
	}
	text[end] = '\0';
	return text;
}

/* Is `needle` anywhere on SET-UP's screen? */
static bool
on_screen(const char *needle)
{
	for (unsigned row = 0; row < grid.rows; row++)
		if (strstr(row_text(row), needle) != nullptr)
			return true;
	return false;
}

/*
 * The Port setting offers what the board has: one UART until told
 * otherwise, a second when the app names one, and never a port whose
 * description is null. A stored port the board lacks says so.
 */
static void
test_board_ports(void)
{
	setup.selected = ITEM_PAGE_COMMS;
	press(KEY_ENTER, 0);
	press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL(LINE_UART, setup.work.line_port);
	press(KEY_RIGHT, 0);		/* no second UART: round to USB */
	TEST_ASSERT_EQUAL(LINE_USB, setup.work.line_port);

	setup_set_ports(&setup, "TTL  (3-pin)", "RS-232  (RJ45)");
	press(KEY_RIGHT, 0);
	TEST_ASSERT_TRUE(on_screen("TTL  (3-pin)"));
	press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL(LINE_UART2, setup.work.line_port);
	TEST_ASSERT_TRUE(on_screen("RS-232  (RJ45)"));
	char summary[32];
	settings_line_summary(&setup.work, summary, sizeof(summary));
	TEST_ASSERT_EQUAL_STRING("UART2 115200 8N1", summary);
	press(KEY_LEFT, 0);
	press(KEY_LEFT, 0);
	TEST_ASSERT_EQUAL(LINE_USB, setup.work.line_port);
	press(KEY_LEFT, 0);		/* and backwards past the end */
	TEST_ASSERT_EQUAL(LINE_UART2, setup.work.line_port);

	/* Settings from a two-UART board, on a board with one. */
	setup_set_ports(&setup, "UART", nullptr);
	TEST_ASSERT_TRUE(on_screen("not on this board"));
	press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL(LINE_USB, setup.work.line_port);
	TEST_ASSERT_TRUE(settings_valid(&settings));
}

/*
 * The monitor's words are on the Display page and nowhere else, wrapped
 * at spaces, and end in "..." when there are more than fit.
 */
static void
test_monitor_words(void)
{
	static char many[1200];
	size_t used = 0;

	setup_set_monitor(&setup, "Monitor: ACME 24 (HDMI).  It lists: "
	    "1920x1080@60 1280x720@60 640x480@60");
	TEST_ASSERT_FALSE(on_screen("ACME"));	/* the directory */
	press(KEY_ENTER, 0);			/* Display */
	TEST_ASSERT_TRUE(on_screen("Monitor: ACME 24 (HDMI)."));
	TEST_ASSERT_TRUE(on_screen("1920x1080@60 1280x720@60 640x480@60"));
	TEST_ASSERT_FALSE(on_screen("..."));

	/* 100 modes: more than the page holds. No word is split, the
	 * help line survives, and the last row says there was more. */
	used = (size_t)snprintf(many, sizeof(many), "It lists:");
	for (unsigned i = 0; i < 100; i++)
		used += (size_t)snprintf(many + used, sizeof(many) - used,
		    " %ux1080@60", 1000 + i);
	setup_set_monitor(&setup, many);
	TEST_ASSERT_TRUE(on_screen("1000x1080@60 1001x1080@60"));
	TEST_ASSERT_TRUE(on_screen(" ..."));
	TEST_ASSERT_FALSE(on_screen("1099x1080@60"));
	TEST_ASSERT_TRUE(on_screen("Left/Right change"));
	for (unsigned row = 0; row < grid.rows; row++) {
		const char *text = row_text(row);
		const char *mode = strstr(text, "x1080");

		/* Every mode that starts on a row finishes on it. */
		for (; mode != nullptr; mode = strstr(mode + 1, "x1080"))
			TEST_ASSERT_EQUAL_STRING_LEN("x1080@60", mode, 8);
	}

	setup_set_monitor(&setup, nullptr);
	TEST_ASSERT_FALSE(on_screen("It lists"));
}

/*
 * The colour scheme's sample: on the Display page only, in the scheme's
 * own colours, above the monitor's words; gone when the scheme can't
 * be shown.
 */
static void
test_scheme_preview(void)
{
	struct setup_colours colours;
	unsigned sample = 0, swatches = 0;

	memset(&colours, 0, sizeof(colours));
	colours.fg[0] = 0xff;			/* red on blue */
	colours.bg[2] = 0xff;
	colours.ansi[2][1] = 0xff;		/* green */
	colours.ansi[15][0] = colours.ansi[15][1] = colours.ansi[15][2] = 0xff;
	setup_set_monitor(&setup, "Monitor: ACME 24.");
	setup_set_preview(&setup, &colours);
	TEST_ASSERT_FALSE(on_screen("you@veetee"));	/* the directory */
	press(KEY_ENTER, 0);				/* Display */
	TEST_ASSERT_TRUE(on_screen("you@veetee:~/src$ make"));
	TEST_ASSERT_TRUE(on_screen(" 0  1  2  3"));
	TEST_ASSERT_TRUE(on_screen("14 15"));
	for (unsigned row = 0; row < grid.rows; row++) {
		if (strstr(row_text(row), "you@veetee") != nullptr)
			sample = row;
		if (strstr(row_text(row), "14 15") != nullptr)
			swatches = row;
		if (strstr(row_text(row), "Monitor: ACME") != nullptr)
			TEST_ASSERT_GREATER_THAN(swatches, row);
	}
	TEST_ASSERT_GREATER_THAN(0, sample);
	/* "you@veetee" starts a column in: ANSI green on the scheme's bg. */
	const struct cell *cells = grid_row(&grid, sample);
	unsigned col = (unsigned)(strstr(row_text(sample), "you@") -
	    row_text(sample));
	TEST_ASSERT_EQUAL_HEX16(grid_rgb565(0, 0xff, 0), cells[col].fg);
	TEST_ASSERT_EQUAL_HEX16(grid_rgb565(0, 0, 0xff), cells[col].bg);
	TEST_ASSERT_EQUAL_HEX16(grid_rgb565(0xff, 0, 0), cells[col + 10].fg);
	/* Swatch 15 is white, so its number is black on it. */
	cells = grid_row(&grid, swatches);
	col = (unsigned)(strstr(row_text(swatches), "15") - row_text(swatches));
	TEST_ASSERT_EQUAL_HEX16(0xffff, cells[col].bg);
	TEST_ASSERT_EQUAL_HEX16(0x0000, cells[col].fg);

	setup_set_preview(&setup, nullptr);
	TEST_ASSERT_FALSE(on_screen("you@veetee"));
	TEST_ASSERT_TRUE(on_screen("Monitor: ACME"));
}

/*
 * Re-homed on a smaller grid in the same font (the app's font preview
 * does both at once), SET-UP draws itself whole there.
 */
static void
test_rehome(void)
{
	struct grid small;

	TEST_ASSERT_TRUE(grid_init(&small, 64, 22, grid_make_cell(0, 0, 0, 0)));
	press(KEY_ENTER, 0);
	setup_rehome(&setup, &small, &font);
	TEST_ASSERT_EQUAL_PTR(&small, setup.grid);
	struct grid saved = grid;
	grid = small;			/* row_text reads `grid` */
	TEST_ASSERT_TRUE(on_screen("SET-UP: Display"));
	TEST_ASSERT_TRUE(on_screen("Resolution"));
	TEST_ASSERT_TRUE(on_screen("S save"));
	grid = saved;
	setup_rehome(&setup, &grid, &font);
	grid_free(&small);
}

/* --- applying options to the terminal -------------------------------- */

static char reply[64];
static size_t reply_len;

static void
capture(const char *bytes, size_t len, void *ctx)
{
	(void)ctx;
	if (reply_len + len < sizeof(reply)) {
		memcpy(reply + reply_len, bytes, len);
		reply_len += len;
		reply[reply_len] = '\0';
	}
}

static void
test_term_configure(void)
{
	struct render render;
	struct term term;
	struct term_options options = {
		.fg_rgb = {255, 176, 0},
		.bg_rgb = {20, 10, 0},
		.max_rows = 24,
		.max_cols = 64,
		.cursor_shape = CURSOR_BAR,
		.cursor_blink = false,
		.autowrap = true,
		.answerback = "hello",
	};

	render_set_screen(&render, 640, 480);
	TEST_ASSERT_TRUE(term_init(&term, font_builtin_find("notjam-clean-16"), &render, capture,
	    nullptr));
	TEST_ASSERT_TRUE(term_configure(&term, font_builtin_find("notjam-clean-16"), &options));
	TEST_ASSERT_EQUAL(24, term.screen->rows);	/* row limit */
	TEST_ASSERT_EQUAL(64, term.screen->cols);	/* column limit */
	/* 64 columns of 8 px centred in 640: 64 px border each side. */
	TEST_ASSERT_EQUAL(64, render.x_offset);
	TEST_ASSERT_EQUAL(CURSOR_BAR, term.screen->cursor_shape);
	TEST_ASSERT_FALSE(term.screen->cursor_blink);
	TEST_ASSERT_EQUAL_HEX16(grid_rgb565(20, 10, 0),
	    grid_row(term.screen, 0)[0].bg);
	/* 24 rows of 16 px = 384 lines, centred: 48 border lines on top. */
	TEST_ASSERT_EQUAL(48, render.y_offset);

	reply_len = 0;
	term_feed(&term, (const uint8_t *)"\x05", 1);	/* ENQ */
	TEST_ASSERT_EQUAL_STRING("hello", reply);
	term_free(&term);
}

static void
test_base16(void)
{
	/* tinted-theming layout: nested palette, '#', quotes, comments. */
	static const char current[] =
	    "system: \"base16\"\nname: \"3024\"\nauthor: \"x\" # who\n"
	    "variant: \"dark\"\npalette:\n"
	    "  base00: \"#090300\"\n  base01: \"#3a3432\"\n"
	    "  base02: \"#4a4543\"\n  base03: \"#5c5855\"\n"
	    "  base04: \"#807d7c\"\n  base05: \"#a5a2a2\"\n"
	    "  base06: \"#d6d5d4\"\n  base07: \"#f7f7f7\"\n"
	    "  base08: \"#db2d20\"\n  base09: \"#e8bbd0\"\n"
	    "  base0A: \"#fded02\"\n  base0B: \"#01a252\"\n"
	    "  base0C: \"#b5e4f4\"\n  base0D: \"#01a0e4\"\n"
	    "  base0E: \"#a16a94\"   # purple\n  base0F: \"#cdab53\"\n";
	struct base16 scheme;
	struct base16_terminal colours;
	const char *error = nullptr;

	TEST_ASSERT_TRUE(base16_parse(current, sizeof(current) - 1, &scheme,
	    &error));
	TEST_ASSERT_EQUAL_STRING("3024", scheme.name);
	base16_to_terminal(&scheme, &colours);
	TEST_ASSERT_EQUAL_HEX8(0xdb, colours.ansi[1][0]);	/* red = 08 */
	TEST_ASSERT_EQUAL_HEX8(0x01, colours.ansi[4][0]);	/* blue = 0D */
	TEST_ASSERT_EQUAL_HEX8(0x5c, colours.ansi[8][0]);	/* = 03 */
	TEST_ASSERT_EQUAL_HEX8(0xf7, colours.ansi[15][0]);	/* = 07 */
	TEST_ASSERT_EQUAL_HEX8(0xa5, colours.fg[0]);
	TEST_ASSERT_EQUAL_HEX8(0x09, colours.bg[0]);

	/* Older layout: flat keys, bare hex, CRLF. */
	static const char older[] =
	    "scheme: \"Old\"\r\nbase00: \"000000\"\r\nbase01: 111111\r\n"
	    "base02: '222222'\r\nbase03: \"333333\"\r\nbase04: 444444\r\n"
	    "base05: 555555\r\nbase06: 666666\r\nbase07: 777777\r\n"
	    "base08: 888888\r\nbase09: 999999\r\nbase0a: aaaaaa\r\n"
	    "base0B: bbbbbb\r\nbase0C: cccccc\r\nbase0D: dddddd\r\n"
	    "base0E: eeeeee\r\nbase0F: ffffff\r\n";
	TEST_ASSERT_TRUE(base16_parse(older, sizeof(older) - 1, &scheme,
	    &error));
	TEST_ASSERT_EQUAL_STRING("Old", scheme.name);
	TEST_ASSERT_EQUAL_HEX8(0xaa, scheme.base[10][0]);

	/* Errors name the culprit. */
	TEST_ASSERT_FALSE(base16_parse("base00: 000000\n", 15, &scheme,
	    &error));
	TEST_ASSERT_EQUAL_STRING("base01 missing", error);
	TEST_ASSERT_FALSE(base16_parse("base00: zz0000\n", 15, &scheme,
	    &error));
	TEST_ASSERT_EQUAL_STRING("base00: not a colour", error);
	TEST_ASSERT_FALSE(base16_parse("hello\n", 6, &scheme, &error));
	TEST_ASSERT_EQUAL_STRING("no base16 colours in file", error);
}

static void
test_card_lists(void)
{
	static const struct setup_card_font fonts[] = {
		{"Bm437_IBM_VGA_8x16", 8, 16},
	};
	static const char schemes[][SETTINGS_SCHEME_MAX] = {"dracula",
	    "nord"};
	struct setup_catalogue card = {
		.font_count = 1, .fonts = fonts,
		.scheme_count = 2, .schemes = schemes,
	};

	setup_catalogue(&setup, &card);
	press(KEY_ENTER, 0);		/* the Display page has both */
	TEST_ASSERT_EQUAL(PAGE_DISPLAY, setup.page);
	/* Font: Left from the first built-in wraps to the card font. */
	while (setup.selected != ITEM_FONT)
		press(KEY_DOWN, 0);
	snprintf(setup.work.font, sizeof(setup.work.font), "%s",
	    font_builtins[0].name);
	press(KEY_LEFT, 0);
	TEST_ASSERT_EQUAL_STRING("sd:Bm437_IBM_VGA_8x16", setup.work.font);
	press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL_STRING(font_builtins[0].name, setup.work.font);

	/* Scheme: after the built-ins come the card's. */
	while (setup.selected != ITEM_SCHEME)
		press(KEY_DOWN, 0);
	for (unsigned i = 0; i < SCHEME_COUNT; i++)
		press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL_STRING("dracula", setup.work.scheme_file);
	press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL_STRING("nord", setup.work.scheme_file);
	press(KEY_RIGHT, 0);	/* wraps to the first built-in */
	TEST_ASSERT_EQUAL_STRING("", setup.work.scheme_file);
	TEST_ASSERT_EQUAL(0, setup.work.scheme);

	/* A card font that isn't on this card still shows, marked. */
	snprintf(setup.work.font, sizeof(setup.work.font), "sd:gone");
	setup_draw(&setup);
	press(KEY_RIGHT, 0);	/* from "missing": back to the first */
}

static struct menu menu;

static int
menu_press(enum key_code code, uint8_t mods)
{
	struct key_event key = {.code = code, .mods = mods};

	return menu_key(&menu, &key);
}

static void
test_tools_menu(void)
{
	bool available[TOOL_COUNT] = {false};
	const char *state[TOOL_COUNT] = {nullptr};

	settings_defaults(&settings);
	available[TOOL_MENU] = true;		/* never listed */
	available[TOOL_SETUP] = true;
	available[TOOL_PRINTER] = true;
	available[TOOL_HARD_RESET] = true;
	state[TOOL_PRINTER] = "off";
	menu_open(&menu, &font, 0xffff, 0x0000, 80, 30, available, state,
	    settings.hotkeys);
	TEST_ASSERT_EQUAL(3, menu.count);
	TEST_ASSERT_EQUAL(3 + 3, menu.overlay.rows);
	TEST_ASSERT_EQUAL((80 - MENU_COLS) / 2, menu.overlay.col);

	/* Up from the top wraps to Hard reset; Enter picks it. */
	TEST_ASSERT_EQUAL(MENU_STAY, menu_press(KEY_UP, 0));
	TEST_ASSERT_EQUAL(TOOL_HARD_RESET, menu_press(KEY_ENTER, 0));
	TEST_ASSERT_EQUAL(MENU_STAY, menu_press(KEY_DOWN, 0));
	TEST_ASSERT_EQUAL(TOOL_SETUP, menu_press(KEY_ENTER, 0));
	/* Esc, or the menu's own hotkey (Ctrl+F3), close it; F3 alone
	 * doesn't. */
	TEST_ASSERT_EQUAL(MENU_STAY, menu_press(KEY_F3, 0));
	TEST_ASSERT_EQUAL(MENU_CLOSE, menu_press(KEY_F3, KEY_MOD_CTRL));
	TEST_ASSERT_EQUAL(MENU_CLOSE, menu_press(KEY_ESCAPE, 0));

	/* The selected row is drawn in the theme's own colours (fg white),
	 * the others swapped (fg black). */
	const struct cell *first = &menu.cells[2 * MENU_COLS + 2];
	TEST_ASSERT_EQUAL_HEX16(0xffff, first->fg);
	TEST_ASSERT_EQUAL_HEX16(0x0000, menu.cells[3 * MENU_COLS + 2].fg);
}

static void
test_hotkey_matching(void)
{
	struct key_event ctrl_f3 = {.code = KEY_F3, .mods = KEY_MOD_CTRL};
	struct key_event f3 = {.code = KEY_F3};
	struct key_event ctrl_bracket = {.code = KEY_CHAR, .byte = 0x1d};
	struct hotkey bracket = {KEY_CHAR, 0x1d, 0};
	struct hotkey none = {KEY_NONE, 0, 0};

	settings_defaults(&settings);
	TEST_ASSERT_TRUE(hotkey_matches(settings_hotkey(&settings, TOOL_MENU),
	    &ctrl_f3));
	TEST_ASSERT_FALSE(hotkey_matches(settings_hotkey(&settings, TOOL_MENU), &f3));
	TEST_ASSERT_TRUE(hotkey_matches(&bracket, &ctrl_bracket));
	TEST_ASSERT_FALSE(hotkey_matches(&none, &f3));
}

static void
test_hotkeys_page(void)
{
	struct key_event ctrl_f3 = {.code = KEY_F3, .mods = KEY_MOD_CTRL};

	setup.selected = ITEM_HOTKEYS;
	TEST_ASSERT_EQUAL(SETUP_NONE, press(KEY_ENTER, 0));
	TEST_ASSERT_EQUAL(PAGE_HOTKEYS, setup.page);
	/* The list: Tools menu, Set-Up, Screenshot, ... Bind Ctrl+F3 to
	 * Screenshot: the Tools menu loses it. */
	press(KEY_DOWN, 0);
	press(KEY_DOWN, 0);
	press(KEY_ENTER, 0);
	TEST_ASSERT_TRUE(setup.capturing);
	setup_key(&setup, &ctrl_f3);
	TEST_ASSERT_FALSE(setup.capturing);
	TEST_ASSERT_EQUAL(KEY_F3, settings_hotkey(&setup.work, TOOL_SCREENSHOT)->code);
	TEST_ASSERT_EQUAL(KEY_MOD_CTRL,
	    settings_hotkey(&setup.work, TOOL_SCREENSHOT)->mods);
	TEST_ASSERT_EQUAL(KEY_NONE, settings_hotkey(&setup.work, TOOL_MENU)->code);
	TEST_ASSERT_NOT_NULL(strstr(setup.message, "taken from Tools menu"));
	/* Esc while capturing cancels; Delete unbinds; Esc leaves. */
	press(KEY_ENTER, 0);
	press(KEY_ESCAPE, 0);
	TEST_ASSERT_EQUAL(KEY_F3, settings_hotkey(&setup.work, TOOL_SCREENSHOT)->code);
	press(KEY_DELETE, 0);
	TEST_ASSERT_EQUAL(KEY_NONE, settings_hotkey(&setup.work, TOOL_SCREENSHOT)->code);
	press(KEY_ESCAPE, 0);
	TEST_ASSERT_EQUAL(PAGE_DIRECTORY, setup.page);
	TEST_ASSERT_EQUAL(ITEM_HOTKEYS, setup.selected);
	/* Nothing was saved: the stored settings still have Ctrl+F3. */
	TEST_ASSERT_EQUAL(KEY_F3, settings_hotkey(&settings, TOOL_MENU)->code);
}

static void
test_short_screen_scrolls(void)
{
	struct grid small, tiny;

	TEST_ASSERT_TRUE(grid_init(&small, 80, 24, grid_make_cell(0, 0, 0,
	    0)));
	TEST_ASSERT_TRUE(grid_init(&tiny, 64, 12, grid_make_cell(0, 0, 0, 0)));
	/* Every page fits an 80x24 screen without scrolling. */
	setup_begin(&setup, &settings, &small, &font, VIDEO_MODE_640x480);
	press(KEY_UP, 0);		/* wraps to Exit, the last entry */
	TEST_ASSERT_EQUAL(ITEM_EXIT, setup.selected);
	TEST_ASSERT_EQUAL(0, setup.scroll);
	/* A screen too short for the directory still scrolls, keeping the
	 * selection in view: 12 rows show 9 of its 11 entries. */
	setup_begin(&setup, &settings, &tiny, &font, VIDEO_MODE_640x480);
	press(KEY_UP, 0);
	TEST_ASSERT_EQUAL(ITEM_EXIT, setup.selected);
	TEST_ASSERT_EQUAL(11 - 9, setup.scroll);
	grid_free(&small);
	grid_free(&tiny);
}

/*
 * A version 9 record as it sits in flash: today's fields up to
 * `printer`, zero padding, then its CRC-32 (same polynomial as
 * settings.c) over everything before it; stale bytes after.
 */
static void
make_record(uint8_t *raw, const struct settings *from, uint16_t version,
    size_t end)
{
	uint16_t size = (uint16_t)((end + 3) / 4 * 4 + 4);
	uint32_t crc = 0xffffffffu;

	memset(raw, 0xa5, sizeof(struct settings));
	memset(raw, 0, size);
	memcpy(raw, from, end);
	memcpy(raw + offsetof(struct settings, version), &version, 2);
	memcpy(raw + offsetof(struct settings, size), &size, 2);
	for (size_t i = 0; i < size - 4u; i++) {
		crc ^= raw[i];
		for (int bit = 0; bit < 8; bit++)
			crc = crc & 1 ? crc >> 1 ^ 0xedb88320u : crc >> 1;
	}
	crc = ~crc;
	memcpy(raw + size - 4, &crc, 4);
}

static void
test_settings_upgrade(void)
{
	uint8_t raw[sizeof(struct settings)];
	struct settings old, upgraded;

	settings_defaults(&old);
	old.scheme = 3;
	old.printer = 1;
	strcpy(old.font, "sd:Rainbow");
	make_record(raw, &old, 9, offsetof(struct settings, printer) + 1);
	TEST_ASSERT_FALSE(settings_valid((const struct settings *)raw));
	TEST_ASSERT_TRUE(settings_upgrade(&upgraded, raw));
	TEST_ASSERT_TRUE(settings_valid(&upgraded));
	TEST_ASSERT_EQUAL(3, upgraded.scheme);
	TEST_ASSERT_EQUAL(1, upgraded.printer);
	TEST_ASSERT_EQUAL_STRING("sd:Rainbow", upgraded.font);
	/* New fields are defaults, not the old padding or stale flash. */
	TEST_ASSERT_EQUAL(KEY_F3, settings_hotkey(&upgraded, TOOL_MENU)->code);
	TEST_ASSERT_EQUAL(1, upgraded.peek_time);
	TEST_ASSERT_EQUAL(PROFILER_DEBUG, upgraded.profiler_bar);
	/* A corrupted old record is refused. */
	raw[offsetof(struct settings, scheme)] ^= 1;
	TEST_ASSERT_FALSE(settings_upgrade(&upgraded, raw));
}

/* Version 12 (before the serial line): upgrades onto USB, 8N1, 115200. */
static void
test_settings_upgrade_v12(void)
{
	uint8_t raw[sizeof(struct settings)];
	struct settings old, upgraded;

	settings_defaults(&old);
	old.replay_newlines = NEWLINES_ALL;
	make_record(raw, &old, 12,
	    offsetof(struct settings, replay_newlines) + 1);
	TEST_ASSERT_TRUE(settings_upgrade(&upgraded, raw));
	TEST_ASSERT_EQUAL(NEWLINES_ALL, upgraded.replay_newlines);
	TEST_ASSERT_EQUAL(LINE_USB, upgraded.line_port);
	TEST_ASSERT_EQUAL(115200, settings_bauds[upgraded.line_baud]);
	TEST_ASSERT_EQUAL(8, upgraded.line_data_bits);
	TEST_ASSERT_EQUAL(PARITY_NONE, upgraded.line_parity);
	TEST_ASSERT_EQUAL(1, upgraded.line_stop_bits);
	TEST_ASSERT_EQUAL(FLOW_NONE, upgraded.line_flow);
}

/*
 * Version 13 (before monitor modes) keeps its line settings; version 14
 * numbered the monitor slots 10 to 15, and a saved one moves with them.
 */
static void
test_settings_upgrade_modes(void)
{
	uint8_t raw[sizeof(struct settings)];
	struct settings old, upgraded;
	size_t end14 = offsetof(struct settings, monitor_height) +
	    sizeof(old.monitor_height);

	settings_defaults(&old);
	old.line_flow = FLOW_RTS_CTS;
	old.resolution = VIDEO_MODE_960x540;
	make_record(raw, &old, 13, offsetof(struct settings, line_flow) + 1);
	TEST_ASSERT_TRUE(settings_upgrade(&upgraded, raw));
	TEST_ASSERT_EQUAL(FLOW_RTS_CTS, upgraded.line_flow);
	TEST_ASSERT_EQUAL(VIDEO_MODE_960x540, upgraded.resolution);
	TEST_ASSERT_EQUAL(0, upgraded.monitor_width);

	old.resolution = 11;		/* version 14's second slot */
	old.monitor_width = 1152;
	old.monitor_height = 864;
	make_record(raw, &old, 14, end14);
	TEST_ASSERT_TRUE(settings_upgrade(&upgraded, raw));
	TEST_ASSERT_EQUAL(VIDEO_MODE_MONITOR_0 + 1, upgraded.resolution);
	TEST_ASSERT_EQUAL(1152, upgraded.monitor_width);
	TEST_ASSERT_EQUAL(864, upgraded.monitor_height);

	old.resolution = VIDEO_MODE_800x600;	/* a fixed mode stays put */
	old.monitor_width = old.monitor_height = 0;
	make_record(raw, &old, 14, end14);
	TEST_ASSERT_TRUE(settings_upgrade(&upgraded, raw));
	TEST_ASSERT_EQUAL(VIDEO_MODE_800x600, upgraded.resolution);
}

/* The Communications page: every value cycles and the summary follows. */
static void
test_comms_page(void)
{
	char summary[32];

	setup.selected = ITEM_PAGE_COMMS;
	press(KEY_ENTER, 0);
	TEST_ASSERT_EQUAL(PAGE_COMMS, setup.page);
	TEST_ASSERT_EQUAL(ITEM_LINE_PORT, setup.selected);
	settings_line_summary(&setup.work, summary, sizeof(summary));
	TEST_ASSERT_EQUAL_STRING("USB", summary);
	press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL(LINE_UART, setup.work.line_port);
	press(KEY_DOWN, 0);		/* speed: 115200 is the last */
	press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL(300, settings_bauds[setup.work.line_baud]);
	press(KEY_LEFT, 0);
	press(KEY_LEFT, 0);
	TEST_ASSERT_EQUAL(57600, settings_bauds[setup.work.line_baud]);
	press(KEY_DOWN, 0);		/* data bits: 8 -> 5 -> 8, 7 */
	press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL(5, setup.work.line_data_bits);
	press(KEY_LEFT, 0);
	press(KEY_LEFT, 0);
	TEST_ASSERT_EQUAL(7, setup.work.line_data_bits);
	press(KEY_DOWN, 0);		/* parity */
	press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL(PARITY_EVEN, setup.work.line_parity);
	press(KEY_DOWN, 0);		/* stop bits */
	press(KEY_CHAR, ' ');
	TEST_ASSERT_EQUAL(2, setup.work.line_stop_bits);
	press(KEY_DOWN, 0);		/* flow control */
	press(KEY_RIGHT, 0);
	TEST_ASSERT_EQUAL(FLOW_RTS_CTS, setup.work.line_flow);
	settings_line_summary(&setup.work, summary, sizeof(summary));
	TEST_ASSERT_EQUAL_STRING("UART 57600 7E2 RTS/CTS", summary);
	TEST_ASSERT_TRUE(settings_valid((settings_seal(&setup.work),
	    &setup.work)));
	/* The directory's entry shows the same summary. */
	press(KEY_ESCAPE, 0);
	TEST_ASSERT_EQUAL(ITEM_PAGE_COMMS, setup.selected);
	TEST_ASSERT_TRUE(setup_dirty(&setup));
	TEST_ASSERT_FALSE(setup_dirty_reset(&setup));
}

static struct picker picker;

/* Begin as the app's simpler uses do: a file picker, or with `here` a
 * folder picker (no files), `create` adding the new-folder row. */
static void
picker_start(const char *dir, const char *hint, const char *here,
    const char *create)
{
	struct picker_wants wants = {.hint = hint, .here = here,
	    .create = create, .folders_only = here != nullptr};

	picker_begin(&picker, dir, &wants);
}

static int
picker_press(enum key_code code)
{
	struct key_event key = {.code = code};

	return picker_key(&picker, &key);
}

/*
 * Hotkey slots are the stored record's layout, apart from the order of
 * the tools: every slot belongs to exactly one tool, and a tool without
 * one says so with the sentinel (and nullptr), not by where it sits.
 */
static void
test_hotkey_slots(void)
{
	struct settings settings;
	unsigned used[HOTKEY_SLOTS] = {0};

	settings_defaults(&settings);
	for (unsigned tool = 0; tool < TOOL_COUNT; tool++) {
		int slot = tool_hotkey_slot((enum tool)tool);

		if (slot == TOOL_NO_HOTKEY) {
			TEST_ASSERT_NULL(settings_hotkey(&settings,
			    (enum tool)tool));
			continue;
		}
		TEST_ASSERT_TRUE(slot >= 0 && slot < HOTKEY_SLOTS);
		used[slot]++;
		TEST_ASSERT_EQUAL_PTR(&settings.hotkeys[slot],
		    settings_hotkey(&settings, (enum tool)tool));
	}
	/* Slot 8 was Receive file's and is free; no other may be, and
	 * none may be shared. */
	for (unsigned slot = 0; slot < HOTKEY_SLOTS; slot++)
		TEST_ASSERT_EQUAL_MESSAGE(slot == 8 ? 0 : 1, used[slot],
		    "a slot shared or lost");
	/* As stored since version 10, wherever the tools are listed. */
	TEST_ASSERT_EQUAL(0, tool_hotkey_slot(TOOL_MENU));
	TEST_ASSERT_EQUAL(7, tool_hotkey_slot(TOOL_FILES));	/* was Send */
	TEST_ASSERT_EQUAL(9, tool_hotkey_slot(TOOL_CLEAR));
	TEST_ASSERT_EQUAL(11, tool_hotkey_slot(TOOL_HARD_RESET));
	TEST_ASSERT_EQUAL(TOOL_NO_HOTKEY, tool_hotkey_slot(TOOL_ABOUT));
	TEST_ASSERT_EQUAL(TOOL_NO_HOTKEY, tool_hotkey_slot(TOOL_COUNT));
}

/* The picker: sorted, sized to fit, paths in and out of directories. */
static void
test_picker(void)
{
	char path[PICKER_NAME * 2];

	picker_start("/capture", "Enter: play", nullptr, nullptr);
	TEST_ASSERT_TRUE(picker_add(&picker, "0002.rec", 310, false));
	TEST_ASSERT_TRUE(picker_add(&picker, "old", 0, true));
	TEST_ASSERT_TRUE(picker_add(&picker, "0001.REC", 12345, false));
	picker_show(&picker, &font, 0xffff, 0x0000, 80, 30);
	TEST_ASSERT_EQUAL(4, picker.count);
	TEST_ASSERT_EQUAL_STRING("..", picker.entries[0].name);
	TEST_ASSERT_EQUAL_STRING("old", picker.entries[1].name);
	TEST_ASSERT_EQUAL_STRING("0001.REC", picker.entries[2].name);
	TEST_ASSERT_EQUAL_STRING("0002.rec", picker.entries[3].name);
	TEST_ASSERT_EQUAL(4 + 3, picker.overlay.rows);	/* sized to fit */
	TEST_ASSERT_EQUAL(PICKER_COLS, picker.overlay.cols);
	TEST_ASSERT_EQUAL((80 - PICKER_COLS) / 2, picker.overlay.col);

	/* Down twice and Enter: the third entry, by index. */
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_DOWN));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_DOWN));
	TEST_ASSERT_EQUAL(2, picker_press(KEY_ENTER));
	picker_path(&picker, 2, path, sizeof(path));
	TEST_ASSERT_EQUAL_STRING("/capture/0001.REC", path);
	picker_path(&picker, 1, path, sizeof(path));
	TEST_ASSERT_EQUAL_STRING("/capture/old", path);
	picker_path(&picker, 0, path, sizeof(path));
	TEST_ASSERT_EQUAL_STRING("/", path);
	TEST_ASSERT_EQUAL(PICKER_CLOSE, picker_press(KEY_ESCAPE));

	/* At the root there's no "..", and paths don't double the slash. */
	picker_start("/", "", nullptr, nullptr);
	TEST_ASSERT_TRUE(picker_add(&picker, "capture", 0, true));
	picker_show(&picker, &font, 0xffff, 0x0000, 80, 30);
	TEST_ASSERT_EQUAL(1, picker.count);
	picker_path(&picker, 0, path, sizeof(path));
	TEST_ASSERT_EQUAL_STRING("/capture", path);
}

/* Picking a folder: the same picker, "this one" first, no files. */
static void
test_picker_folder(void)
{
	char path[PICKER_NAME * 2];

	picker_start("/download", "Enter: save here", "Save here",
	    nullptr);
	TEST_ASSERT_TRUE(picker_add(&picker, "notes.txt", 310, false));
	TEST_ASSERT_TRUE(picker_add(&picker, "old", 0, true));
	TEST_ASSERT_TRUE(picker_add(&picker, "Archive", 0, true));
	picker_show(&picker, &font, 0xffff, 0x0000, 80, 30);
	TEST_ASSERT_EQUAL(4, picker.count);	/* the file is left out */
	TEST_ASSERT_EQUAL_STRING(PICKER_HERE, picker.entries[0].name);
	TEST_ASSERT_EQUAL_STRING("..", picker.entries[1].name);
	TEST_ASSERT_EQUAL_STRING("Archive", picker.entries[2].name);
	TEST_ASSERT_EQUAL_STRING("old", picker.entries[3].name);

	/* Enter at once: the folder being shown. */
	TEST_ASSERT_EQUAL(0, picker_press(KEY_ENTER));
	TEST_ASSERT_TRUE(picker_is_here(&picker, 0));
	picker_path(&picker, 0, path, sizeof(path));
	TEST_ASSERT_EQUAL_STRING("/download", path);
	TEST_ASSERT_FALSE(picker_is_here(&picker, 2));
	picker_path(&picker, 2, path, sizeof(path));
	TEST_ASSERT_EQUAL_STRING("/download/Archive", path);

	/* The root can be chosen too, and has no "..". */
	picker_start("/", "", "Save here", nullptr);
	TEST_ASSERT_TRUE(picker_add(&picker, "download", 0, true));
	picker_show(&picker, &font, 0xffff, 0x0000, 80, 30);
	TEST_ASSERT_EQUAL(2, picker.count);
	picker_path(&picker, 0, path, sizeof(path));
	TEST_ASSERT_EQUAL_STRING("/", path);

	/* A file picker has no such row. */
	picker_start("/download", "", nullptr, nullptr);
	TEST_ASSERT_TRUE(picker_add(&picker, "notes.txt", 310, false));
	picker_show(&picker, &font, 0xffff, 0x0000, 80, 30);
	TEST_ASSERT_EQUAL(2, picker.count);
	TEST_ASSERT_FALSE(picker_is_here(&picker, 0));
}

static int
picker_type(const char *text)
{
	int result = PICKER_STAY;

	for (; *text != '\0'; text++) {
		struct key_event key = {.code = KEY_CHAR,
		    .byte = (uint8_t)*text};

		result = picker_key(&picker, &key);
	}
	return result;
}

/* Making a folder: the row, the name typed into it, the path out. */
static void
test_picker_new_folder(void)
{
	char path[PICKER_NAME * 2];

	picker_start("/download", "", "Save here", "New folder...");
	TEST_ASSERT_TRUE(picker_add(&picker, "old", 0, true));
	picker_show(&picker, &font, 0xffff, 0x0000, 80, 30);
	TEST_ASSERT_EQUAL(4, picker.count);
	TEST_ASSERT_EQUAL_STRING(PICKER_HERE, picker.entries[0].name);
	TEST_ASSERT_EQUAL_STRING(PICKER_NEW, picker.entries[1].name);
	TEST_ASSERT_EQUAL_STRING("..", picker.entries[2].name);

	/* Enter on the row starts a name; it is not an answer yet. */
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_DOWN));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_ENTER));
	TEST_ASSERT_TRUE(picker.naming);
	/* Nothing typed: Enter does nothing. Arrows don't move the list. */
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_ENTER));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_DOWN));
	TEST_ASSERT_EQUAL(1, picker.selected);

	/* No leading dot or space, none of FAT's forbidden characters;
	 * Backspace takes the last one; trailing dots and spaces go. */
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type(". lo/g:s*x"));
	TEST_ASSERT_EQUAL_STRING("logsx", picker.text);
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_BACKSPACE));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type(" 2026. ."));
	TEST_ASSERT_EQUAL(PICKER_CREATE, picker_press(KEY_ENTER));
	TEST_ASSERT_EQUAL_STRING("logs 2026", picker.text);
	picker_new_path(&picker, path, sizeof(path));
	TEST_ASSERT_EQUAL_STRING("/download/logs 2026", path);

	/* Esc while naming goes back to the list, not out of the picker. */
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_ENTER));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type("x"));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_ESCAPE));
	TEST_ASSERT_FALSE(picker.naming);
	TEST_ASSERT_EQUAL(PICKER_CLOSE, picker_press(KEY_ESCAPE));

	/* At the root the path has one slash; and the name can't outgrow
	 * what a path may be. */
	picker_start("/", "", "Save here", "New folder...");
	picker_show(&picker, &font, 0xffff, 0x0000, 80, 30);
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_DOWN));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_ENTER));
	(void)picker_type("0123456789012345678901234567890123456789");
	TEST_ASSERT_EQUAL(PICKER_NEW_MAX, strlen(picker.text));
	TEST_ASSERT_EQUAL(PICKER_CREATE, picker_press(KEY_ENTER));
	picker_new_path(&picker, path, sizeof(path));
	TEST_ASSERT_EQUAL_STRING("/01234567890123456789012345678901", path);

	/* The row doesn't need "here": a file picker may have it too. */
	picker_start("/download", "", nullptr, "New folder...");
	picker_show(&picker, &font, 0xffff, 0x0000, 80, 30);
	TEST_ASSERT_EQUAL(2, picker.count);
	TEST_ASSERT_EQUAL_STRING(PICKER_NEW, picker.entries[0].name);
}

/* Delete: asked first, only a typed y is yes, only real entries. */
static void
test_picker_delete(void)
{
	char path[PICKER_NAME * 2];

	picker_start("/download", "", "Save here", "New folder...");
	TEST_ASSERT_TRUE(picker_add(&picker, "old", 0, true));
	TEST_ASSERT_TRUE(picker_add(&picker, "inbox", 0, true));
	picker_show(&picker, &font, 0xffff, 0x0000, 80, 30);

	/* "Save here", "New folder..." and "../" can't be deleted. */
	for (int row = 0; row < 3; row++) {
		TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_DELETE));
		TEST_ASSERT_FALSE(picker.asking);
		TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_DOWN));
	}
	/* On "inbox": Del asks; Enter, Esc and n are all "no". */
	TEST_ASSERT_EQUAL_STRING("inbox", picker.entries[3].name);
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_DELETE));
	TEST_ASSERT_TRUE(picker.asking);
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_ENTER));
	TEST_ASSERT_FALSE(picker.asking);
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_DELETE));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_ESCAPE));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_DELETE));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type("n"));
	/* A y with no question up is nothing. */
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type("y"));
	/* Del, y: delete the selected entry. */
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_DELETE));
	TEST_ASSERT_EQUAL(PICKER_DELETE, picker_type("y"));
	TEST_ASSERT_FALSE(picker.asking);
	TEST_ASSERT_EQUAL(3, picker.selected);
	picker_path(&picker, (int)picker.selected, path, sizeof(path));
	TEST_ASSERT_EQUAL_STRING("/download/inbox", path);

	/* Files in a file picker too; and the selection can be put back,
	 * clamped to what is left. */
	picker_start("/capture", "", nullptr, nullptr);
	TEST_ASSERT_TRUE(picker_add(&picker, "a.rec", 1, false));
	picker_show(&picker, &font, 0xffff, 0x0000, 80, 30);
	picker_select(&picker, 9);
	TEST_ASSERT_EQUAL(1, picker.selected);
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_DELETE));
	TEST_ASSERT_EQUAL(PICKER_DELETE, picker_type("Y"));
}

/* The file manager: everything at once, rename by path, the caller's key. */
static void
test_picker_manager(void)
{
	static const struct picker_wants wants = {
		.hint = "Enter: send / open   S: send straight",
		.hint2 = "R: rename / move   Del: delete   Esc: close",
		.here = "Receive files here", .create = "New folder...",
		.rename = true, .other = 's',
	};
	char path[PICKER_TEXT];

	picker_begin(&picker, "/download", &wants);
	TEST_ASSERT_TRUE(picker_add(&picker, "notes.txt", 310, false));
	TEST_ASSERT_TRUE(picker_add(&picker, "old", 0, true));
	picker_show(&picker, &font, 0xffff, 0x0000, 80, 30);
	/* here, new, "..", old/, notes.txt: the files are listed. */
	TEST_ASSERT_EQUAL(5, picker.count);
	TEST_ASSERT_EQUAL_STRING("notes.txt", picker.entries[4].name);
	TEST_ASSERT_EQUAL(5 + 4, picker.overlay.rows);	/* two hint lines */

	/* Neither letter means anything on the rows that aren't files. */
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type("rs"));
	TEST_ASSERT_FALSE(picker.renaming);
	/* On a folder: no "other", but it can be renamed. */
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_END));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_UP));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type("s"));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type("R"));
	TEST_ASSERT_TRUE(picker.renaming);
	TEST_ASSERT_EQUAL_STRING("/download/old", picker.text);
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_ESCAPE));
	TEST_ASSERT_FALSE(picker.renaming);

	/* On the file: S is the caller's. */
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_END));
	TEST_ASSERT_EQUAL(PICKER_OTHER, picker_type("S"));
	TEST_ASSERT_EQUAL(4, picker.selected);

	/* R: its path, to edit. Enter with nothing changed is nothing. */
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type("r"));
	TEST_ASSERT_EQUAL_STRING("/download/notes.txt", picker.text);
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_ENTER));
	TEST_ASSERT_FALSE(picker.renaming);

	/* A new last part renames; letters are text now, not commands,
	 * and a second slash in a row isn't taken. */
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type("r"));
	for (int i = 0; i < 9; i++)
		TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_BACKSPACE));
	TEST_ASSERT_EQUAL_STRING("/download/", picker.text);
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type("/rs*.txt"));
	TEST_ASSERT_EQUAL_STRING("/download/rs.txt", picker.text);
	TEST_ASSERT_EQUAL(PICKER_RENAME, picker_press(KEY_ENTER));
	TEST_ASSERT_EQUAL_STRING("/download/rs.txt", picker_text(&picker));
	picker_path(&picker, (int)picker.selected, path, sizeof(path));
	TEST_ASSERT_EQUAL_STRING("/download/notes.txt", path);

	/* A different folder moves; a trailing slash is dropped; what
	 * isn't a path from the root is not accepted. */
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type("r"));
	for (int i = 0; i < 19; i++)
		(void)picker_press(KEY_BACKSPACE);
	TEST_ASSERT_EQUAL_STRING("", picker.text);
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type("notes.txt"));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_ENTER));
	TEST_ASSERT_TRUE(picker.renaming);
	for (int i = 0; i < 9; i++)
		(void)picker_press(KEY_BACKSPACE);
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type("/old/notes.txt/"));
	TEST_ASSERT_EQUAL(PICKER_RENAME, picker_press(KEY_ENTER));
	TEST_ASSERT_EQUAL_STRING("/old/notes.txt", picker_text(&picker));

	/* Without `rename` and `other` the letters do nothing. */
	picker_start("/download", "", nullptr, nullptr);
	TEST_ASSERT_TRUE(picker_add(&picker, "notes.txt", 310, false));
	picker_show(&picker, &font, 0xffff, 0x0000, 80, 30);
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_press(KEY_DOWN));
	TEST_ASSERT_EQUAL(PICKER_STAY, picker_type("rs"));
	TEST_ASSERT_FALSE(picker.renaming);
}

/* More entries than fit: the list scrolls, and past 64 they're dropped. */
static void
test_picker_long(void)
{
	char name[16];

	picker_start("/capture", "", nullptr, nullptr);
	for (unsigned i = 0; i < 70; i++) {
		snprintf(name, sizeof(name), "%04u.rec", i);
		(void)picker_add(&picker, name, i, false);
	}
	TEST_ASSERT_TRUE(picker.more);
	TEST_ASSERT_EQUAL(PICKER_MAX, picker.count);	/* ".." + 63 */
	picker_show(&picker, &font, 0xffff, 0x0000, 80, 24);
	TEST_ASSERT_EQUAL(PICKER_LIST + 3, picker.overlay.rows);
	TEST_ASSERT_EQUAL(0, picker.top);
	(void)picker_press(KEY_END);
	TEST_ASSERT_EQUAL(PICKER_MAX - 1, picker.selected);
	TEST_ASSERT_EQUAL(PICKER_MAX - PICKER_LIST, picker.top);
	(void)picker_press(KEY_PAGE_UP);
	TEST_ASSERT_EQUAL(PICKER_MAX - 1 - PICKER_LIST, picker.selected);
	TEST_ASSERT_EQUAL(picker.selected, picker.top);
}

/* Version 11 (before "Replay newlines"): kept, the new field defaulted. */
static void
test_settings_upgrade_v11(void)
{
	uint8_t raw[sizeof(struct settings)];
	struct settings old, upgraded;

	settings_defaults(&old);
	old.status_line = STATUS_PEEK_TOP;
	old.profiler_bar = 1;
	make_record(raw, &old, 11, offsetof(struct settings, profiler_bar) + 1);
	TEST_ASSERT_TRUE(settings_upgrade(&upgraded, raw));
	TEST_ASSERT_TRUE(settings_valid(&upgraded));
	TEST_ASSERT_EQUAL(STATUS_PEEK_TOP, upgraded.status_line);
	TEST_ASSERT_EQUAL(1, upgraded.profiler_bar);
	TEST_ASSERT_EQUAL(NEWLINES_AS_IS, upgraded.replay_newlines);
}

/* A release build's Resolution page has no overclocked rows at all. */
static void
test_resolution_release(void)
{
	videomode_offer_overclock(false);
	/* The slot table is the program's, not the test's: an earlier
	 * test's overclocked slot would still be in it. */
	for (unsigned id = VIDEO_MODE_MONITOR_0; id < VIDEO_MODE_COUNT; id++)
		video_mode_define(id, 0, 0, false);
	press(KEY_ENTER, 0);		/* Display, on Resolution */
	press(KEY_ENTER, 0);		/* its page */
	TEST_ASSERT_EQUAL(PAGE_RESOLUTION, setup.page);
	TEST_ASSERT_TRUE(on_screen("Fixed modes"));
	TEST_ASSERT_TRUE(on_screen("1024x576 @ 53 Hz"));
	TEST_ASSERT_FALSE(on_screen("overclock"));
	/* Stepping through every mode never lands on one either. */
	for (unsigned i = 0; i < VIDEO_MODE_COUNT; i++) {
		press(KEY_DOWN, 0);
		TEST_ASSERT_FALSE(video_mode_overclocked(
		    setup.work.resolution));
	}
}

int
main(void)
{
	UNITY_BEGIN();
	RUN_TEST(test_tools_menu);
	RUN_TEST(test_hotkey_slots);
	RUN_TEST(test_picker);
	RUN_TEST(test_picker_folder);
	RUN_TEST(test_picker_new_folder);
	RUN_TEST(test_picker_delete);
	RUN_TEST(test_picker_manager);
	RUN_TEST(test_picker_long);
	RUN_TEST(test_hotkey_matching);
	RUN_TEST(test_hotkeys_page);
	RUN_TEST(test_short_screen_scrolls);
	RUN_TEST(test_settings_upgrade);
	RUN_TEST(test_settings_upgrade_v11);
	RUN_TEST(test_settings_upgrade_v12);
	RUN_TEST(test_settings_upgrade_modes);
	RUN_TEST(test_comms_page);
	RUN_TEST(test_settings_crc);
	RUN_TEST(test_navigation_and_values);
	RUN_TEST(test_monitor_modes);
	RUN_TEST(test_toggles_and_actions);
	RUN_TEST(test_exit_prompt);
	RUN_TEST(test_settings_same);
	RUN_TEST(test_emulation_presets);
	RUN_TEST(test_answerback_editing);
	RUN_TEST(test_size_resolution);
	RUN_TEST(test_trial_modes);
	RUN_TEST(test_board_ports);
	RUN_TEST(test_monitor_words);
	RUN_TEST(test_resolution_page);
	RUN_TEST(test_resolution_release);
	RUN_TEST(test_scheme_preview);
	RUN_TEST(test_rehome);
	RUN_TEST(test_term_configure);
	RUN_TEST(test_base16);
	RUN_TEST(test_card_lists);
	return UNITY_END();
}
