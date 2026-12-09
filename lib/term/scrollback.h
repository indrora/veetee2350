/*
 * scrollback.h -- the lines that have scrolled off the top of the screen.
 *
 * Layering: pure module. It is a ring of lines in memory the caller
 * hands it, and knows nothing about where that memory is. On the RP2350
 * Pi Console it is 3 MiB of the PSRAM (lib/hal/coldmem.h), which is why
 * the rules below are what they are; in the host tests it is an array.
 *
 * The memory is COLD (STYLE.md, section 6): slow, and unreachable while
 * the flash is being written. So nothing here is ever given to the
 * renderer. A line is copied in when it leaves the screen and copied out
 * again, into an ordinary SRAM grid, when somebody pages back to look
 * (term_scrollback_view). Core 0, thread code only.
 *
 * Layout. Every line has a slot of the same size, so line N is found by
 * arithmetic and the ring never fragments:
 *
 *	struct scrollback_line	8 bytes: how much of the slot is used
 *	struct cell fill	what the trimmed tail was made of
 *	struct cell cells[cols]	the line, left to right
 *
 * `cols` is the widest the screen can get with the font in use, set by
 * scrollback_clear (a DECCOLM switch to 132 columns must still fit a
 * slot). A line is stored trimmed: the run of identical cells at its
 * end (the erased part, on nearly every line of ordinary text) is kept
 * once, as `fill`, and not written. That is not for the space, which
 * the fixed slots spend anyway, but for the time: a slot is a kilobyte
 * of PSRAM at 128 columns, and a typical line touches a third of it.
 *
 * What a stored cell means. Cells are render-ready (grid.h): a glyph
 * index into the font in use and colours already RGB565. History is
 * therefore only good for the font and colour scheme it was written
 * with, and the terminal clears it when either changes (term.c). A
 * Sixel graphic cell points at a tile in a pool that recycles them, so
 * graphic cells are stored as blanks: pictures do not survive into the
 * history yet.
 */
#ifndef TERM_SCROLLBACK_H
#define TERM_SCROLLBACK_H

#include <stddef.h>
#include <stdint.h>

#include "grid.h"

struct scrollback_line {
	uint16_t	used;		/* cells stored, from the left */
	uint16_t	width;		/* the screen's columns when it left */
	uint8_t		row_attr;	/* enum row_attr */
	uint8_t		spare[3];
};
static_assert(sizeof(struct scrollback_line) == 8);

struct scrollback {
	uint8_t		*memory;	/* nullptr: no scrollback */
	size_t		 bytes;
	uint32_t	 stride;	/* bytes per slot */
	uint32_t	 capacity;	/* slots */
	uint32_t	 head;		/* the slot the next line goes in */
	uint32_t	 count;		/* lines held */
	/*
	 * Lines ever pushed (wraps). A view that is `n` lines back adds
	 * the change in this to `n` to stay on the same text while the
	 * host goes on printing.
	 */
	uint32_t	 pushed;
	uint16_t	 cols;		/* the widest line a slot holds */
};

/*
 * Use `bytes` at `memory` (4-byte aligned; nullptr or too little: no
 * scrollback, and every call below is a harmless no). Empty and holding
 * nothing until scrollback_clear gives it a width.
 */
void	scrollback_init(struct scrollback *scrollback, void *memory,
	    size_t bytes);

/* Forget every line, and size the slots for lines up to `cols` wide. */
void	scrollback_clear(struct scrollback *scrollback, unsigned cols);

/*
 * Add a line as the newest, dropping the oldest if the ring is full.
 * `cells` is `cols` cells (more than the slot width: clipped). Graphic
 * cells are stored as `blank`.
 */
void	scrollback_push(struct scrollback *scrollback,
	    const struct cell *cells, unsigned cols, uint8_t row_attr,
	    struct cell blank);

/*
 * Copy out the line `back` lines before the newest (0: the newest) as
 * `cols` cells: what was stored, then its fill out to the width it had,
 * then `blank`. False (and `out` untouched) if there is no such line.
 */
bool	scrollback_read(const struct scrollback *scrollback, unsigned back,
	    struct cell *out, unsigned cols, uint8_t *row_attr,
	    struct cell blank);

#endif /* TERM_SCROLLBACK_H */
