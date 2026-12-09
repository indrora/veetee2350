/*
 * setup.c — SET-UP screen: the frame round its pages.
 *
 * What is here: the public API (setup.h), the table of pages, the parts
 * of the screen every page has (title row, note, help and message
 * lines), the drawing and walking of a page that is a list of settings,
 * and leaving ("Save changes?").
 *
 * What is not: any one setting. Each page is a file in page/, described
 * by a `struct setup_page_def` (page/common.h, which also explains the
 * split); this file calls through that and knows no item but by number.
 *
 * Drawing is plain ASCII on purpose: SET-UP must be readable in every
 * built-in font, and some (Not Jam Casual 10) have nothing beyond ASCII.
 */
#include "setup.h"

#include <stdio.h>
#include <string.h>

#include "page/card.h"
#include "page/common.h"
#include "page/comms.h"
#include "page/directory.h"
#include "page/display.h"
#include "page/hotkeys.h"
#include "page/resolution.h"
#include "page/terminal.h"

bool
setup_grid_for(const struct font_builtin *builtin, unsigned size,
    unsigned width, unsigned height, unsigned *cols, unsigned *rows)
{
	unsigned cell_w, cell_h;

	font_builtin_cell(builtin, &cell_w, &cell_h);
	return setup_grid_for_cell(cell_w, cell_h, size, width, height, cols,
	    rows);
}

bool
setup_grid_for_cell(unsigned cell_w, unsigned cell_h, unsigned size,
    unsigned width, unsigned height, unsigned *cols, unsigned *rows)
{
	const struct settings_size *want = &settings_sizes[size % SIZE_COUNT];

	*cols = width / cell_w;
	*rows = height / cell_h;
	if (*cols > GRID_MAX_COLS)
		*cols = GRID_MAX_COLS;
	if (*rows > GRID_MAX_ROWS)
		*rows = GRID_MAX_ROWS;
	if (want->cols == 0)
		return false;
	bool clamped = want->cols > *cols || want->rows > *rows;
	if (want->cols < *cols)
		*cols = want->cols;
	if (want->rows < *rows)
		*rows = want->rows;
	return clamped;
}

/* --- pages ------------------------------------------------------------ */

static const struct setup_page_def *const pages[PAGE_COUNT] = {
	[PAGE_DIRECTORY] = &setup_directory_page,
	[PAGE_DISPLAY] = &setup_display_page,
	[PAGE_TERMINAL] = &setup_terminal_page,
	[PAGE_COMMS] = &setup_comms_page,
	[PAGE_CARD] = &setup_card_page,
	[PAGE_HOTKEYS] = &setup_hotkeys_page,
	[PAGE_RESOLUTION] = &setup_resolution_page,
};

/* Where `item` is on the current page's list; -1 if it isn't there. */
static int
page_index(const struct setup *setup, unsigned item)
{
	const struct setup_page_def *page = pages[setup->page % PAGE_COUNT];

	for (unsigned i = 0; i < page->count; i++)
		if (page->lines[i].item == item)
			return (int)i;
	return -1;
}

/*
 * The page that lists `item`, whichever page is open (common.h says why
 * it is asked this way); nullptr for an item on no page. An item is on
 * one page only, so the first found is the one. At most the 40 lines
 * there are, on a key press: not worth a table to keep in step.
 */
static const struct setup_page_def *
item_owner(unsigned item)
{
	for (unsigned page = 0; page < PAGE_COUNT; page++)
		for (unsigned i = 0; i < pages[page]->count; i++)
			if (pages[page]->lines[i].item == item)
				return pages[page];
	return nullptr;
}

/* Change the selected item's value by `step` (+1 / -1). */
static void
change_value(struct setup *setup, int step)
{
	const struct setup_page_def *owner = item_owner(setup->selected);

	if (owner != nullptr && owner->change != nullptr)
		owner->change(setup, setup->selected, step);
}

/* Enter on the selected item: its page's say, or else a step forward. */
static enum setup_action
activate(struct setup *setup)
{
	const struct setup_page_def *owner = item_owner(setup->selected);

	if (owner != nullptr && owner->activate != nullptr)
		return owner->activate(setup, setup->selected);
	change_value(setup, +1);
	return SETUP_NONE;
}

void
setup_open_page(struct setup *setup, enum setup_page page)
{
	unsigned from = setup->page;

	setup->page = page;
	setup->scroll = 0;
	setup->hotkey_selected = 0;
	if (page == PAGE_DIRECTORY) {
		/* Back on the entry that opened the page we came from. */
		static const uint8_t entry[PAGE_COUNT] = {
			[PAGE_DIRECTORY] = ITEM_PAGE_DISPLAY,
			[PAGE_DISPLAY] = ITEM_PAGE_DISPLAY,
			[PAGE_TERMINAL] = ITEM_PAGE_TERMINAL,
			[PAGE_COMMS] = ITEM_PAGE_COMMS,
			[PAGE_CARD] = ITEM_PAGE_CARD,
			[PAGE_HOTKEYS] = ITEM_HOTKEYS,
			[PAGE_RESOLUTION] = ITEM_PAGE_DISPLAY,
		};
		setup->selected = entry[from % PAGE_COUNT];
	} else if (pages[page]->count > 0) {
		setup->selected = pages[page]->lines[0].item;
	}
}

/* --- drawing ---------------------------------------------------------- */

/*
 * Layout: title on row 0, a note on row 1 when there's room (28+ rows),
 * then the page's body, then a help line and a message line at the
 * bottom (setup_list_top, setup_list_rows). A list that doesn't fit
 * scrolls: the window follows the selection.
 */
void
setup_draw(struct setup *setup)
{
	struct grid *grid = setup->grid;
	unsigned top = setup_list_top(setup), rows = setup_list_rows(setup);
	const struct setup_page_def *page = pages[setup->page % PAGE_COUNT];
	char value[64];

	for (unsigned row = 0; row < grid->rows; row++)
		setup_fill_row(setup, row, MENU_FG, MENU_BG);

	setup_fill_row(setup, 0, TITLE_FG, TITLE_BG);
	snprintf(value, sizeof(value), "VeeTee 2350 SET-UP%s%s",
	    page->title != nullptr ? ": " : "",
	    page->title != nullptr ? page->title : "");
	setup_put(setup, 0, 1, value, TITLE_FG, TITLE_BG);
	/* The card status moves right of a long title. */
	setup_put(setup, 0,
	    strlen(value) + 3 > 30 ? (unsigned)strlen(value) + 3 : 30,
	    setup->storage, TITLE_FG, TITLE_BG);
	if (grid->cols >= 80)
		setup_put(setup, 0, grid->cols - 21, "BOOTSEL / F3: leave",
		    TITLE_FG, TITLE_BG);
	if (top > 1)
		setup_put(setup, 1, LABEL_COL, page->note, DIM_FG, MENU_BG);

	if (page->draw != nullptr) {
		page->draw(setup);
	} else {
		int at = page_index(setup, setup->selected);
		setup_follow(at < 0 ? 0 : (unsigned)at, page->count, rows,
		    &setup->scroll);
		for (unsigned i = setup->scroll;
		    i < page->count && i < setup->scroll + rows; i++) {
			unsigned item = page->lines[i].item;
			bool selected = item == setup->selected;
			uint16_t fg = selected ? MENU_BG : MENU_FG;
			uint16_t bg = selected ? MENU_FG : MENU_BG;
			unsigned row = top + i - setup->scroll;

			if (selected) {
				grid_clear_span(grid, row, LABEL_COL - 1,
				    grid->cols - 2, grid_make_cell(
				    font_glyph_for(setup->font, ' '), fg, bg,
				    0));
			}
			setup_put(setup, row, LABEL_COL, page->lines[i].label,
			    fg, bg);
			page->format(setup, item, value, sizeof(value));
			setup_put(setup, row, VALUE_COL, value, fg, bg);
		}
		setup_draw_more_marks(setup, setup->scroll, page->count);
		if (page->draw_below != nullptr)
			page->draw_below(setup, top + page->count + 1,
			    top + rows);
	}

	unsigned help_row = grid->rows - 2;
	const char *help = setup->editing ?
	    "Type the answerback; Enter or Esc to finish." :
	    setup->capturing ?
	    "Press the new key.  Esc: cancel" :
	    page->help != nullptr ? page->help :
	    /* F3 is in the title bar; 64 columns don't fit both here. */
	    "Up/Down  Left/Right change  Esc back  S save  F4 save&exit";
	setup_put(setup, help_row, LABEL_COL, help, DIM_FG, MENU_BG);
	setup_put(setup, help_row + 1, LABEL_COL, setup->message, TITLE_BG,
	    MENU_BG);
}

void
setup_catalogue(struct setup *setup, const struct setup_catalogue *card)
{
	setup->card = *card;
	setup_draw(setup);
}

void
setup_storage(struct setup *setup, const char *text)
{
	snprintf(setup->storage, sizeof(setup->storage), "%s", text);
	setup_draw(setup);
}

void
setup_message(struct setup *setup, const char *text)
{
	snprintf(setup->message, sizeof(setup->message), "%s", text);
	setup_draw(setup);
}

void
setup_begin(struct setup *setup, const struct settings *current,
    struct grid *grid, const struct font *font, unsigned running_resolution)
{
	memset(setup, 0, sizeof(*setup));
	setup->work = *current;
	setup->baseline = *current;
	setup->grid = grid;
	setup->font = font;
	setup->running_resolution = running_resolution;
	setup->page = PAGE_DIRECTORY;
	setup->selected = ITEM_PAGE_DISPLAY;
	setup->ports[LINE_USB] = "USB  (VeeTee line)";
	setup->ports[LINE_UART] = "UART  (header pins 8 TX, 10 RX)";
	setup_draw(setup);
}

void
setup_set_ports(struct setup *setup, const char *uart, const char *uart2)
{
	setup->ports[LINE_UART] = uart;
	setup->ports[LINE_UART2] = uart2;
	setup_draw(setup);
}

void
setup_set_preview(struct setup *setup, const struct setup_colours *colours)
{
	setup->preview_shown = colours != nullptr;
	if (colours != nullptr)
		setup->preview = *colours;
	setup_draw(setup);
}

void
setup_rehome(struct setup *setup, struct grid *grid, const struct font *font)
{
	setup->grid = grid;
	setup->font = font;
	setup_draw(setup);
}

void
setup_set_edid(struct setup *setup, const struct edid_info *edid)
{
	setup->edid = edid;
	setup_draw(setup);
}

void
setup_set_monitor(struct setup *setup, const char *text)
{
	setup->monitor = text;
	setup_draw(setup);
}

/* --- changes, saving, leaving ------------------------------------------ */

bool
setup_dirty(const struct setup *setup)
{
	return !settings_same(&setup->work, &setup->baseline);
}

bool
setup_dirty_reset(const struct setup *setup)
{
	return setup->work.resolution != setup->baseline.resolution;
}

void
setup_set_trial_modes(struct setup *setup, uint32_t modes)
{
	setup->trial_modes = modes;
	setup_draw(setup);
}

void
setup_set_range_modes(struct setup *setup, uint32_t modes)
{
	setup->range_modes = modes;
	setup_draw(setup);
}

void
setup_set_failed_modes(struct setup *setup, uint32_t modes)
{
	setup->failed_modes = modes;
	setup_draw(setup);
}

bool
setup_mode_on_trial(const struct setup *setup)
{
	return setup->work.resolution != setup->running_resolution &&
	    (setup->trial_modes >> setup->work.resolution & 1u) != 0;
}

void
setup_saved(struct setup *setup)
{
	setup->baseline = setup->work;
}

/*
 * Leaving with unsaved changes asks first, rather than saving them
 * (which this used to do for a new resolution, as the restart needed
 * it) or dropping them unasked. N means "as if never here": nothing is
 * applied, nothing written, no restart. The question goes in the
 * message line; the next key answers it (confirm_key).
 */
enum setup_action
setup_exit(struct setup *setup)
{
	if (!setup_dirty(setup))
		return SETUP_EXIT;
	setup->confirming = true;
	snprintf(setup->message, sizeof(setup->message), "%s",
	    setup_dirty_reset(setup) ?
	    "Save changes and restart? Y: yes  N: discard  Esc: back" :
	    "Save changes? Y: yes  N: discard  Esc: back");
	setup_draw(setup);
	return SETUP_NONE;
}

/* The key after "Save changes?": Y or F4, N, or back to the menu. */
static enum setup_action
confirm_key(struct setup *setup, const struct key_event *key)
{
	bool plain = key->code == KEY_CHAR && key->mods == 0;

	setup->confirming = false;
	setup->message[0] = '\0';
	if (key->code == KEY_F4 || (plain && (key->byte == 'y' ||
	    key->byte == 'Y')))
		return SETUP_SAVE_EXIT;
	if (plain && (key->byte == 'n' || key->byte == 'N'))
		return SETUP_DISCARD;
	setup_draw(setup);
	return SETUP_NONE;
}

enum setup_action
setup_key(struct setup *setup, const struct key_event *key)
{
	enum setup_action action = SETUP_NONE;

	if (setup->confirming)
		return confirm_key(setup, key);
	if (setup->editing)
		return setup_terminal_edit_key(setup, key);
	/* F3 leaves and F4 saves and leaves from any page. */
	if (!setup->capturing && key->code == KEY_F3)
		return setup_exit(setup);
	if (!setup->capturing && key->code == KEY_F4)
		return SETUP_SAVE_EXIT;

	const struct setup_page_def *page = pages[setup->page % PAGE_COUNT];

	/* A page that isn't a list of settings takes the rest itself. */
	if (page->key != nullptr) {
		action = page->key(setup, key);
		setup_draw(setup);
		return action;
	}

	int at = page_index(setup, setup->selected);

	setup->message[0] = '\0';
	switch (key->code) {
	case KEY_UP:
		setup->selected = page->lines[setup_cycle(
		    at < 0 ? 0 : (unsigned)at, page->count, -1)].item;
		break;
	case KEY_DOWN:
	case KEY_TAB:
		setup->selected = page->lines[at < 0 ? 0 :
		    setup_cycle((unsigned)at, page->count, +1)].item;
		break;
	case KEY_LEFT:
		change_value(setup, -1);
		break;
	case KEY_RIGHT:
		change_value(setup, +1);
		break;
	case KEY_ENTER:
		action = activate(setup);
		break;
	case KEY_ESCAPE:
		/* Esc backs out a level: a page to the directory, the
		 * directory out of SET-UP. */
		if (setup->page != PAGE_DIRECTORY)
			setup_open_page(setup, PAGE_DIRECTORY);
		else
			action = setup_exit(setup);
		break;
	case KEY_CHAR:
		if (key->mods != 0)
			break;		/* Alt+s isn't "save" */
		switch (key->byte) {
		case ' ':
			if (setup->selected < ITEM_SETTINGS_END &&
			    setup->selected != ITEM_ANSWERBACK)
				change_value(setup, +1);
			break;
		case 's': case 'S':
			action = SETUP_SAVE;
			break;
		case 'r': case 'R':
			action = SETUP_RECALL;
			break;
		case 'd': case 'D':
			action = SETUP_DEFAULTS;
			break;
		default:
			break;
		}
		break;
	default:
		break;
	}
	setup_draw(setup);
	return action;
}
