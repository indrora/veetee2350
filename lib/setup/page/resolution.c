/*
 * resolution.c — SET-UP's Resolution page.
 *
 * Layering: private to lib/setup; one of the pages setup.c lists. It
 * reads the mode table (videomode) and the monitor's EDID (edid), both
 * pure, and changes nothing but work.resolution.
 */
#include "resolution.h"

#include <stdio.h>

#include "video_modes.h"
#include "videomode.h"

/*
 * Video mode `id`'s timing in a line or two, for whoever is arguing
 * with a monitor: frames, lines and pixels a second, then each
 * direction as picture, front porch, sync (with its polarity) and back
 * porch = total, then the system clock the mode runs the chip at (the
 * TMDS bit clock).
 */
void
setup_format_timing(unsigned id, char *out, size_t size)
{
	const struct video_timing *timing = video_mode_timing(id);

	if (timing == nullptr) {
		snprintf(out, size, "Timing: none (not a mode).");
		return;
	}
	unsigned h_total = timing->h_active + timing->h_front +
	    timing->h_sync + timing->h_back;
	/* A whole frame's lines; when interlaced, the Hz are fields. */
	unsigned v_total = video_timing_frame_lines(timing);
	unsigned pixel_khz = timing->bit_clk_khz / 10u;
	unsigned line_hz = pixel_khz * 1000u / h_total;
	unsigned centihertz = video_timing_millihertz(timing) / 10u;

	snprintf(out, size, "Timing: %u.%02u Hz, %u.%u kHz, %u.%02u MHz.  "
	    "H %u fp %u sync %u%c bp %u = %u.  V %u fp %u sync %u%c bp %u = "
	    "%u.  Sysclk %u MHz.",
	    centihertz / 100u, centihertz % 100u,
	    line_hz / 1000u, line_hz / 100u % 10u,
	    pixel_khz / 1000u, pixel_khz / 10u % 100u,
	    timing->h_active, timing->h_front, timing->h_sync,
	    timing->h_positive ? '+' : '-', timing->h_back, h_total,
	    timing->v_active, timing->v_front, timing->v_sync,
	    timing->v_positive ? '+' : '-', timing->v_back, v_total,
	    timing->bit_clk_khz / 1000u);
}

/*
 * Resolution has a page of its own, opened with Enter on the Display
 * page's Resolution line (Left and Right there still step through the
 * modes). Two lists:
 *
 *   Fixed modes         the table in video_modes.h, in SET-UP's order.
 *   The monitor lists   every mode in the EDID, in its order. One we
 *                       made a mode for (a "slot", videomode.h) can be
 *                       chosen; of the others the row says, in words,
 *                       why not. That is arithmetic (videomode_reach),
 *                       not a guess.
 *
 * and on each mode's row what choosing it means: nothing (the monitor
 * lists it), a trial because the monitor doesn't list it or rules it
 * out by its range, or a trial because it overclocks the chip. Under
 * the lists, the selected mode's timing.
 *
 * The selection *is* the setting: Up and Down change work.resolution,
 * as Left and Right do on the Display page. Nothing happens to the
 * picture until it is saved.
 *
 * The rows are worked out afresh for each draw and each key, from the
 * mode table and the EDID; a row is three bytes, and its words are
 * only made when it is drawn.
 */
enum res_kind {
	RES_BLANK,
	RES_HEAD_FIXED,
	RES_HEAD_EDID,
	RES_NO_EDID,		/* "no EDID was read" */
	RES_MODE,		/* a mode that can be chosen: `id` */
	RES_LISTED,		/* an EDID entry without one: `listed` */
};

struct res_row {
	uint8_t		kind;		/* enum res_kind */
	uint8_t		id;		/* RES_MODE */
	uint8_t		listed;		/* RES_LISTED: index in edid->modes */
};

#define RES_ROWS_MAX	(VIDEO_MODE_FIXED_COUNT + EDID_MAX_MODES + \
			    VIDEO_MONITOR_SLOTS + 4)
#define RES_NAME_COL	(LABEL_COL + 2)
/*
 * Where a row's second half starts: clear of the longest mode name
 * ("800x600 @ 60 Hz (reduced blanking)", 34) where the screen is wide
 * enough to have the whole note as well (80 columns), and further left
 * on a narrow one, where the name is cut short instead: the note is
 * the news.
 */
#define RES_NAME_WIDE	36
#define RES_NAME_NARROW	29

static unsigned
resolution_name_width(const struct setup *setup)
{
	return setup->grid->cols >= 80 ? RES_NAME_WIDE : RES_NAME_NARROW;
}

/* The slot holding width x height, or -1. */
static int
slot_with_size(unsigned width, unsigned height)
{
	for (unsigned id = VIDEO_MODE_MONITOR_0; id < VIDEO_MODE_COUNT; id++) {
		const struct video_mode *mode = video_mode(id);
		if (mode->width == width && mode->height == height)
			return (int)id;
	}
	return -1;
}

static bool
fixed_with_size(unsigned width, unsigned height)
{
	for (unsigned id = 0; id < VIDEO_MODE_FIXED_COUNT; id++) {
		const struct video_mode *mode = video_mode(id);
		if (mode->width == width && mode->height == height)
			return true;
	}
	return false;
}

static unsigned
resolution_rows(const struct setup *setup, struct res_row *rows)
{
	const struct edid_info *edid = setup->edid;
	uint32_t shown = 0;		/* bit n: mode n has its row */
	unsigned count = 0;

	rows[count++] = (struct res_row){RES_HEAD_FIXED, 0, 0};
	for (unsigned i = 0; i < VIDEO_MODE_FIXED_COUNT; i++)
		if (video_mode_offered(video_mode_order[i]))
			rows[count++] = (struct res_row){RES_MODE,
			    video_mode_order[i], 0};
	rows[count++] = (struct res_row){RES_BLANK, 0, 0};
	rows[count++] = (struct res_row){RES_HEAD_EDID, 0, 0};
	if (edid == nullptr)
		rows[count++] = (struct res_row){RES_NO_EDID, 0, 0};
	for (unsigned i = 0; edid != nullptr && i < edid->mode_count; i++) {
		const struct edid_mode *listed = &edid->modes[i];
		int slot = listed->interlaced ? -1 :
		    slot_with_size(listed->width, listed->height);

		/* The same size at a second rate is one mode of ours:
		 * its row says "above". */
		if (slot >= 0 && (shown >> slot & 1u) == 0) {
			shown |= 1u << slot;
			rows[count++] = (struct res_row){RES_MODE,
			    (uint8_t)slot, 0};
		} else {
			rows[count++] = (struct res_row){RES_LISTED, 0,
			    (uint8_t)i};
		}
	}
	/* A slot this EDID doesn't account for: the saved mode of
	 * another monitor, or of this one on a day it didn't answer. */
	for (unsigned id = VIDEO_MODE_MONITOR_0; id < VIDEO_MODE_COUNT; id++)
		if (video_mode(id)->width != 0 && (shown >> id & 1u) == 0)
			rows[count++] = (struct res_row){RES_MODE,
			    (uint8_t)id, 0};
	return count;
}

/* The row of the mode being edited (the first mode's, if it has none). */
static unsigned
resolution_selected(const struct setup *setup, const struct res_row *rows,
    unsigned count)
{
	unsigned first = 0;

	for (unsigned i = count; i-- > 0;) {
		if (rows[i].kind != RES_MODE)
			continue;
		if (rows[i].id == setup->work.resolution)
			return i;
		first = i;
	}
	return first;
}

/* What choosing mode `id` means, for its row. */
static void
mode_note(const struct setup *setup, unsigned id, char *out, size_t size)
{
	const struct video_timing *timing = video_mode_timing(id);
	bool trial = (setup->trial_modes >> id & 1u) != 0;

	if (id == setup->running_resolution)
		snprintf(out, size, "in use now");
	else if ((setup->failed_modes >> id & 1u) != 0 && timing != nullptr &&
	    video_timing_overclocked(timing))
		snprintf(out, size, "%u MHz: this chip couldn't hold it",
		    (unsigned)(timing->bit_clk_khz / 1000u));
	else if ((setup->failed_modes >> id & 1u) != 0)
		snprintf(out, size, "failed when last tried");
	else if (timing != nullptr && video_timing_overclocked(timing))
		snprintf(out, size, "overclock, %u MHz: asks to keep",
		    (unsigned)(timing->bit_clk_khz / 1000u));
	else if (trial && timing != nullptr && timing->interlaced)
		snprintf(out, size, "sent as two fields: asks to keep");
	else if (trial && (setup->range_modes >> id & 1u) != 0)
		snprintf(out, size, "outside monitor's range: asks to keep");
	else if (trial)
		snprintf(out, size, "not listed by monitor: asks to keep");
	else
		snprintf(out, size, "listed by the monitor");
}

/* Why a mode the monitor lists has no mode of ours, in words. */
static void
listed_note(const struct setup *setup, const struct edid_mode *listed,
    char *out, size_t size)
{
	unsigned best;

	switch (videomode_reach(setup->edid, listed, &best)) {
	case VIDEOMODE_REACH_TOO_BIG:
		snprintf(out, size, "too big: over %ux%u", VIDEO_MAX_WIDTH,
		    VIDEO_MAX_HEIGHT);
		return;
	case VIDEOMODE_REACH_INTERLACED:
		snprintf(out, size, "interlaced: not sent");
		return;
	case VIDEOMODE_REACH_TOO_SLOW:
		/* The size may still be had, slower than the monitor
		 * says it takes: the fixed list has such. */
		if (best != 0 && fixed_with_size(listed->width,
		    listed->height))
			snprintf(out, size, "%u Hz at most; slower ones in "
			    "Fixed", best);
		else if (best != 0)
			snprintf(out, size, "too slow: %u Hz at most%s",
			    best, videomode_overclock_offered() ?
			    ", overclocked" : "");
		else if (videomode_overclock_offered())
			snprintf(out, size, "too slow, even overclocked");
		else
			snprintf(out, size, "too slow: under %u Hz",
			    VIDEOMODE_MIN_REFRESH);
		return;
	default:
		break;
	}
	if (fixed_with_size(listed->width, listed->height))
		snprintf(out, size, "this size is in Fixed modes");
	else if (slot_with_size(listed->width, listed->height) >= 0)
		snprintf(out, size, "this size is above");
	else
		/* Reachable, yet no slot: its line rate is outside the
		 * range, or all VIDEO_MONITOR_SLOTS were taken. */
		snprintf(out, size, "not made: range, or no room");
}

static void
draw_resolution(struct setup *setup)
{
	struct res_row rows[RES_ROWS_MAX];
	unsigned count = resolution_rows(setup, rows);
	unsigned selected = resolution_selected(setup, rows, count);
	unsigned top = setup_list_top(setup), space = setup_list_rows(setup);
	/* The timing under the list, where that leaves a list. */
	bool timing_shown = space >= TIMING_ROWS + 1 + 8;
	unsigned height = timing_shown ? space - TIMING_ROWS - 1 : space;
	unsigned name_width = resolution_name_width(setup);
	unsigned note_col = RES_NAME_COL + name_width;
	char text[64];

	/*
	 * Only modes can be selected, so the rows between two of them
	 * (headings, and the monitor's modes we have none for) are seen
	 * by being beside one: bring into view what lies before the
	 * selection back to the previous mode, then what lies after it
	 * up to the next, and last the selection itself, which wins when
	 * all of that is more than a screen.
	 */
	unsigned before = selected, after = selected;

	while (before > 0 && rows[before - 1].kind != RES_MODE)
		before--;
	while (after + 1 < count && rows[after + 1].kind != RES_MODE)
		after++;
	setup_follow(before, count, height, &setup->scroll);
	setup_follow(after, count, height, &setup->scroll);
	setup_follow(selected, count, height, &setup->scroll);
	for (unsigned i = setup->scroll; i < count &&
	    i < setup->scroll + height; i++) {
		const struct res_row *entry = &rows[i];
		unsigned row = top + i - setup->scroll;
		bool chosen = i == selected;
		uint16_t fg = chosen ? MENU_BG : MENU_FG;
		uint16_t bg = chosen ? MENU_FG : MENU_BG;

		switch (entry->kind) {
		case RES_HEAD_FIXED:
			setup_put(setup, row, LABEL_COL, "Fixed modes",
			    TITLE_BG, MENU_BG);
			break;
		case RES_HEAD_EDID:
			setup_put(setup, row, LABEL_COL, "EDID modes: what the "
			    "monitor lists", TITLE_BG, MENU_BG);
			break;
		case RES_NO_EDID:
			setup_put(setup, row, RES_NAME_COL, "The monitor gave "
			    "no EDID: nothing to list.", DIM_FG, MENU_BG);
			break;
		case RES_MODE:
			if (chosen)
				grid_clear_span(setup->grid, row,
				    LABEL_COL - 1, setup->grid->cols - 2,
				    grid_make_cell(font_glyph_for(setup->font,
				    ' '), fg, bg, 0));
			snprintf(text, sizeof(text), "%.*s",
			    (int)name_width - 2, video_mode(entry->id)->name);
			setup_put(setup, row, RES_NAME_COL, text, fg, bg);
			mode_note(setup, entry->id, text, sizeof(text));
			setup_put(setup, row, note_col, text, fg, bg);
			break;
		case RES_LISTED: {
			const struct edid_mode *listed =
			    &setup->edid->modes[entry->listed];

			snprintf(text, sizeof(text), "%ux%u%s @ %u Hz",
			    listed->width, listed->height,
			    listed->interlaced ? "i" : "",
			    listed->refresh_hz);
			setup_put(setup, row, RES_NAME_COL, text, DIM_FG,
			    MENU_BG);
			listed_note(setup, listed, text, sizeof(text));
			setup_put(setup, row, note_col, text, DIM_FG, MENU_BG);
			break;
		}
		default:
			break;
		}
	}
	if (setup->scroll > 0)
		setup_put(setup, top, 1, "^", DIM_FG, MENU_BG);
	if (setup->scroll + height < count)
		setup_put(setup, top + height - 1, 1, "v", DIM_FG, MENU_BG);
	if (timing_shown) {
		char timing[200];

		setup_format_timing(setup->work.resolution, timing,
		    sizeof(timing));
		setup_draw_wrapped(setup, timing, top + height + 1,
		    top + space);
	}
}

/* Back to the Display page, on the line that opened this one. */
static void
close_resolution(struct setup *setup)
{
	setup->page = PAGE_DISPLAY;
	setup->scroll = 0;
	setup->selected = ITEM_RESOLUTION;
}

/*
 * A key on the Resolution page. All of them end here: the page has no
 * item list for setup_key's own handling to walk.
 */
static enum setup_action
resolution_key(struct setup *setup, const struct key_event *key)
{
	struct res_row rows[RES_ROWS_MAX];
	unsigned count = resolution_rows(setup, rows);
	unsigned at = resolution_selected(setup, rows, count);
	int step = 0;

	setup->message[0] = '\0';
	switch (key->code) {
	case KEY_UP:
		step = -1;
		break;
	case KEY_DOWN:
	case KEY_TAB:
		step = +1;
		break;
	case KEY_ENTER:
	case KEY_ESCAPE:
	case KEY_LEFT:
		close_resolution(setup);
		break;
	case KEY_CHAR:
		if (key->mods == 0 && (key->byte == 's' || key->byte == 'S'))
			return SETUP_SAVE;
		break;
	default:
		break;
	}
	/* To the next row that is a mode, round the ends. */
	for (unsigned tries = 0; step != 0 && tries < count; tries++) {
		at = setup_cycle(at, count, step);
		if (rows[at].kind == RES_MODE) {
			settings_set_mode(&setup->work, rows[at].id);
			break;
		}
	}
	return SETUP_NONE;
}

const struct setup_page_def setup_resolution_page = {
	.title = "Resolution",
	.note = "Changes when saved: the terminal restarts in the new mode.",
	.help = "Up/Down choose  Enter/Esc back  S save  F4 save&exit",
	.draw = draw_resolution,
	.key = resolution_key,
};
