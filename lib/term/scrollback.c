/*
 * scrollback.c -- see scrollback.h for the layout and the rules.
 */
#include "scrollback.h"

#include <string.h>

#define SLOT_HEADER	(sizeof(struct scrollback_line) + sizeof(struct cell))

void
scrollback_init(struct scrollback *scrollback, void *memory, size_t bytes)
{
	memset(scrollback, 0, sizeof(*scrollback));
	if (memory == nullptr || ((uintptr_t)memory & 3) != 0)
		return;
	scrollback->memory = memory;
	scrollback->bytes = bytes;
}

void
scrollback_clear(struct scrollback *scrollback, unsigned cols)
{
	scrollback->head = 0;
	scrollback->count = 0;
	scrollback->capacity = 0;
	if (scrollback->memory == nullptr || cols == 0)
		return;
	if (cols > GRID_MAX_COLS)
		cols = GRID_MAX_COLS;
	scrollback->cols = (uint16_t)cols;
	scrollback->stride = (uint32_t)(SLOT_HEADER +
	    cols * sizeof(struct cell));
	scrollback->capacity = (uint32_t)(scrollback->bytes /
	    scrollback->stride);
}

static uint8_t *
slot_at(const struct scrollback *scrollback, uint32_t slot)
{
	return scrollback->memory + (size_t)slot * scrollback->stride;
}

void
scrollback_push(struct scrollback *scrollback, const struct cell *cells,
    unsigned cols, uint8_t row_attr, struct cell blank)
{
	if (scrollback->capacity == 0 || cols == 0)
		return;
	if (cols > scrollback->cols)
		cols = scrollback->cols;

	/*
	 * Trim the run of identical cells at the end. Compared whole
	 * (glyph, attributes, both colours), so putting `fill` back is
	 * exact, whatever the tail was: erased cells, written spaces on a
	 * coloured bar, a row of dashes.
	 */
	struct cell fill = cells[cols - 1];
	unsigned used = cols - 1;
	while (used > 0 && memcmp(&cells[used - 1], &fill, sizeof(fill)) == 0)
		used--;
	if ((fill.attr & CELL_GRAPHIC) != 0)
		fill = blank;

	uint8_t *slot = slot_at(scrollback, scrollback->head);
	struct scrollback_line line = {
		.used = (uint16_t)used,
		.width = (uint16_t)cols,
		.row_attr = row_attr,
	};
	struct cell *stored = (struct cell *)(slot + SLOT_HEADER);

	memcpy(slot, &line, sizeof(line));
	memcpy(slot + sizeof(line), &fill, sizeof(fill));
	memcpy(stored, cells, used * sizeof(struct cell));
	/* A tile index means nothing once the pool has moved on. */
	for (unsigned col = 0; col < used; col++)
		if ((cells[col].attr & CELL_GRAPHIC) != 0)
			stored[col] = blank;

	scrollback->head = (scrollback->head + 1) % scrollback->capacity;
	if (scrollback->count < scrollback->capacity)
		scrollback->count++;
	scrollback->pushed++;
}

bool
scrollback_read(const struct scrollback *scrollback, unsigned back,
    struct cell *out, unsigned cols, uint8_t *row_attr, struct cell blank)
{
	if (back >= scrollback->count)
		return false;

	/* head is one past the newest; capacity is added so the
	 * subtraction can't go below zero before the modulo. */
	uint32_t slot_index = (scrollback->head + scrollback->capacity - 1 -
	    back) % scrollback->capacity;
	const uint8_t *slot = slot_at(scrollback, slot_index);
	struct scrollback_line line;
	struct cell fill;

	memcpy(&line, slot, sizeof(line));
	memcpy(&fill, slot + sizeof(line), sizeof(fill));

	unsigned used = line.used < cols ? line.used : cols;
	unsigned width = line.width < cols ? line.width : cols;

	memcpy(out, slot + SLOT_HEADER, used * sizeof(struct cell));
	for (unsigned col = used; col < width; col++)
		out[col] = fill;
	for (unsigned col = width; col < cols; col++)
		out[col] = blank;
	if (row_attr != nullptr)
		*row_attr = line.row_attr;
	return true;
}
