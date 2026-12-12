/*
 * hotkeys.c — SET-UP's Hotkeys page.
 *
 * Not a list of settings but a list of tools (menu.h), each with the
 * key that runs it: Enter waits for the next key and binds it
 * (setup->capturing), Delete unbinds. So it draws its own body and
 * takes its own keys, with its own selection (setup->hotkey_selected,
 * an index into the tools that exist, not an enum setup_item).
 *
 * While capturing, the key pressed is the answer whatever it is: that
 * is why setup_key leaves F3 and F4 alone then.
 *
 * Layering: private to lib/setup; one of the pages setup.c lists.
 */
#include "hotkeys.h"

#include <stdio.h>

#include "menu.h"

/*
 * Tools listed on the Hotkeys page (the Tools menu's, in its order, for
 * those that exist yet).
 */
static unsigned
hotkey_tools(uint8_t tools[TOOL_COUNT])
{
	unsigned count = 0;

	/* Only the tools that have a slot to keep a hotkey in. */
	for (unsigned tool = 0; tool < TOOL_COUNT; tool++)
		if (tool_hotkey_slot((enum tool)tool) != TOOL_NO_HOTKEY &&
		    tool_ready((enum tool)tool))
			tools[count++] = (uint8_t)tool;
	return count;
}

static void
draw_hotkeys(struct setup *setup)
{
	uint8_t tools[TOOL_COUNT];
	unsigned count = hotkey_tools(tools);
	unsigned top = setup_list_top(setup), rows = setup_list_rows(setup);
	char name[24];

	setup_follow(setup->hotkey_selected, count, rows, &setup->scroll);
	for (unsigned i = setup->scroll; i < count && i < setup->scroll + rows;
	    i++) {
		const struct hotkey *hotkey = settings_hotkey(&setup->work,
		    (enum tool)tools[i]);
		bool selected = i == setup->hotkey_selected;
		uint16_t fg = selected ? MENU_BG : MENU_FG;
		uint16_t bg = selected ? MENU_FG : MENU_BG;
		unsigned row = top + i - setup->scroll;

		if (selected)
			grid_clear_span(setup->grid, row, LABEL_COL - 1,
			    setup->grid->cols - 2, grid_make_cell(
			    font_glyph_for(setup->font, ' '), fg, bg, 0));
		setup_put(setup, row, LABEL_COL, tool_name((enum tool)tools[i]),
		    fg, bg);
		if (selected && setup->capturing)
			snprintf(name, sizeof(name), "press a key...");
		else
			keys_name((enum key_code)hotkey->code, hotkey->byte,
			    hotkey->mods, name, sizeof(name));
		setup_put(setup, row, VALUE_COL, name, fg, bg);
	}
	setup_draw_more_marks(setup, setup->scroll, count);
}

/*
 * Bind the key just pressed to the selected tool. A key runs one tool:
 * if another had it, that one loses it (and the message says so).
 */
static void
bind_hotkey(struct setup *setup, enum tool tool, const struct key_event *key)
{
	struct hotkey bound = {
		.code = (uint8_t)key->code,
		.byte = key->code == KEY_CHAR ? key->byte : 0,
		.mods = key->mods,
	};
	char name[24];

	keys_name(key->code, bound.byte, bound.mods, name, sizeof(name));
	snprintf(setup->message, sizeof(setup->message), "%s: %s", name,
	    tool_name(tool));
	for (unsigned other = 0; other < TOOL_COUNT; other++) {
		struct hotkey *theirs = settings_hotkey(&setup->work,
		    (enum tool)other);

		if (other == tool || theirs == nullptr ||
		    !hotkey_matches(theirs, key))
			continue;
		*theirs = (struct hotkey){0};
		snprintf(setup->message, sizeof(setup->message),
		    "%s: %s (taken from %s)", name, tool_name(tool),
		    tool_name((enum tool)other));
	}
	*settings_hotkey(&setup->work, tool) = bound;
}

/* A key on this page. All of them end here; none is an action. */
static enum setup_action
hotkeys_key(struct setup *setup, const struct key_event *key)
{
	uint8_t tools[TOOL_COUNT];
	unsigned count = hotkey_tools(tools);
	enum tool tool = (enum tool)tools[setup->hotkey_selected];

	setup->message[0] = '\0';
	if (setup->capturing) {
		setup->capturing = false;
		/* Esc can't be a hotkey: it cancels. */
		if (key->code != KEY_ESCAPE && key->code != KEY_UNKNOWN)
			bind_hotkey(setup, tool, key);
		return SETUP_NONE;
	}
	switch (key->code) {
	case KEY_UP:
		setup->hotkey_selected = setup_cycle(setup->hotkey_selected,
		    count, -1);
		break;
	case KEY_DOWN:
	case KEY_TAB:
		setup->hotkey_selected = setup_cycle(setup->hotkey_selected,
		    count, +1);
		break;
	case KEY_ENTER:
		setup->capturing = true;
		break;
	case KEY_DELETE:
	case KEY_BACKSPACE:
		*settings_hotkey(&setup->work, tool) = (struct hotkey){0};
		break;
	case KEY_ESCAPE:
	case KEY_LEFT:
		setup_open_page(setup, PAGE_DIRECTORY);
		break;
	default:
		break;
	}
	return SETUP_NONE;
}

const struct setup_page_def setup_hotkeys_page = {
	.title = "Hotkeys",
	.note = "Keys that run a tool from the terminal. Inside SET-UP they "
	    "don't apply.",
	.help = "Up/Down select   Enter: new key   Delete: none   Esc: back",
	.draw = draw_hotkeys,
	.key = hotkeys_key,
};
