/*
 * common.h — what SET-UP's pages share: the shape of a page, the menu's
 * colours and columns, and the drawing and stepping helpers.
 *
 * Layering: private to lib/setup. setup.c (the frame: title, help line,
 * key dispatch) and the files in page/ include it; nothing outside the
 * module does. The public face of SET-UP is still setup.h alone.
 *
 * How the split works (setup.c was one 1765-line file before it):
 *
 *   setup.c          the public API, the table of pages, the frame round
 *                    a page, and the keys every list page shares.
 *   page/<page>.c    one page each: its lines, how each line's value
 *                    reads (`format`), how Left/Right change it
 *                    (`change`), and anything only that page does.
 *   page/common.c    the helpers below.
 *
 * A page describes itself with one `struct setup_page_def`. Most pages
 * are a list of lines and leave `draw` and `key` empty: setup.c draws
 * and walks the list. Hotkeys and Resolution are not lists of settings
 * and supply both.
 */
#ifndef SETUP_PAGE_COMMON_H
#define SETUP_PAGE_COMMON_H

#include <stddef.h>
#include <stdint.h>

#include "setup.h"

/* Menu colours: VT-style light text on blue, selection inverted. */
#define MENU_FG		grid_rgb565(230, 230, 230)
#define MENU_BG		grid_rgb565(16, 40, 120)
#define TITLE_FG	grid_rgb565(16, 40, 120)
#define TITLE_BG	grid_rgb565(255, 210, 0)
#define DIM_FG		grid_rgb565(150, 170, 220)

#define LABEL_COL	3
#define VALUE_COL	22
#define FIRST_ROW	2

/* One line of a list page: which item it is and what it is called. */
struct setup_line {
	uint8_t		 item;		/* enum setup_item */
	const char	*label;
};

/*
 * A page. Every pointer but `title`'s may be nullptr, meaning "nothing
 * special": see each member.
 *
 * `format`, `change` and `activate` are handed the item rather than
 * reading setup->selected, and setup.c picks the page by *which page
 * lists the item*, not by which page is open: the two only differ when
 * something sets `selected` by hand (test_setup does), and then the
 * item's own page must still answer, as it did when all of this was two
 * switches over every item.
 */
struct setup_page_def {
	const char	*title;		/* after "VeeTee 2350 SET-UP: " */
	const char	*note;		/* row 1, when there's room */
	const char	*help;		/* nullptr: a list's help */
	unsigned	 count;		/* lines; 0 if it has `draw` */
	const struct setup_line *lines;
	/* The text shown for an item's value ("" if it has none). */
	void		(*format)(const struct setup *setup, unsigned item,
			    char *out, size_t len);
	/* Left / Right / Space: step the item's value by +-1. */
	void		(*change)(struct setup *setup, unsigned item,
			    int step);
	/* Enter on an item. nullptr: the same as change(+1). */
	enum setup_action (*activate)(struct setup *setup, unsigned item);
	/*
	 * More to draw under the list, in rows [first, end): `first` is
	 * one blank row below the last line. Called on every draw; when
	 * the list scrolls, first > end and there is no "under".
	 */
	void		(*draw_below)(struct setup *setup, unsigned first,
			    unsigned end);
	/* A page that isn't a list draws its body and takes its keys. */
	void		(*draw)(struct setup *setup);
	enum setup_action (*key)(struct setup *setup,
			    const struct key_event *key);
};

/* Open `page` on its first line; the directory remembers its entry. */
void	setup_open_page(struct setup *setup, enum setup_page page);

/*
 * Drawing. Plain ASCII on purpose: SET-UP must be readable in every
 * built-in font, and some (Not Jam Casual 10) have nothing beyond ASCII.
 */
void	setup_put(struct setup *setup, unsigned row, unsigned col,
	    const char *text, uint16_t fg, uint16_t bg);
void	setup_fill_row(struct setup *setup, unsigned row, uint16_t fg,
	    uint16_t bg);
/*
 * `text`, wrapped at spaces into rows [first, end); returns the row
 * after the last one written.
 */
unsigned setup_draw_wrapped(struct setup *setup, const char *text,
	    unsigned first, unsigned end);

/* The rows a page's body has: its first row, and how many. */
unsigned setup_list_top(const struct setup *setup);
unsigned setup_list_rows(const struct setup *setup);
/* Keep `selected` inside the window [*scroll, *scroll + rows). */
void	setup_follow(unsigned selected, unsigned count, unsigned rows,
	    unsigned *scroll);
/* '^' and 'v' in column 1 where a list of `count` runs off the body. */
void	setup_draw_more_marks(struct setup *setup, unsigned scroll,
	    unsigned count);

/* Step `value` by +-1 within [0, count), wrapping. */
unsigned setup_cycle(unsigned value, unsigned count, int step);

/*
 * The font and scheme being edited, as indices into the built-ins
 * followed by the card's; -1 for one that isn't on this card.
 */
int	setup_work_font_index(const struct setup *setup);
void	setup_work_cell(const struct setup *setup, unsigned *width,
	    unsigned *height);
int	setup_work_scheme_index(const struct setup *setup);

#endif /* SETUP_PAGE_COMMON_H */
