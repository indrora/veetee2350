/*
 * display.c — SET-UP's Display page: what the picture is made of.
 *
 * Its settings, and under them (where the screen has the rows) a sample
 * of the colour scheme, the selected video mode's timing, and what the
 * monitor says of itself. Enter on Resolution opens the Resolution page
 * (resolution.c); Left and Right there still step through the modes.
 *
 * Layering: private to lib/setup; one of the pages setup.c lists.
 */
#include "display.h"

#include <stdio.h>
#include <string.h>

#include "build.h"
#include "resolution.h"
#include "video_modes.h"
#include "videomode.h"

static const char *const cursor_names[] = {"block", "underline", "bar"};

static const struct setup_line lines[] = {
	{ITEM_RESOLUTION, "Resolution"},
	{ITEM_FONT, "Font"},
	{ITEM_SIZE, "Terminal size"},
	{ITEM_SCHEME, "Colour scheme"},
	{ITEM_CURSOR, "Cursor"},
	{ITEM_BLINK, "Cursor blink"},
	{ITEM_STATUS, "Status line"},
	{ITEM_PEEK, "Peek time"},
	{ITEM_PROFILER, "Profiler bar"},
};

static void
format(const struct setup *setup, unsigned item, char *out, size_t len)
{
	const struct settings *work = &setup->work;
	const struct video_mode *mode = video_mode(work->resolution);
	unsigned width, height;

	switch (item) {
	case ITEM_RESOLUTION:
		snprintf(out, len, "%s%s", mode->name,
		    work->resolution == setup->running_resolution ? "" :
		    setup_mode_on_trial(setup) ?
		    video_mode_overclocked(work->resolution) ?
		    "  (overclock; asks to keep)" :
		    (setup->range_modes >> work->resolution & 1u) != 0 ?
		    "  (out of its range; asks to keep)" :
		    "  (restarts, then asks to keep)" :
		    "  (restarts when saved)");
		break;
	case ITEM_FONT: {
		unsigned cols, rows;
		int index = setup_work_font_index(setup);
		if (index < 0) {
			snprintf(out, len, "%s  (not on this card)",
			    work->font);
			break;
		}
		setup_work_cell(setup, &width, &height);
		setup_grid_for_cell(width, height, SIZE_FULL, mode->width,
		    mode->height, &cols, &rows);
		snprintf(out, len, "%s  (%ux%u cell, up to %ux%u)",
		    index < (int)font_builtin_count ?
		    font_builtins[index].name : work->font, width, height, cols,
		    rows);
		break;
	}
	case ITEM_SIZE: {
		unsigned cols, rows;
		setup_work_cell(setup, &width, &height);
		bool clamped = setup_grid_for_cell(width, height,
		    work->term_size, mode->width, mode->height, &cols, &rows);
		const struct settings_size *want =
		    &settings_sizes[work->term_size % SIZE_COUNT];
		if (want->cols == 0)
			snprintf(out, len, "full screen (%ux%u)", cols, rows);
		else if (clamped)
			snprintf(out, len, "%ux%u -> %ux%u (doesn't fit)",
			    want->cols, want->rows, cols, rows);
		else
			snprintf(out, len, "%ux%u", cols, rows);
		break;
	}
	case ITEM_SCHEME:
		if (work->scheme_file[0] == '\0')
			snprintf(out, len, "%s",
			    settings_scheme_name(work->scheme));
		else
			snprintf(out, len, "%s  (base16, %s)",
			    work->scheme_file,
			    setup_work_scheme_index(setup) < 0 ?
			    "not on this card" : "card");
		break;
	case ITEM_CURSOR:
		snprintf(out, len, "%s", cursor_names[work->cursor_shape % 3]);
		break;
	case ITEM_BLINK:
		snprintf(out, len, "%s", work->cursor_blink ? "on" : "off");
		break;
	case ITEM_STATUS: {
		static const char *const modes[STATUS_MODE_COUNT] = {
			[STATUS_HIDDEN] = "hidden  (lights in the corner)",
			[STATUS_BOTTOM] = "bottom  (a row of its own)",
			[STATUS_TOP] = "top  (a row of its own)",
			[STATUS_PEEK_BOTTOM] = "peek, bottom  (slides up on news)",
			[STATUS_PEEK_TOP] = "peek, top  (slides down on news)",
		};
		snprintf(out, len, "%s",
		    modes[work->status_line % STATUS_MODE_COUNT]);
		break;
	}
	case ITEM_PEEK:
		snprintf(out, len, "%u seconds",
		    settings_peek_seconds[work->peek_time %
		    SETTINGS_PEEK_TIMES]);
		break;
	case ITEM_PROFILER:
		snprintf(out, len, "%s",
		    work->profiler_bar == PROFILER_ON ?
		    "on  (cycles a line vs. budget, top of screen)" :
		    work->profiler_bar == PROFILER_DEBUG ?
		    (VEETEE_DEBUG_BUILD ? "debug builds  (this is one: on)" :
		    "debug builds  (off here)") : "off");
		break;
	default:
		out[0] = '\0';
		break;
	}
}

static void
change(struct setup *setup, unsigned item, int step)
{
	struct settings *work = &setup->work;

	switch (item) {
	case ITEM_RESOLUTION: {
		/*
		 * In SET-UP's order, not storage order: the fixed modes,
		 * then the ones made for this monitor (videomode.h).
		 */
		uint8_t ids[VIDEO_MODE_COUNT];
		unsigned count = video_mode_list(ids);
		unsigned at = 0;
		for (unsigned i = 0; i < count; i++)
			if (ids[i] == work->resolution)
				at = i;
		settings_set_mode(work, ids[setup_cycle(at, count, step)]);
		break;
	}
	case ITEM_FONT: {
		unsigned total = font_builtin_count + setup->card.font_count;
		int current = setup_work_font_index(setup);
		unsigned index = current < 0 ? 0 :
		    setup_cycle((unsigned)current, total, step);
		if (index < font_builtin_count)
			snprintf(work->font, sizeof(work->font), "%s",
			    font_builtins[index].name);
		else
			snprintf(work->font, sizeof(work->font), "%s%s",
			    SETTINGS_CARD_PREFIX,
			    setup->card.fonts[index - font_builtin_count].name);
		break;
	}
	case ITEM_SIZE:
		work->term_size = (uint8_t)setup_cycle(work->term_size,
		    SIZE_COUNT, step);
		break;
	case ITEM_SCHEME: {
		unsigned total = SCHEME_COUNT + setup->card.scheme_count;
		int current = setup_work_scheme_index(setup);
		unsigned index = current < 0 ? 0 :
		    setup_cycle((unsigned)current, total, step);
		if (index < SCHEME_COUNT) {
			work->scheme = (uint8_t)index;
			work->scheme_file[0] = '\0';
		} else {
			snprintf(work->scheme_file, sizeof(work->scheme_file),
			    "%s", setup->card.schemes[index - SCHEME_COUNT]);
		}
		break;
	}
	case ITEM_CURSOR:
		work->cursor_shape = (uint8_t)setup_cycle(work->cursor_shape, 3,
		    step);
		break;
	case ITEM_BLINK:
		work->cursor_blink = !work->cursor_blink;
		break;
	case ITEM_STATUS:
		work->status_line = (uint8_t)setup_cycle(work->status_line,
		    STATUS_MODE_COUNT, step);
		break;
	case ITEM_PEEK:
		work->peek_time = (uint8_t)setup_cycle(work->peek_time,
		    SETTINGS_PEEK_TIMES, step);
		break;
	case ITEM_PROFILER:
		work->profiler_bar = (uint8_t)setup_cycle(work->profiler_bar,
		    PROFILER_MODES, step);
		break;
	default:
		break;
	}
}

static enum setup_action
activate(struct setup *setup, unsigned item)
{
	if (item == ITEM_RESOLUTION)
		/* Enter lists the modes; Left and Right still step. */
		setup_open_page(setup, PAGE_RESOLUTION);
	else
		change(setup, item, +1);
	return SETUP_NONE;
}

/*
 * The colour scheme's sample: PREVIEW_ROWS rows from `row`, a column
 * in from the label so its background shows as a block. A shell prompt,
 * a compiler's complaints and a listing, in the colours a terminal
 * gives them (ANSI 2 green, 4 blue, 1 red, 3 yellow, 6 cyan), then all
 * sixteen as swatches with their numbers.
 */
#define PREVIEW_ROWS	4
#define PREVIEW_WIDTH	58

static uint16_t
rgb565(const uint8_t rgb[3])
{
	return grid_rgb565(rgb[0], rgb[1], rgb[2]);
}

static void
draw_preview(struct setup *setup, unsigned row)
{
	const struct setup_colours *c = &setup->preview;
	uint16_t fg = rgb565(c->fg), bg = rgb565(c->bg);
	unsigned left = LABEL_COL, width = PREVIEW_WIDTH;
	static const struct {
		uint8_t		row, col;
		int8_t		ansi;		/* -1: the default foreground */
		const char	*text;
	} words[] = {
		{0, 1, 2, "you@veetee"}, {0, 11, -1, ":"}, {0, 12, 4, "~/src"},
		{0, 17, -1, "$ make"},
		{1, 1, -1, "term.c:42:"}, {1, 12, 1, "error:"},
		{1, 19, -1, "no such thing;"}, {1, 34, 3, "warning:"},
		{1, 43, -1, "nor this"},
		{2, 1, 4, "docs/"}, {2, 8, 2, "build.sh"}, {2, 18, 6, "link ->"},
		{2, 26, -1, "notes.txt"}, {2, 37, 5, "image.png"},
		{2, 48, 8, "# dim"},
	};

	if (left + width > (unsigned)setup->grid->cols - 1)
		width = (unsigned)setup->grid->cols - 1 - left;
	for (unsigned i = 0; i < PREVIEW_ROWS; i++)
		grid_clear_span(setup->grid, row + i, left, left + width,
		    grid_make_cell(font_glyph_for(setup->font, ' '), fg, bg,
		    0));
	for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
		if (words[i].col + strlen(words[i].text) > width)
			continue;	/* a narrow screen: whole words only */
		setup_put(setup, row + words[i].row, left + words[i].col,
		    words[i].text, words[i].ansi < 0 ? fg :
		    rgb565(c->ansi[words[i].ansi]), bg);
	}
	/* The sixteen: three cells each, its number in black or white,
	 * whichever is further from it. */
	for (unsigned i = 0; i < 16 && 1 + 3 * (i + 1) <= width; i++) {
		const uint8_t *rgb = c->ansi[i];
		bool dark = rgb[0] * 3u + rgb[1] * 6u + rgb[2] < 1280u;
		char number[4];

		snprintf(number, sizeof(number), "%2u ", i);
		setup_put(setup, row + 3, left + 1 + 3 * i, number,
		    dark ? 0xffff : 0x0000, rgb565(rgb));
	}
}

/*
 * Under the Display page's settings, what the monitor lists: what the
 * resolution setting's "asks to keep" is judged against. Only where the
 * whole list of settings fits with a blank row to spare; a scrolled
 * page has no "under" (first > end then, and nothing below fits).
 */
static void
draw_below(struct setup *setup, unsigned first, unsigned end)
{
	/* First the colour scheme's sample, if there's room for all of
	 * it; the monitor's words take what is left. */
	if (setup->preview_shown && first + PREVIEW_ROWS <= end) {
		draw_preview(setup, first);
		first += PREVIEW_ROWS + 1;
	}
	/* Then the selected video mode's timing: two rows of it on a wide
	 * screen, three on a narrow one. */
	if (first + TIMING_ROWS <= end) {
		char timing[200];

		setup_format_timing(setup->work.resolution, timing,
		    sizeof(timing));
		first = setup_draw_wrapped(setup, timing, first,
		    first + TIMING_ROWS) + 1;
	}
	if (setup->monitor != nullptr && first < end)
		setup_draw_wrapped(setup, setup->monitor, first, end);
}

const struct setup_page_def setup_display_page = {
	.title = "Display",
	.note = "Resolution: Enter for the list.  Font, size, colours: reset.",
	.count = sizeof(lines) / sizeof(lines[0]),
	.lines = lines,
	.format = format,
	.change = change,
	.activate = activate,
	.draw_below = draw_below,
};
