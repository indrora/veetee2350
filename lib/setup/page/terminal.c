/*
 * terminal.c — SET-UP's Terminal page: which terminal this is.
 *
 * Emulation comes first because choosing a level sets the four lines
 * after it (colour depth, UTF-8, alternate screen, Sixel) to that
 * level's own; each can then be changed by itself. The answerback is
 * the one setting that is typed rather than stepped.
 *
 * Layering: private to lib/setup; one of the pages setup.c lists.
 */
#include "terminal.h"

#include <stdio.h>
#include <string.h>

#include "term.h"

static const struct setup_line lines[] = {
	{ITEM_EMULATION, "Emulation"},
	{ITEM_DEPTH, "Colour depth"},
	{ITEM_UTF8, "UTF-8"},
	{ITEM_ALTSCREEN, "Alternate screen"},
	{ITEM_SIXEL, "Sixel graphics"},
	{ITEM_WRAP, "Auto wrap"},
	{ITEM_NEWLINE, "New line mode"},
	{ITEM_ECHO, "Local echo"},
	{ITEM_BELL, "Visual bell"},
	{ITEM_ANSWERBACK, "Answerback"},
};

static void
format(const struct setup *setup, unsigned item, char *out, size_t len)
{
	const struct settings *work = &setup->work;

	switch (item) {
	case ITEM_EMULATION: {
		const struct term_emulation_info *info =
		    &term_emulations[work->emulation % EMU_COUNT];
		snprintf(out, len, "%s  (host: TERM=%s)", info->name,
		    info->term_hint);
		break;
	}
	case ITEM_DEPTH: {
		static const char *const depth_names[DEPTH_COUNT] = {
			"off (monochrome)", "16 colours", "256 colours",
			"24-bit",
		};
		snprintf(out, len, "%s", depth_names[work->colour_depth %
		    DEPTH_COUNT]);
		break;
	}
	case ITEM_UTF8:
		snprintf(out, len, "%s", work->utf8 ? "on" :
		    "off (8-bit: C1 controls, Latin-1)");
		break;
	case ITEM_ALTSCREEN:
		snprintf(out, len, "%s", work->alt_screen ? "allowed" :
		    "ignored (full-screen apps leave output behind)");
		break;
	case ITEM_SIXEL:
		snprintf(out, len, "%s", work->sixel == 8 ?
		    "255 colours  (8 bits a pixel)" : work->sixel == 4 ?
		    "15 colours  (4 bits, VT340; 2x the image area)" :
		    work->sixel == 2 ? "3 colours  (2 bits; 4x the area)" :
		    work->sixel == 1 ? "1 colour  (1 bit; 8x the area)" :
		    "off");
		break;
	case ITEM_WRAP:
	case ITEM_ECHO:
	case ITEM_BELL: {
		bool on = item == ITEM_WRAP ? work->autowrap :
		    item == ITEM_ECHO ? work->local_echo : work->visual_bell;
		snprintf(out, len, "%s", on ? "on" : "off");
		break;
	}
	case ITEM_NEWLINE:
		snprintf(out, len, "%s", work->newline_mode ?
		    "on  (Enter sends CR LF)" : "off (Enter sends CR)");
		break;
	case ITEM_ANSWERBACK:
		snprintf(out, len, "\"%s\"%s", work->answerback,
		    setup->editing ? "_" : "");
		break;
	default:
		out[0] = '\0';
		break;
	}
}

/* The answerback has no case: Left and Right do nothing to typed text. */
static void
change(struct setup *setup, unsigned item, int step)
{
	struct settings *work = &setup->work;

	switch (item) {
	case ITEM_EMULATION: {
		/* A new level brings its own feature defaults. */
		work->emulation = (uint8_t)setup_cycle(work->emulation,
		    EMU_COUNT, step);
		const struct term_emulation_info *info =
		    &term_emulations[work->emulation];
		work->colour_depth = info->depth;
		work->utf8 = info->utf8;
		work->alt_screen = info->alt_screen;
		work->sixel = info->sixel;
		break;
	}
	case ITEM_DEPTH:
		work->colour_depth = (uint8_t)setup_cycle(work->colour_depth,
		    DEPTH_COUNT, step);
		break;
	case ITEM_UTF8:
		work->utf8 = !work->utf8;
		break;
	case ITEM_ALTSCREEN:
		work->alt_screen = !work->alt_screen;
		break;
	case ITEM_SIXEL: {
		/* off -> 8 -> 4 -> 2 -> 1 -> off (Right; Left the reverse) */
		static const uint8_t depths[] = {0, 8, 4, 2, 1};
		unsigned at = 0;
		for (unsigned i = 0; i < sizeof(depths); i++)
			if (depths[i] == work->sixel)
				at = i;
		work->sixel = depths[setup_cycle(at, sizeof(depths), step)];
		break;
	}
	case ITEM_WRAP:
		work->autowrap = !work->autowrap;
		break;
	case ITEM_NEWLINE:
		work->newline_mode = !work->newline_mode;
		break;
	case ITEM_ECHO:
		work->local_echo = !work->local_echo;
		break;
	case ITEM_BELL:
		work->visual_bell = !work->visual_bell;
		break;
	default:
		break;
	}
}

static enum setup_action
activate(struct setup *setup, unsigned item)
{
	if (item == ITEM_ANSWERBACK)
		setup->editing = true;
	else
		change(setup, item, +1);
	return SETUP_NONE;
}

enum setup_action
setup_terminal_edit_key(struct setup *setup, const struct key_event *key)
{
	char *text = setup->work.answerback;
	size_t len = strlen(text);

	switch (key->code) {
	case KEY_ENTER:
	case KEY_ESCAPE:
		setup->editing = false;
		break;
	case KEY_BACKSPACE:
		if (len > 0)
			text[len - 1] = '\0';
		break;
	case KEY_CHAR:
		if (key->mods == 0 && key->byte >= 0x20 && key->byte < 0x7f &&
		    len + 1 < SETTINGS_ANSWERBACK_MAX) {
			text[len] = (char)key->byte;
			text[len + 1] = '\0';
		}
		break;
	default:
		break;
	}
	setup_draw(setup);
	return SETUP_NONE;
}

const struct setup_page_def setup_terminal_page = {
	.title = "Terminal",
	.note = "Emulation sets depth, UTF-8, alt screen and Sixel to its own.",
	.count = sizeof(lines) / sizeof(lines[0]),
	.lines = lines,
	.format = format,
	.change = change,
	.activate = activate,
};
