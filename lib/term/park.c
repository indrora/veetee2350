/*
 * park.c -- move the terminal's big memory out of SRAM and back (term.h,
 * "Parking").
 *
 * Layering: part of the pure term module. It knows nothing of PSRAM:
 * the cold store is two function pointers (struct term_cold), which on
 * the RP2350 Pi Console are hal/coldmem.h's and in the host tests are
 * malloc and free with a counter on them.
 *
 * What is big, and so what moves (measured on hw2, devlog 053):
 *
 *	primary cells	cols * rows * 8 bytes	19 KB at 80x30, 49 KB
 *	alternate cells	the same		at 128x48
 *	Sixel tile pool	up to the budget	256 KB
 *
 * What stays: libvterm's own state (small, and full of pointers into
 * itself), the font (the About screen draws with it), and the
 * scrollback ring, which is in the cold store already.
 *
 * Why free and malloc again, rather than keep the SRAM and lend it out:
 * the borrower wants one block of a size of its own choosing, and three
 * blocks of ours are not that. The heap is the thing that can make one
 * out of them. The price is that the blocks may come back at other
 * addresses, so every pointer to them is rewritten here -- there are
 * exactly four (two grids' `cells`, the pool, and the renderer's copy
 * of the pool pointer) and no cell holds a pointer: a graphic cell's
 * tile is an index.
 *
 * Why unpark can count on its mallocs: between park and unpark nothing
 * of the terminal's allocates (it is not fed, term.h), so once the
 * borrower has freed what it took the heap is as park left it, and the
 * holes the blocks came out of are still there. But malloc does not
 * know which hole was whose, so the ORDER matters: the pool, much the
 * biggest, is taken first. Taken last it failed on hw2 every time --
 * the pool did not come back, though 285 KB were free: a grid had been
 * put in its hole (devlog 053). The grids are the terminal, though,
 * and the pool only its pictures: if the grids then can't be had, the
 * pool is given up and they are tried again without it, and the
 * pictures are dropped as they are when a font change squeezes the
 * pool out (graphics_release).
 */
#include <stdlib.h>
#include <string.h>

#include "term.h"

/* Slots in term_park.cold[]. */
enum {
	PARK_PRIMARY,
	PARK_ALTERNATE,
	PARK_POOL,
};
static_assert(PARK_POOL + 1 == TERM_PARK_BLOCKS);

/* The cell storage of a grid, in bytes (0: it has none). */
static size_t
grid_bytes(const struct grid *grid)
{
	if (grid->cells == nullptr)
		return 0;
	return (size_t)grid->cols * grid->rows * sizeof(struct cell);
}

static void
release_all(struct term_park *park, const struct term_cold *cold)
{
	for (unsigned block = 0; block < TERM_PARK_BLOCKS; block++) {
		if (park->cold[block] != nullptr)
			cold->release(park->cold[block]);
		park->cold[block] = nullptr;
		park->bytes[block] = 0;
	}
}

bool
term_park(struct term *term, struct term_park *park,
    const struct term_cold *cold)
{
	struct graphics *graphics = &term->graphics;
	void *warm[TERM_PARK_BLOCKS] = {
		[PARK_PRIMARY] = term->primary.cells,
		[PARK_ALTERNATE] = term->alternate.cells,
		[PARK_POOL] = graphics->pool,
	};

	memset(park, 0, sizeof(*park));
	park->bytes[PARK_PRIMARY] = grid_bytes(&term->primary);
	park->bytes[PARK_ALTERNATE] = grid_bytes(&term->alternate);
	park->bytes[PARK_POOL] = graphics->pool != nullptr ?
	    graphics->pool_bytes : 0;

	/*
	 * All the cold memory first: if any of it can't be had, nothing
	 * has moved yet and the terminal is untouched.
	 */
	for (unsigned block = 0; block < TERM_PARK_BLOCKS; block++) {
		if (park->bytes[block] == 0)
			continue;
		park->cold[block] = cold->alloc(park->bytes[block]);
		if (park->cold[block] == nullptr) {
			release_all(park, cold);
			return false;
		}
	}

	/* The renderer first: it must not be left holding a freed pool. */
	if (term->render != nullptr) {
		park->tiles_shown = term->render->tiles != nullptr;
		term->render->tiles = nullptr;
	}
	for (unsigned block = 0; block < TERM_PARK_BLOCKS; block++) {
		if (park->bytes[block] == 0)
			continue;
		memcpy(park->cold[block], warm[block], park->bytes[block]);
		free(warm[block]);
	}
	term->primary.cells = nullptr;
	term->alternate.cells = nullptr;
	graphics->pool = nullptr;
	park->parked = true;
	return true;
}

/*
 * The pool didn't come back: blank the cells that showed its tiles and
 * carry on without one, as graphics_release leaves things. (Not that
 * function itself: it returns at once when there is no pool, and there
 * is none.)
 */
static void
drop_pictures(struct term *term)
{
	struct grid *grids[2] = {&term->primary, &term->alternate};
	struct cell blank = grid_make_cell(term->space_glyph,
	    term->default_fg, term->default_bg, CELL_ERASED);

	for (unsigned i = 0; i < 2; i++) {
		struct grid *grid = grids[i];

		if (grid->cells == nullptr)
			continue;
		for (unsigned row = 0; row < grid->rows; row++) {
			struct cell *cells = grid_row(grid, row);

			for (unsigned col = 0; col < grid->cols; col++)
				if (cells[col].attr & CELL_GRAPHIC)
					cells[col] = blank;
		}
	}
	term->graphics.pool_bytes = 0;
	graphics_reset(term);
}

/*
 * Both grids or neither: with one back and one not, the terminal is
 * neither parked nor usable. False, with nothing held, if either can't
 * be had; the park is intact and the caller may free something and try
 * again.
 */
static bool
alloc_grids(const struct term_park *park, struct cell **primary,
    struct cell **alternate)
{
	*primary = *alternate = nullptr;
	if (park->bytes[PARK_PRIMARY] != 0 &&
	    (*primary = malloc(park->bytes[PARK_PRIMARY])) == nullptr)
		return false;
	if (park->bytes[PARK_ALTERNATE] != 0 &&
	    (*alternate = malloc(park->bytes[PARK_ALTERNATE])) == nullptr) {
		free(*primary);
		*primary = nullptr;
		return false;
	}
	return true;
}

bool
term_unpark(struct term *term, struct term_park *park,
    const struct term_cold *cold)
{
	struct graphics *graphics = &term->graphics;
	struct cell *primary = nullptr;
	struct cell *alternate = nullptr;
	uint8_t *pool = nullptr;

	if (!park->parked)
		return true;

	/* Biggest first (the file's comment), then the grids. */
	if (park->bytes[PARK_POOL] != 0)
		pool = malloc(park->bytes[PARK_POOL]);
	if (!alloc_grids(park, &primary, &alternate)) {
		/* Not with the pool held. Without it, then. */
		free(pool);
		pool = nullptr;
		if (!alloc_grids(park, &primary, &alternate))
			return false;
	}
	if (primary != nullptr)
		memcpy(primary, park->cold[PARK_PRIMARY],
		    park->bytes[PARK_PRIMARY]);
	if (alternate != nullptr)
		memcpy(alternate, park->cold[PARK_ALTERNATE],
		    park->bytes[PARK_ALTERNATE]);
	term->primary.cells = primary;
	term->alternate.cells = alternate;

	if (park->bytes[PARK_POOL] != 0) {
		graphics->pool = pool;
		if (pool == nullptr) {
			drop_pictures(term);
		} else {
			memcpy(graphics->pool, park->cold[PARK_POOL],
			    park->bytes[PARK_POOL]);
			if (term->render != nullptr && park->tiles_shown)
				term->render->tiles = graphics->pool;
		}
	}

	release_all(park, cold);
	park->parked = false;
	return true;
}
