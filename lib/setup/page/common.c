/*
 * common.c — the helpers SET-UP's pages share (common.h): putting text
 * on the grid, the body's rows and its scrolling, stepping a value, and
 * finding the font and scheme being edited among the built-ins and the
 * card's.
 *
 * Layering: private to lib/setup; pure, as the rest of the module is.
 */
#include "common.h"

#include <string.h>

/*
 * The font being edited, as an index into built-ins followed by card
 * fonts; -1 for a card font that isn't on this card (or no card).
 */
int
setup_work_font_index(const struct setup *setup)
{
	const char *name = setup->work.font;
	const struct font_builtin *builtin = font_builtin_find(name);
	size_t prefix = strlen(SETTINGS_CARD_PREFIX);

	if (builtin != nullptr)
		return (int)(builtin - font_builtins);
	if (strncmp(name, SETTINGS_CARD_PREFIX, prefix) != 0)
		return 0;	/* unknown built-in: the default is used */
	for (unsigned i = 0; i < setup->card.font_count; i++)
		if (strcmp(setup->card.fonts[i].name, name + prefix) == 0)
			return (int)(font_builtin_count + i);
	return -1;
}

/* Cell size of the font being edited (the default's if unavailable). */
void
setup_work_cell(const struct setup *setup, unsigned *width, unsigned *height)
{
	int index = setup_work_font_index(setup);

	if (index >= (int)font_builtin_count) {
		const struct setup_card_font *card =
		    &setup->card.fonts[index - (int)font_builtin_count];
		*width = card->width;
		*height = card->height;
	} else {
		font_builtin_cell(&font_builtins[index < 0 ? 0 : index], width,
		    height);
	}
}

/* Index into built-in schemes followed by card schemes; -1: missing. */
int
setup_work_scheme_index(const struct setup *setup)
{
	const char *file = setup->work.scheme_file;

	if (file[0] == '\0')
		return setup->work.scheme % SCHEME_COUNT;
	for (unsigned i = 0; i < setup->card.scheme_count; i++)
		if (strcmp(setup->card.schemes[i], file) == 0)
			return (int)(SCHEME_COUNT + i);
	return -1;
}

/* --- drawing ---------------------------------------------------------- */

void
setup_put(struct setup *setup, unsigned row, unsigned col, const char *text,
    uint16_t fg, uint16_t bg)
{
	struct grid *grid = setup->grid;

	if (row >= grid->rows)
		return;
	struct cell *cells = grid_row(grid, row);
	for (; *text != '\0' && col < grid->cols; text++, col++)
		cells[col] = grid_make_cell(font_glyph_for(setup->font,
		    (uint8_t)*text), fg, bg, 0);
}

void
setup_fill_row(struct setup *setup, unsigned row, uint16_t fg, uint16_t bg)
{
	grid_clear_span(setup->grid, row, 0, setup->grid->cols,
	    grid_make_cell(font_glyph_for(setup->font, ' '), fg, bg, 0));
}

/*
 * Layout: title on row 0, a note on row 1 when there's room (28+ rows),
 * then the items, then a help line and a message line at the bottom.
 * Items that don't fit scroll: the window follows the selection, and
 * '^' / 'v' in column 1 say there's more above or below. (SET-UP used
 * to lay every item out at once and assumed 24 rows were enough; at 23
 * items the help line had already fallen off an 80x24 screen.)
 */
unsigned
setup_list_top(const struct setup *setup)
{
	return setup->grid->rows >= 28 ? FIRST_ROW : 1;
}

unsigned
setup_list_rows(const struct setup *setup)
{
	return setup->grid->rows - setup_list_top(setup) - 2;
}

/* Keep `selected` inside the window [*scroll, *scroll + rows). */
void
setup_follow(unsigned selected, unsigned count, unsigned rows, unsigned *scroll)
{
	if (count <= rows)
		*scroll = 0;
	else if (selected < *scroll)
		*scroll = selected;
	else if (selected >= *scroll + rows)
		*scroll = selected - rows + 1;
}

void
setup_draw_more_marks(struct setup *setup, unsigned scroll, unsigned count)
{
	unsigned top = setup_list_top(setup), rows = setup_list_rows(setup);

	if (scroll > 0)
		setup_put(setup, top, 1, "^", DIM_FG, MENU_BG);
	if (scroll + rows < count)
		setup_put(setup, top + rows - 1, 1, "v", DIM_FG, MENU_BG);
}

/*
 * `text`, wrapped at spaces into rows [first, end) from LABEL_COL to one
 * short of the right edge. A word is never split (one longer than a row
 * is cut off by put). If the rows run out, the last ends in "...".
 */
unsigned
setup_draw_wrapped(struct setup *setup, const char *text, unsigned first,
    unsigned end)
{
	unsigned width = setup->grid->cols - LABEL_COL - 1;
	unsigned row = first;
	char line[96];

	if (width > sizeof(line) - 1)
		width = sizeof(line) - 1;
	for (; row < end && *text != '\0'; row++) {
		size_t used = 0;

		for (;;) {
			size_t word = strcspn(text, " ");
			size_t gap = used > 0 ? 1 : 0;

			if (word == 0 || (used > 0 && used + gap + word > width))
				break;
			if (word > width)
				word = width;	/* alone on its row, cut */
			if (gap)
				line[used++] = ' ';
			memcpy(line + used, text, word);
			used += word;
			text += strcspn(text, " ");
			text += strspn(text, " ");
		}
		line[used] = '\0';
		if (row + 1 == end && *text != '\0') {
			/* More to say and nowhere to say it. */
			if (used + 4 > width)
				used = width - 4;
			memcpy(line + used, " ...", 5);
		}
		setup_put(setup, row, LABEL_COL, line, DIM_FG, MENU_BG);
	}
	return row;
}

/* --- editing ---------------------------------------------------------- */

/*
 * Step `value` by +-1 within [0, count), wrapping. (Signed on purpose: an
 * earlier unsigned version computed (unsigned)-1 % 5 == 0, so "Left" did
 * nothing for 5-entry lists. Caught by test_setup.)
 */
unsigned
setup_cycle(unsigned value, unsigned count, int step)
{
	int next = (int)value + step;

	while (next < 0)
		next += (int)count;
	return (unsigned)next % count;
}
