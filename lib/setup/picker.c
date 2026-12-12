/*
 * picker.c — the file picker (see picker.h).
 */
#include "picker.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static bool
is_root(const char *dir)
{
	return dir[0] == '\0' || strcmp(dir, "/") == 0;
}

void
picker_begin(struct picker *picker, const char *dir,
    const struct picker_wants *wants)
{
	const char *hint = wants->hint != nullptr ? wants->hint : "";
	const char *here = wants->here, *create = wants->create;

	picker->count = 0;
	picker->selected = 0;
	picker->top = 0;
	picker->more = false;
	snprintf(picker->dir, sizeof(picker->dir), "%s", dir);
	snprintf(picker->hint, sizeof(picker->hint), "%s", hint);
	snprintf(picker->here, sizeof(picker->here), "%s",
	    here != nullptr ? here : "");
	snprintf(picker->create, sizeof(picker->create), "%s",
	    create != nullptr ? create : "");
	snprintf(picker->hint2, sizeof(picker->hint2), "%s",
	    wants->hint2 != nullptr ? wants->hint2 : "");
	picker->head = picker->hint2[0] != '\0' ? 2 : 1;
	picker->folders_only = wants->folders_only;
	picker->rename = wants->rename;
	picker->other = wants->other;
	picker->naming = false;
	picker->renaming = false;
	picker->asking = false;
	picker->text[0] = '\0';
	if (picker->here[0] != '\0')
		(void)picker_add(picker, PICKER_HERE, 0, true);
	if (picker->create[0] != '\0')
		(void)picker_add(picker, PICKER_NEW, 0, true);
	if (!is_root(dir))
		(void)picker_add(picker, "..", 0, true);
}

bool
picker_add(struct picker *picker, const char *name, uint32_t size,
    bool dir)
{
	/* A name too long to keep can't be opened by it: leave it out. */
	if (strlen(name) >= PICKER_NAME)
		return true;
	/* Picking a folder: a file can't be the answer. */
	if (picker->folders_only && !dir)
		return true;
	if (picker->count == PICKER_MAX) {
		picker->more = true;
		return false;
	}
	struct picker_entry *entry = &picker->entries[picker->count++];
	snprintf(entry->name, sizeof(entry->name), "%s", name);
	entry->size = size;
	entry->dir = dir;
	return true;
}

/* Where the names that aren't names go: the folder itself, a new one,
 * its parent, then everything else. */
static int
rank(const struct picker_entry *entry)
{
	if (strcmp(entry->name, PICKER_HERE) == 0)
		return 0;
	if (strcmp(entry->name, PICKER_NEW) == 0)
		return 1;
	if (strcmp(entry->name, "..") == 0)
		return 2;
	return 3;
}

/* PICKER_HERE, PICKER_NEW, "..", then directories, then files; by name, ignoring
 * case. */
static int
compare(const void *a, const void *b)
{
	const struct picker_entry *left = a, *right = b;

	if (rank(left) != rank(right))
		return rank(left) - rank(right);
	if (left->dir != right->dir)
		return left->dir ? -1 : 1;
	return strcasecmp(left->name, right->name);
}

/* 310, 12.0K, 4.5M: at most 5 characters. */
static void
size_text(uint32_t size, char *out, size_t len)
{
	if (size < 1000)
		snprintf(out, len, "%lu", (unsigned long)size);
	else if (size < 100u * 1024u)
		snprintf(out, len, "%lu.%luK", (unsigned long)(size / 1024u),
		    (unsigned long)(size % 1024u * 10u / 1024u));
	else if (size < 1000u * 1024u)
		snprintf(out, len, "%luK", (unsigned long)(size / 1024u));
	else
		snprintf(out, len, "%lu.%luM",
		    (unsigned long)(size / (1024u * 1024u)),
		    (unsigned long)(size % (1024u * 1024u) * 10u /
		    (1024u * 1024u)));
}

static void
draw(struct picker *picker)
{
	const struct box *box = &picker->box;
	char title[PICKER_NAME + 16];

	snprintf(title, sizeof(title), "%s%s", picker->dir,
	    picker->more ? " (first 64)" : "");
	box_frame(box, title);
	const unsigned first = 1 + picker->head;	/* the list's first row */
	/* A question or a line being typed takes the hints over: the
	 * keys they name don't apply until it is answered. */
	const char *mode = picker->asking ?
	    "Delete this?   y: delete   any other key: keep" : picker->naming ?
	    "Type a name   Enter: create   Esc: back" : picker->renaming ?
	    "Edit the path   Enter: rename / move   Esc: back" : nullptr;

	(void)box_text(box, 1, 2, box->cols,
	    mode != nullptr ? mode : picker->hint, false);
	if (picker->head == 2 && mode == nullptr)
		(void)box_text(box, 2, 2, box->cols, picker->hint2, false);
	if (picker->count == 0)
		(void)box_text(box, first, 2, box->cols, "(empty)", false);
	for (unsigned i = 0; i < picker->list; i++) {
		unsigned index = picker->top + i;
		if (index >= picker->count)
			break;
		const struct picker_entry *entry = &picker->entries[index];
		bool chosen = index == picker->selected;
		unsigned row = i + first;
		/* The widest thing shown: a label, or the name being typed
		 * after "New folder: " with its cursor. */
		char name[PICKER_NAME + PICKER_COLS];

		box_row(box, row, chosen);
		if (chosen && picker->renaming) {
			/* The path being edited has the whole row, and if
			 * it is longer than that, its end: where the
			 * typing is. */
			size_t len = strlen(picker->text);
			size_t room = box->cols > 12 ? box->cols - 10 : 2;

			snprintf(name, sizeof(name), "To: %s_", picker->text +
			    (len > room ? len - room : 0));
			(void)box_text(box, row, 2, box->cols, name, true);
			continue;
		}
		if (strcmp(entry->name, PICKER_HERE) == 0)
			snprintf(name, sizeof(name), "%s", picker->here);
		else if (strcmp(entry->name, PICKER_NEW) != 0)
			snprintf(name, sizeof(name), "%s%s", entry->name,
			    entry->dir ? "/" : "");
		else if (picker->naming)
			snprintf(name, sizeof(name), "New folder: %.*s_",
			    PICKER_NEW_MAX, picker->text);
		else
			snprintf(name, sizeof(name), "%s", picker->create);
		/* Long names stop short of the size column. */
		(void)box_text(box, row, 2, box->cols - 8, name, chosen);
		if (!entry->dir) {
			char size[8];
			size_text(entry->size, size, sizeof(size));
			box_text_right(box, row, size, 5, chosen);
		}
	}
	/* More above or below: a mark in the border. */
	if (picker->top > 0)
		(void)box_text(box, 0, box->cols - 3, box->cols, "^", false);
	if (picker->top + picker->list < picker->count)
		(void)box_text(box, box->rows - 1, box->cols - 3, box->cols,
		    "v", false);
}

/* Keep the selection on screen. */
static void
follow(struct picker *picker)
{
	if (picker->selected < picker->top)
		picker->top = picker->selected;
	else if (picker->selected >= picker->top + picker->list)
		picker->top = picker->selected + 1 - picker->list;
}

void
picker_show(struct picker *picker, const struct font *font, uint16_t fg,
    uint16_t bg, unsigned cols, unsigned rows)
{
	qsort(picker->entries, picker->count, sizeof(picker->entries[0]),
	    compare);

	/* As tall as the entries need (one row for "(empty)"), up to
	 * PICKER_LIST of them and what the screen has room for. */
	unsigned width = cols < PICKER_COLS ? cols : PICKER_COLS;
	unsigned frame = 2 + picker->head;	/* borders and hints */
	unsigned height = (picker->count > 0 ? picker->count : 1) + frame;
	if (height > PICKER_LIST + frame)
		height = PICKER_LIST + frame;
	if (height > rows)
		height = rows;
	picker->list = height > frame ? height - frame : 1;
	picker->box = (struct box){
		.font = font,
		.cells = picker->cells,
		.stride = width,	/* the overlay's rows are `cols` apart */
		.cols = width,
		.rows = height,
		.fg = fg,
		.bg = bg,
	};
	follow(picker);
	draw(picker);
	picker->overlay = (struct render_overlay){
		.row = (uint8_t)((rows - height) / 2),
		.rows = (uint8_t)height,
		.col = (uint16_t)((cols - width) / 2),
		.cols = (uint16_t)width,
		.cells = picker->cells,
	};
}

/* May `byte` be typed into a folder's name, as its `at`th character? */
static bool
name_char(uint8_t byte, size_t at)
{
	/* Printable ASCII, less what FAT forbids in a name. */
	if (byte < 0x20 || byte > 0x7e || strchr("\\/:*?\"<>|", byte) != nullptr)
		return false;
	/* Not first: a dot (dot names are hidden from the picker, as in
	 * ls) or a space (FAT drops it, and the name isn't what was typed). */
	return at > 0 || (byte != '.' && byte != ' ');
}

/* May `byte` be typed into a path being edited, after `before`? A
 * path is names with slashes between: never two together. */
static bool
path_char(uint8_t byte, char before)
{
	if (byte == '/')
		return before != '/';
	return name_char(byte, 1);
}

/*
 * A key while a line is being typed: the new folder's name, or (rename)
 * an entry's whole path. One line editor for both; they differ in what
 * may be typed and what Enter makes of it. A name is kept short enough
 * that `dir` + "/" + name is still a path the picker can hold
 * (PICKER_NAME).
 */
static int
typing_key(struct picker *picker, const struct key_event *key)
{
	char *text = picker->text;
	size_t len = strlen(text);
	size_t dir_len = strlen(picker->dir);
	size_t room = dir_len + 2 < PICKER_NAME ? PICKER_NAME - dir_len - 2 : 0;
	char old[PICKER_TEXT];

	if (room > PICKER_NEW_MAX)
		room = PICKER_NEW_MAX;
	if (picker->renaming)
		room = PICKER_TEXT - 1;
	switch (key->code) {
	case KEY_ESCAPE:
		/* Back to the list, not out of it. */
		picker->naming = picker->renaming = false;
		break;
	case KEY_BACKSPACE:
		if (len > 0)
			text[len - 1] = '\0';
		break;
	case KEY_CHAR:
		if (len < room && (picker->renaming ?
		    path_char(key->byte, len > 0 ? text[len - 1] : '\0') :
		    name_char(key->byte, len))) {
			text[len] = (char)key->byte;
			text[len + 1] = '\0';
		}
		break;
	case KEY_ENTER:
		/* FAT drops trailing dots and spaces: so do we, first, so
		 * the thing is called what the path says. A path doesn't
		 * end in a slash either. */
		while (len > 0 && (text[len - 1] == ' ' ||
		    text[len - 1] == '.' ||
		    (picker->renaming && text[len - 1] == '/')))
			text[--len] = '\0';
		if (picker->renaming) {
			/* Unchanged: nothing to do, and no error to show
			 * for it. Not a path from the root: keep typing. */
			picker_path(picker, (int)picker->selected, old,
			    sizeof(old));
			if (strcmp(text, old) == 0) {
				picker->renaming = false;
				break;
			}
			if (len > 1 && text[0] == '/') {
				picker->renaming = false;
				return PICKER_RENAME;
			}
			break;
		}
		if (len > 0) {
			picker->naming = false;
			return PICKER_CREATE;
		}
		break;
	default:
		return PICKER_STAY;
	}
	draw(picker);
	return PICKER_STAY;
}

int
picker_key(struct picker *picker, const struct key_event *key)
{
	const unsigned last = picker->count > 0 ? picker->count - 1 : 0;

	if (picker->naming || picker->renaming)
		return typing_key(picker, key);
	if (picker->asking) {
		/* One key answers. Only a typed y is a yes: Enter, the key
		 * under the finger that just pressed Del, is a no. */
		picker->asking = false;
		if (key->code == KEY_CHAR &&
		    (key->byte == 'y' || key->byte == 'Y'))
			return PICKER_DELETE;
		draw(picker);
		return PICKER_STAY;
	}
	switch (key->code) {
	case KEY_ESCAPE:
		return PICKER_CLOSE;
	case KEY_DELETE:
		/* Only what is on the card: not "here", "new", or "..". */
		if (picker->count == 0 ||
		    rank(&picker->entries[picker->selected]) != 3)
			return PICKER_STAY;
		picker->asking = true;
		break;
	case KEY_UP:
		if (picker->selected > 0)
			picker->selected--;
		break;
	case KEY_DOWN:
		if (picker->selected < last)
			picker->selected++;
		break;
	case KEY_PAGE_UP:
		picker->selected = picker->selected > picker->list ?
		    picker->selected - picker->list : 0;
		break;
	case KEY_PAGE_DOWN:
		picker->selected = picker->selected + picker->list < last ?
		    picker->selected + picker->list : last;
		break;
	case KEY_HOME:
		picker->selected = 0;
		break;
	case KEY_END:
		picker->selected = last;
		break;
	case KEY_ENTER:
		if (picker->count == 0)
			return PICKER_STAY;
		if (strcmp(picker->entries[picker->selected].name,
		    PICKER_NEW) != 0)
			return (int)picker->selected;
		picker->naming = true;
		picker->text[0] = '\0';
		break;
	case KEY_CHAR:
		/* The letters, for what is on the card only. */
		if (picker->count == 0 ||
		    rank(&picker->entries[picker->selected]) != 3)
			return PICKER_STAY;
		if (picker->rename && tolower(key->byte) == 'r') {
			picker_path(picker, (int)picker->selected,
			    picker->text, sizeof(picker->text));
			picker->renaming = true;
			break;
		}
		if (picker->other != '\0' &&
		    tolower(key->byte) == picker->other &&
		    !picker->entries[picker->selected].dir)
			return PICKER_OTHER;
		return PICKER_STAY;
	default:
		return PICKER_STAY;
	}
	follow(picker);
	draw(picker);
	return PICKER_STAY;
}

const struct picker_entry *
picker_entry(const struct picker *picker, int index)
{
	return index >= 0 && (unsigned)index < picker->count ?
	    &picker->entries[index] : nullptr;
}

void
picker_select(struct picker *picker, unsigned index)
{
	picker->selected = picker->count == 0 ? 0 :
	    index < picker->count ? index : picker->count - 1;
	follow(picker);
	draw(picker);
}

const char *
picker_text(const struct picker *picker)
{
	return picker->text;
}

void
picker_new_path(const struct picker *picker, char *path, unsigned len)
{
	snprintf(path, len, "%s%s%s", picker->dir,
	    is_root(picker->dir) ? "" : "/", picker->text);
}

bool
picker_is_here(const struct picker *picker, int index)
{
	const struct picker_entry *entry = picker_entry(picker, index);

	return entry != nullptr && strcmp(entry->name, PICKER_HERE) == 0;
}

void
picker_path(const struct picker *picker, int index, char *path,
    unsigned len)
{
	const struct picker_entry *entry = picker_entry(picker, index);

	if (entry == nullptr || picker_is_here(picker, index)) {
		snprintf(path, len, "%s", picker->dir);
		return;
	}
	if (strcmp(entry->name, "..") == 0) {
		snprintf(path, len, "%s", picker->dir);
		char *slash = strrchr(path, '/');
		if (slash == path || slash == nullptr)
			snprintf(path, len, "/");
		else
			*slash = '\0';
		return;
	}
	snprintf(path, len, "%s%s%s", picker->dir,
	    is_root(picker->dir) ? "" : "/", entry->name);
}
