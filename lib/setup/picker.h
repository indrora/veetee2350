/*
 * picker.h — THE file picker: one directory of the SD card in a box
 * over the screen, Up/Down to choose, Enter to open a directory or take
 * a file. Everything that asks the user for a place on the card goes
 * through this one: "Replay file..." and "Send file..." take a file,
 * "Receive file..." takes a folder. A new use is a new caller (and a
 * row in src/app.c's picker_uses), not a new picker.
 *
 * Choosing a folder is the same box with two differences, both decided
 * by picker_begin's `here`: the first row is the folder being shown,
 * under that label ("Save here"), and files are left out, since Enter
 * on one would mean nothing.
 *
 *   +------------- /download -------------+
 *   | Enter: save here / open  Esc: close |
 *   | Save here                           |
 *   | New folder...                       |
 *   | ../                                 |
 *   | old/                                |
 *   +-------------------------------------+
 *
 * A folder can also be made on the way (picker_begin's `create`, the
 * label of that second row). Enter on it turns the row into a line to
 * type a name on -- the picker's own, there being no other text field
 * in the firmware to borrow -- and Enter again hands PICKER_CREATE to
 * the caller, who makes the folder (picker_new_path says which) and
 * shows it. The picker itself never touches the card.
 *
 * Delete, in every use: Del on a file or folder (not the rows that
 * aren't on the card) asks on the hint line, `y` returns PICKER_DELETE
 * and the caller removes picker_path() of `selected` and lists the
 * folder again; any other key forgets the question.
 *
 * Layering: pure module (host-testable). The app reads the directory
 * (lib/hal/storage.h) and adds its entries; this sorts, draws and
 * handles keys, and hands the drawing to the renderer as an overlay
 * (render.h), like the Tools menu (menu.h).
 *
 *   +------------- /capture --------------+
 *   | Enter plays; Esc closes             |
 *   | ../                                 |
 *   | 0001.rec                       12.0K|
 *   | 0002.rec                        310 |
 *   |                                     |
 *   +-------------------------------------+
 *
 * "Save here", "New folder..." and "../" first, then directories, then files, each
 * sorted by name, ignoring case.
 * Only the first PICKER_MAX entries a directory lists are kept (as with
 * fonts and schemes); the title says when there were more.
 */
#ifndef PICKER_H
#define PICKER_H

#include <stdbool.h>
#include <stdint.h>

#include "box.h"
#include "font.h"
#include "keys.h"
#include "render.h"

#define PICKER_MAX	64
#define PICKER_NAME	64	/* storage.h's STORAGE_NAME_MAX */
#define PICKER_COLS	52
#define PICKER_LIST	16	/* names shown at once */
#define PICKER_ROWS	(PICKER_LIST + 3)	/* border, hint, list, border */

/*
 * The names of the two entries that aren't on the card: the folder
 * itself, and "make a new one". Neither can be a real name: "." never
 * is one, and no file system allows a slash in one.
 */
#define PICKER_HERE	"."
#define PICKER_NEW	"/"
/* Longest name that can be typed: what the row has room to show. */
#define PICKER_NEW_MAX	32

/* picker_key results that aren't an entry. */
#define PICKER_STAY	(-1)
#define PICKER_CLOSE	(-2)
#define PICKER_CREATE	(-3)	/* a new folder was named: picker_new_path */
#define PICKER_DELETE	(-4)	/* delete entry `selected`: confirmed */

struct picker_entry {
	char		 name[PICKER_NAME];
	uint32_t	 size;
	bool		 dir;
};

struct picker {
	struct box	 box;
	char		 dir[PICKER_NAME];
	char		 hint[PICKER_COLS];
	char		 here[PICKER_COLS];	/* "" : picking a file */
	char		 create[PICKER_COLS];	/* "" : no "new folder" row */
	bool		 asking;		/* "delete this?" is up */
	bool		 naming;		/* typing the new folder's name */
	char		 new_name[PICKER_NEW_MAX + 1];
	unsigned	 count;
	unsigned	 selected;
	unsigned	 top;		/* first entry shown */
	unsigned	 list;		/* rows of names that fit */
	bool		 more;		/* the directory had more than MAX */
	struct picker_entry entries[PICKER_MAX];
	struct cell	 cells[PICKER_ROWS * PICKER_COLS];
	struct render_overlay overlay;
};

/*
 * Start a listing of `dir` ("/capture"); "../" comes first unless "/".
 * `here` is nullptr to pick a file. To pick a folder it is the label of
 * the row that means "this one" (an entry named PICKER_HERE, first and
 * selected, so Enter straight away takes the folder shown). `create`
 * (with `here` only) is the label of the row that makes a new folder
 * in `dir`, or nullptr for none.
 */
void	picker_begin(struct picker *picker, const char *dir, const char *hint,
	    const char *here, const char *create);

/* Add an entry; false once full (the rest are dropped). When picking a
 * folder, files are quietly left out. */
bool	picker_add(struct picker *picker, const char *name, uint32_t size,
	    bool dir);

/* Sort, draw, centre on a cols x rows screen; the overlay is ready. */
void	picker_show(struct picker *picker, const struct font *font,
	    uint16_t fg, uint16_t bg, unsigned cols, unsigned rows);

/*
 * Up/Down/PgUp/PgDn/Home/End move; Enter picks (the entry's index);
 * Esc closes.
 *
 * Enter on the "new folder" row starts a name instead (PICKER_STAY).
 * While one is being typed, printable keys add to it (not the
 * characters FAT forbids, nor a leading dot, which would hide it),
 * Backspace takes one away, Esc goes back to the list, and Enter
 * returns PICKER_CREATE once there is a name.
 *
 * Del on a real entry asks (PICKER_STAY); then `y` or `Y` returns
 * PICKER_DELETE with `selected` still on it, and anything else, Esc
 * included, only takes the question down.
 */
int	picker_key(struct picker *picker, const struct key_event *key);

/* An entry by index (from picker_key), and the path it names. */
const struct picker_entry *picker_entry(const struct picker *picker,
	    int index);
/* Move the selection (clamped): after a delete has relisted the folder,
 * back to where the user was. */
void	picker_select(struct picker *picker, unsigned index);
/* After PICKER_CREATE: `dir` joined with the name that was typed. */
void	picker_new_path(const struct picker *picker, char *path, unsigned len);
/* Is this entry the folder itself (PICKER_HERE)? */
bool	picker_is_here(const struct picker *picker, int index);
/* `dir` joined with the entry, ".." going up a level and PICKER_HERE
 * being `dir` itself. */
void	picker_path(const struct picker *picker, int index, char *path,
	    unsigned len);

#endif /* PICKER_H */
