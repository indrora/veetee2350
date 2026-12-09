/*
 * card.c — SET-UP's "Printer and card" page: files on the SD card.
 *
 * Screenshots, the printer (what a host prints lands in a file), the
 * session capture, and how a replayed file's newlines are treated. The
 * values say where each file goes, since that is the question the
 * setting raises. (The card's fonts and schemes are chosen on the
 * Display page: they are a font and a scheme first, and on a card
 * second.)
 *
 * Layering: private to lib/setup; one of the pages setup.c lists.
 */
#include "card.h"

#include <stdio.h>

static const struct setup_line lines[] = {
	{ITEM_SCREENSHOT, "Screenshot format"},
	{ITEM_PRINTER, "Printer"},
	{ITEM_CAPTURE, "Capture"},
	{ITEM_NEWLINES, "Replay newlines"},
};

static void
format(const struct setup *setup, unsigned item, char *out, size_t len)
{
	const struct settings *work = &setup->work;

	switch (item) {
	case ITEM_SCREENSHOT:
		snprintf(out, len, "%s", work->screenshot_format == SHOT_QOI ?
		    "QOI  (/screens/NNNN.qoi, small)" :
		    "BMP  (/screens/NNNN.bmp, opens anywhere)");
		break;
	case ITEM_PRINTER:
		snprintf(out, len, "%s", work->printer ?
		    "on: SD card  (/print/NNNN.txt)" : "off");
		break;
	case ITEM_CAPTURE:
		snprintf(out, len, "%s", work->capture ?
		    "on: SD card  (/capture/NNNN.rec, ttyrec)" : "off");
		break;
	case ITEM_NEWLINES: {
		static const char *const choices[NEWLINES_COUNT] = {
			[NEWLINES_AS_IS] = "as in the file",
			[NEWLINES_RAW] = "LF -> CR LF in raw files",
			[NEWLINES_ALL] = "LF -> CR LF in all files",
		};
		snprintf(out, len, "%s",
		    choices[work->replay_newlines % NEWLINES_COUNT]);
		break;
	}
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
	case ITEM_SCREENSHOT:
		work->screenshot_format = (uint8_t)setup_cycle(
		    work->screenshot_format, SHOT_COUNT, step);
		break;
	case ITEM_PRINTER:
		work->printer = !work->printer;
		break;
	case ITEM_CAPTURE:
		work->capture = !work->capture;
		break;
	case ITEM_NEWLINES:
		work->replay_newlines = (uint8_t)setup_cycle(
		    work->replay_newlines, NEWLINES_COUNT, step);
		break;
	default:
		break;
	}
}

const struct setup_page_def setup_card_page = {
	.title = "Printer and card",
	.note = "Files go to the SD card.",
	.count = sizeof(lines) / sizeof(lines[0]),
	.lines = lines,
	.format = format,
	.change = change,
};
