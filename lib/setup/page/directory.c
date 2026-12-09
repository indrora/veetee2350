/*
 * directory.c — SET-UP's directory page.
 *
 * SET-UP was one list of 30 lines; by the time the serial line's six
 * settings joined it, it scrolled on most screens. The split follows the
 * VT420/VT520's Set-Up Directory: the directory is where you start and
 * where Esc brings you back. Its lines are the pages (each with what's
 * on it, in brief) and the actions: save, recall, defaults, reset, exit.
 *
 * Layering: private to lib/setup; one of the pages setup.c lists.
 */
#include "directory.h"

#include <stdio.h>

#include "term.h"
#include "video_modes.h"
#include "videomode.h"

static const struct setup_line lines[] = {
	{ITEM_PAGE_DISPLAY, "Display..."},
	{ITEM_PAGE_TERMINAL, "Terminal..."},
	{ITEM_PAGE_COMMS, "Communications..."},
	{ITEM_PAGE_CARD, "Printer and card..."},
	{ITEM_HOTKEYS, "Hotkeys..."},
	{ITEM_SAVE, "Save settings          (S)"},
	{ITEM_RECALL, "Recall saved settings  (R)"},
	{ITEM_DEFAULTS, "Factory defaults       (D)"},
	{ITEM_RESET, "Reset terminal"},
	{ITEM_SAVE_EXIT, "Save and exit          (F4)"},
	{ITEM_EXIT, "Exit SET-UP            (F3 / Esc)"},
};

/* The directory shows what's on each page, in brief. */
static void
format(const struct setup *setup, unsigned item, char *out, size_t len)
{
	const struct settings *work = &setup->work;
	const struct video_mode *mode = video_mode(work->resolution);

	switch (item) {
	case ITEM_PAGE_DISPLAY:
		snprintf(out, len, "%s, %s", mode->name,
		    setup_work_font_index(setup) < (int)font_builtin_count &&
		    setup_work_font_index(setup) >= 0 ?
		    font_builtins[setup_work_font_index(setup)].name :
		    work->font);
		break;
	case ITEM_PAGE_TERMINAL:
		snprintf(out, len, "%s",
		    term_emulations[work->emulation % EMU_COUNT].name);
		break;
	case ITEM_PAGE_COMMS:
		settings_line_summary(work, out, (unsigned)len);
		break;
	default:
		out[0] = '\0';
		break;
	}
}

/* The page a directory entry opens (PAGE_DIRECTORY if it opens none). */
static enum setup_page
page_opened_by(unsigned item)
{
	switch (item) {
	case ITEM_PAGE_DISPLAY:		return PAGE_DISPLAY;
	case ITEM_PAGE_TERMINAL:	return PAGE_TERMINAL;
	case ITEM_PAGE_COMMS:		return PAGE_COMMS;
	case ITEM_PAGE_CARD:		return PAGE_CARD;
	case ITEM_HOTKEYS:		return PAGE_HOTKEYS;
	default:			return PAGE_DIRECTORY;
	}
}

/*
 * Enter: open the entry's page, or hand its action to the app. Left and
 * Right do nothing here (no `change`): nothing on this page has a value.
 */
static enum setup_action
activate(struct setup *setup, unsigned item)
{
	switch (item) {
	case ITEM_PAGE_DISPLAY:
	case ITEM_PAGE_TERMINAL:
	case ITEM_PAGE_COMMS:
	case ITEM_PAGE_CARD:
	case ITEM_HOTKEYS:
		setup_open_page(setup, page_opened_by(item));
		return SETUP_NONE;
	case ITEM_SAVE:
		return SETUP_SAVE;
	case ITEM_RECALL:
		return SETUP_RECALL;
	case ITEM_DEFAULTS:
		return SETUP_DEFAULTS;
	case ITEM_RESET:
		return SETUP_RESET_TERMINAL;
	case ITEM_SAVE_EXIT:
		return SETUP_SAVE_EXIT;
	case ITEM_EXIT:
		return setup_exit(setup);
	default:
		return SETUP_NONE;
	}
}

const struct setup_page_def setup_directory_page = {
	.title = nullptr,
	.note = "Enter: open a page.  Esc on a page comes back here.",
	.help = "Up/Down select  Enter open  S save  F4 save & exit",
	.count = sizeof(lines) / sizeof(lines[0]),
	.lines = lines,
	.format = format,
	.activate = activate,
};
