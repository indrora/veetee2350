/*
 * test_term — escape sequences in, grid cells (and host replies) out.
 *
 * Runs the real libvterm + term glue on the host against the default
 * font's 80x30 grid. Each test feeds a byte string and inspects cells.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <unity.h>

#include "font.h"
#include "grid.h"
#include "render.h"
#include "term.h"
#include "colour.h"

static struct render render;
static struct term term;
static char reply[128];
static size_t reply_len;

static void
capture_output(const char *bytes, size_t len, void *ctx)
{
	(void)ctx;
	if (reply_len + len < sizeof(reply)) {
		memcpy(reply + reply_len, bytes, len);
		reply_len += len;
		reply[reply_len] = '\0';
	}
}

static void
feed(const char *text)
{
	term_feed(&term, (const uint8_t *)text, strlen(text));
}

static const struct cell *
cell_at(unsigned row, unsigned col)
{
	return &grid_row(term.screen, row)[col];
}

static uint16_t
glyph(uint32_t codepoint)
{
	return font_glyph_for(&term.font, codepoint);
}

/* Foreground RGB565 of a cell (cells store bg and fg^bg). */
static uint16_t
cell_fg(const struct cell *cell)
{
	return cell->fg;
}

static uint16_t
cell_bg(const struct cell *cell)
{
	return cell->bg;
}

void
setUp(void)
{
	render_set_screen(&render, 640, 480);
	TEST_ASSERT_TRUE(term_init(&term, font_builtin_find("notjam-clean-16"), &render,
	    capture_output, nullptr));
	reply_len = 0;
	reply[0] = '\0';
}

void
tearDown(void)
{
	term_free(&term);
}

static void
test_text_and_cursor(void)
{
	feed("Hi");
	TEST_ASSERT_EQUAL(glyph('H'), cell_at(0, 0)->glyph);
	TEST_ASSERT_EQUAL(glyph('i'), cell_at(0, 1)->glyph);
	TEST_ASSERT_EQUAL(2, term.screen->cursor_col);
	feed("\r\nok");
	TEST_ASSERT_EQUAL(glyph('o'), cell_at(1, 0)->glyph);
	TEST_ASSERT_EQUAL(1, term.screen->cursor_row);
}

static void
test_cup_and_erase(void)
{
	feed("\x1b[5;10HX");	/* CUP is 1-based */
	TEST_ASSERT_EQUAL(glyph('X'), cell_at(4, 9)->glyph);
	feed("\x1b[2J");	/* ED 2: erase display */
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(4, 9)->glyph);
}

static void
test_sgr_colours(void)
{
	feed("\x1b[38;2;10;200;30mA");	/* truecolor fg */
	TEST_ASSERT_EQUAL_HEX16(grid_rgb565(10, 200, 30), cell_fg(cell_at(0, 0)));

	feed("\x1b[0;41mB");		/* indexed bg: red */
	uint16_t bg = cell_bg(cell_at(0, 1));
	TEST_ASSERT_TRUE((bg >> 11) > 20);	/* lots of red */
	TEST_ASSERT_EQUAL(0, bg & 0x07ff);	/* no green or blue */

	/* Bold + colour 1 is drawn as bright red (colour 9). */
	feed("\x1b[0;31mC\x1b[1mD");
	TEST_ASSERT_NOT_EQUAL(cell_fg(cell_at(0, 2)), cell_fg(cell_at(0, 3)));
}

static void
test_attributes(void)
{
	feed("\x1b[4mU\x1b[0;9mS\x1b[0;8mH\x1b[0;7mR");
	TEST_ASSERT_EQUAL(CELL_UNDERLINE, cell_at(0, 0)->attr);
	TEST_ASSERT_EQUAL(CELL_STRIKE, cell_at(0, 1)->attr);
	TEST_ASSERT_EQUAL(CELL_INVISIBLE, cell_at(0, 2)->attr);
	/* Reverse swaps colours: fg becomes the default background. */
	TEST_ASSERT_EQUAL_HEX16(term.default_bg, cell_fg(cell_at(0, 3)));
	TEST_ASSERT_EQUAL_HEX16(term.default_fg, cell_bg(cell_at(0, 3)));
}

static void
test_scroll_at_bottom(void)
{
	feed("first");
	for (unsigned i = 0; i < term.screen->rows; i++)
		feed("\r\n");
	feed("last");
	/* "first" scrolled off the top; "last" is on the bottom row. */
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 0)->glyph);
	TEST_ASSERT_EQUAL(glyph('l'), cell_at(term.screen->rows - 1, 0)->glyph);
}

static void
test_scroll_region(void)
{
	feed("\x1b[1;1Htop\x1b[3;1Hmid\x1b[10;1Hlow");
	feed("\x1b[2;5r");		/* DECSTBM rows 2-5 */
	feed("\x1b[5;1H\n");		/* LF at the bottom margin */
	TEST_ASSERT_EQUAL(glyph('t'), cell_at(0, 0)->glyph);	/* outside */
	TEST_ASSERT_EQUAL(glyph('m'), cell_at(1, 0)->glyph);	/* moved up */
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(2, 0)->glyph);
	TEST_ASSERT_EQUAL(glyph('l'), cell_at(9, 0)->glyph);	/* outside */
}

static void
test_insert_character_uses_moverect(void)
{
	feed("ABC\x1b[1G\x1b[@");	/* ICH 1 at column 1 */
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 0)->glyph);
	TEST_ASSERT_EQUAL(glyph('A'), cell_at(0, 1)->glyph);
	TEST_ASSERT_EQUAL(glyph('C'), cell_at(0, 3)->glyph);
	feed("\x1b[1G\x1b[2P");		/* DCH 2 */
	TEST_ASSERT_EQUAL(glyph('B'), cell_at(0, 0)->glyph);
}

static void
test_alternate_screen(void)
{
	feed("main");
	feed("\x1b[?1049h");
	TEST_ASSERT_EQUAL_PTR(&term.alternate, term.screen);
	TEST_ASSERT_EQUAL_PTR(&term.alternate, render.grid);
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 0)->glyph);
	feed("alt");
	feed("\x1b[?1049l");
	TEST_ASSERT_EQUAL_PTR(&term.primary, render.grid);
	TEST_ASSERT_EQUAL(glyph('m'), cell_at(0, 0)->glyph);
	/* 1049 restores the cursor saved on entry. */
	TEST_ASSERT_EQUAL(4, term.screen->cursor_col);
}

static void
test_dec_special_graphics(void)
{
	feed("\x1b(0lqk\x1b(Bq");	/* G0 = DEC line drawing, then ASCII */
	TEST_ASSERT_EQUAL(glyph(0x250c), cell_at(0, 0)->glyph);	/* ┌ */
	TEST_ASSERT_EQUAL(glyph(0x2500), cell_at(0, 1)->glyph);	/* ─ */
	TEST_ASSERT_EQUAL(glyph(0x2510), cell_at(0, 2)->glyph);	/* ┐ */
	TEST_ASSERT_EQUAL(glyph('q'), cell_at(0, 3)->glyph);
	TEST_ASSERT_NOT_EQUAL(FONT_GLYPH_MISSING, cell_at(0, 0)->glyph);
}

static void
test_modes_reach_grid(void)
{
	feed("\x1b[?5h");	/* DECSCNM */
	TEST_ASSERT_TRUE(term.screen->reverse_video);
	feed("\x1b[?25l");	/* DECTCEM off */
	TEST_ASSERT_FALSE(term.screen->cursor_visible);
	feed("\x1b[4 q");	/* DECSCUSR steady underline */
	TEST_ASSERT_EQUAL(CURSOR_UNDERLINE, term.screen->cursor_shape);
	TEST_ASSERT_FALSE(term.screen->cursor_blink);
}

static void
test_device_replies(void)
{
	feed("\x1b[c");		/* DA1 */
	TEST_ASSERT_EQUAL_STRING_LEN("\x1b[?", reply, 3);
	TEST_ASSERT_EQUAL('c', reply[reply_len - 1]);

	reply_len = 0;
	feed("\x1b[3;7H\x1b[6n");	/* DSR cursor position */
	TEST_ASSERT_EQUAL_STRING("\x1b[3;7R", reply);
}

static void
test_utf8_split_across_writes(void)
{
	/* "é" = C3 A9 delivered one byte at a time, as USB may do. */
	feed("\xc3");
	feed("\xa9");
	TEST_ASSERT_EQUAL(glyph(0xe9), cell_at(0, 0)->glyph);
}

static void
test_osc50_switches_font_and_resets(void)
{
	feed("old text");
	feed("\x1b]50;notjam-prophet-8\a");
	TEST_ASSERT_EQUAL_STRING("notjam-prophet-8", term.font_source->name);
	TEST_ASSERT_EQUAL(8, term.font.height);
	TEST_ASSERT_EQUAL(80, term.screen->cols);
	TEST_ASSERT_EQUAL(60, term.screen->rows);
	TEST_ASSERT_EQUAL_PTR(&term.primary, render.grid);
	TEST_ASSERT_EQUAL_PTR(&term.font, render.font);
	/* Full reset: screen cleared, cursor home. */
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 0)->glyph);
	TEST_ASSERT_EQUAL(0, term.screen->cursor_row);
	/* libvterm knows the new size: resize(1)-style query. */
	feed("\x1b[999;999H\x1b[6n");
	TEST_ASSERT_EQUAL_STRING("\x1b[60;80R", reply);
	/* And the terminal still works at the new size. */
	feed("\x1b[60;1HZ");
	TEST_ASSERT_EQUAL(glyph('Z'), cell_at(59, 0)->glyph);
}

static void
test_osc50_query_cycle_and_unknown(void)
{
	feed("\x1b]50;?\a");
	TEST_ASSERT_EQUAL_STRING("\x1b]50;notjam-clean-16\a", reply);
	feed("\x1b]50;#+\a");
	TEST_ASSERT_EQUAL_PTR(font_builtin_find("notjam-clean-13"), term.font_source);
	feed("\x1b]50;#-\a");
	TEST_ASSERT_EQUAL_PTR(font_builtin_find("notjam-clean-16"), term.font_source);
	feed("\x1b]50;no-such-font\a");
	TEST_ASSERT_EQUAL_PTR(font_builtin_find("notjam-clean-16"), term.font_source);
	/* OSC split across writes (USB packet boundary). */
	feed("\x1b]50;arbata-");
	feed("compact\x1b\\");
	TEST_ASSERT_EQUAL_STRING("arbata-compact", term.font_source->name);
	TEST_ASSERT_EQUAL(36, term.screen->rows);
}

static void
test_size_queries(void)
{
	feed("\x1b[18t");
	TEST_ASSERT_EQUAL_STRING("\x1b[8;30;80t", reply);
	reply_len = 0;
	feed("\x1b[14t");
	TEST_ASSERT_EQUAL_STRING("\x1b[4;480;640t", reply);
	reply_len = 0;
	feed("\x1b[16t");
	TEST_ASSERT_EQUAL_STRING("\x1b[6;16;8t", reply);
}

static void
test_inband_resize_reports(void)
{
	/* DECRQM before enabling: recognised, reset. */
	feed("\x1b[?2048$p");
	TEST_ASSERT_EQUAL_STRING("\x1b[?2048;2$y", reply);
	/* Enabling reports the current size straight away... */
	reply_len = 0;
	feed("\x1b[?2048h");
	TEST_ASSERT_EQUAL_STRING("\x1b[48;30;80;480;640t", reply);
	/* ...and again whenever the size changes (font switch). */
	reply_len = 0;
	feed("\x1b]50;notjam-prophet-8\a");
	TEST_ASSERT_EQUAL_STRING("\x1b[48;60;80;480;640t", reply);
	/* Disabled: no report on change. */
	feed("\x1b[?2048l");
	reply_len = 0;
	reply[0] = '\0';
	feed("\x1b]50;notjam-clean-16\a");
	TEST_ASSERT_EQUAL_STRING("", reply);
	/* Other unknown DEC modes still don't break anything. */
	feed("\x1b[?9999h");
	TEST_ASSERT_EQUAL_STRING("", reply);
}

static void
configure(enum term_emulation level, unsigned depth, bool utf8, bool alt)
{
	struct term_options options = term.options;

	options.emulation = level;
	options.colour_depth = depth;
	options.utf8 = utf8;
	options.alt_screen = alt;
	TEST_ASSERT_TRUE(term_configure(&term, term.font_source, &options));
	reply_len = 0;
	reply[0] = '\0';
}

static void
test_colour_module(void)
{
	TEST_ASSERT_EQUAL(196, colour_nearest_256(255, 0, 0));
	TEST_ASSERT_EQUAL(244, colour_nearest_256(128, 128, 128));
	TEST_ASSERT_EQUAL(16, colour_nearest_256(0, 0, 0));
	uint8_t rgb[3];
	colour_256_rgb(196, rgb);
	TEST_ASSERT_EQUAL(255, rgb[0]);
	TEST_ASSERT_EQUAL(0, rgb[1]);
}

static void
test_device_attributes_per_level(void)
{
	feed("\x1b[c");
	TEST_ASSERT_EQUAL_STRING("\x1b[?64;6;22c", reply);	/* xterm */
	reply_len = 0;
	feed("\x1b[>c");
	TEST_ASSERT_EQUAL_STRING("\x1b[>41;390;0c", reply);

	configure(EMU_VT100, DEPTH_MONO, false, false);
	feed("\x1b[c");
	TEST_ASSERT_EQUAL_STRING("\x1b[?1;2c", reply);
	reply_len = 0;
	reply[0] = '\0';
	feed("\x1b[>c");				/* VT100: no DA2 */
	TEST_ASSERT_EQUAL_STRING("", reply);

	configure(EMU_VT220, DEPTH_MONO, false, false);
	feed("\x1b[c");
	TEST_ASSERT_EQUAL_STRING("\x1b[?62;6;22c", reply);
}

static void
test_colour_depths(void)
{
	/* Truecolor: exact. */
	feed("\x1b[38;2;10;200;30mA");
	TEST_ASSERT_EQUAL_HEX16(grid_rgb565(10, 200, 30), cell_fg(cell_at(0, 0)));

	/* 256: snapped to the cube (0,215,0)-ish, not exact. */
	configure(EMU_XTERM, DEPTH_256, true, true);
	feed("\x1b[38;2;10;200;30mA");
	uint8_t rgb[3];
	colour_256_rgb(colour_nearest_256(10, 200, 30), rgb);
	TEST_ASSERT_EQUAL_HEX16(grid_rgb565(rgb[0], rgb[1], rgb[2]),
	    cell_fg(cell_at(0, 0)));

	/* 16: snapped to the nearest ANSI colour, libvterm's green (0,224,0). */
	configure(EMU_XTERM, DEPTH_16, true, true);
	feed("\x1b[38;2;10;230;30mA");
	const uint8_t *green = term.palette16[2];
	TEST_ASSERT_EQUAL_HEX16(grid_rgb565(green[0], green[1], green[2]),
	    cell_fg(cell_at(0, 0)));

	/* Mono: colours ignored. */
	configure(EMU_VT100, DEPTH_MONO, false, false);
	feed("\x1b[31;44mA");
	TEST_ASSERT_EQUAL_HEX16(term.default_fg, cell_fg(cell_at(0, 0)));
	TEST_ASSERT_EQUAL_HEX16(term.default_bg, cell_bg(cell_at(0, 0)));
}

static void
test_utf8_off_and_alt_screen_off(void)
{
	configure(EMU_VT220, DEPTH_MONO, false, false);
	feed("\xe9");				/* Latin-1 e-acute */
	TEST_ASSERT_EQUAL(glyph(0xe9), cell_at(0, 0)->glyph);

	/* 8-bit C1: 0x9B is CSI. */
	feed("\x9b" "5;1HX");
	TEST_ASSERT_EQUAL(glyph('X'), cell_at(4, 0)->glyph);

	feed("\x1b[?1049h");			/* ignored */
	TEST_ASSERT_EQUAL_PTR(&term.primary, term.screen);
	TEST_ASSERT_EQUAL(glyph(0xe9), cell_at(0, 0)->glyph);
}

static void
test_decrqcra_checksums(void)
{
	feed("AB\x1b[3;1H ");			/* a written space at 3,1 */
	feed("\x1b[1;1;1;1;1;1*y");		/* 'A' */
	TEST_ASSERT_EQUAL_STRING("\x1bP1!~0041\x1b\\", reply);
	reply_len = 0;
	feed("\x1b[2;;1;1;1;2*y");		/* "AB" */
	TEST_ASSERT_EQUAL_STRING("\x1bP2!~0083\x1b\\", reply);
	reply_len = 0;
	feed("\x1b[3;;2;1;2;1*y");		/* erased: a space (xterm >= 334) */
	TEST_ASSERT_EQUAL_STRING("\x1bP3!~0020\x1b\\", reply);
	reply_len = 0;
	feed("\x1b[4;;3;1;3;1*y");		/* written space: 0x20 */
	TEST_ASSERT_EQUAL_STRING("\x1bP4!~0020\x1b\\", reply);
	reply_len = 0;
	feed("\x1b[1;1H\x1b[K\x1b[5;;1;1;1;1*y");	/* EL erases */
	TEST_ASSERT_EQUAL_STRING("\x1bP5!~0020\x1b\\", reply);
}

static void
test_selective_erase_keeps_protected(void)
{
	feed("A\x1b[1\"qB\x1b[0\"qC");		/* DECSCA around 'B' */
	feed("\x1b[?2J");				/* DECSED: selective */
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 0)->glyph);
	TEST_ASSERT_EQUAL(glyph('B'), cell_at(0, 1)->glyph);
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 2)->glyph);
	feed("\x1b[2J");				/* ED: everything */
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 1)->glyph);
}

static void
test_double_width_and_height_lines(void)
{
	feed("\x1b#6AB");			/* DECDWL */
	TEST_ASSERT_EQUAL(ROW_DOUBLE_WIDTH, *grid_row_attr(term.screen, 0));
	feed("\x1b[2;1H\x1b#3X\x1b[3;1H\x1b#4X");	/* DECDHL top/bottom */
	TEST_ASSERT_EQUAL(ROW_DOUBLE_TOP, *grid_row_attr(term.screen, 1));
	TEST_ASSERT_EQUAL(ROW_DOUBLE_BOTTOM, *grid_row_attr(term.screen, 2));

	/* Rendered: 'A' at 2x width, so pixel pairs repeat. */
	static uint16_t pixels[RENDER_MAX_WIDTH] __attribute__((aligned(4)));
	render.grid->cursor_visible = false;
	render_scanline(pixels, 8, &render);
	uint8_t bits = *font_glyph_row(&term.font, glyph('A'), 8);
	for (unsigned x = 0; x < 8; x++) {
		bool ink = (bits >> (7 - x)) & 1;
		uint16_t want = ink ? term.default_fg : term.default_bg;
		TEST_ASSERT_EQUAL_HEX16(want, pixels[2 * x]);
		TEST_ASSERT_EQUAL_HEX16(want, pixels[2 * x + 1]);
	}

	/* Scrolling carries the line size with the line; new lines are
	 * normal. */
	feed("\x1b[30;1H\n");
	TEST_ASSERT_EQUAL(ROW_DOUBLE_TOP, *grid_row_attr(term.screen, 0));
	TEST_ASSERT_EQUAL(ROW_NORMAL, *grid_row_attr(term.screen, 29));
	/* ED clears line sizes (libvterm forces them off). */
	feed("\x1b[2J");
	TEST_ASSERT_EQUAL(ROW_NORMAL, *grid_row_attr(term.screen, 0));
}

static void
test_osc_colours(void)
{
	feed("\x1b]4;1;rgb:f0f0/0000/0000;2;#888\x1b\\");
	feed("\x1b]4;1;?;2;?\x1b\\");
	TEST_ASSERT_EQUAL_STRING("\x1b]4;1;rgb:f0f0/0000/0000\x1b\\"
	    "\x1b]4;2;rgb:8080/8080/8080\x1b\\", reply);
	reply_len = 0;
	feed("\x1b]104;1\x1b\\\x1b]4;1;?\x07");	/* reset entry 1 */
	TEST_ASSERT_EQUAL_STRING_LEN("\x1b]4;1;rgb:", reply, 10);
	TEST_ASSERT_NOT_EQUAL(0, strcmp(reply,
	    "\x1b]4;1;rgb:f0f0/0000/0000\x1b\\"));
	reply_len = 0;
	feed("\x1b]10;#f0f0f0;rgb:1/2/3\x07\x1b]10;?;?\x07");
	TEST_ASSERT_EQUAL_STRING("\x1b]10;rgb:f0f0/f0f0/f0f0\x1b\\"
	    "\x1b]11;rgb:1111/2222/3333\x1b\\", reply);
	/* New text uses the new default foreground. */
	feed("Z");
	TEST_ASSERT_EQUAL_HEX16(grid_rgb565(0xf0, 0xf0, 0xf0),
	    cell_fg(cell_at(0, 0)));
}

static void
test_mode_reports(void)
{
	feed("\x1b[4$p");			/* IRM, real state */
	TEST_ASSERT_EQUAL_STRING("\x1b[4;2$y", reply);
	reply_len = 0;
	feed("\x1b[4h\x1b[4$p");
	TEST_ASSERT_EQUAL_STRING("\x1b[4;1$y", reply);
	reply_len = 0;
	feed("\x1b[7$p");			/* VEM: permanently reset */
	TEST_ASSERT_EQUAL_STRING("\x1b[7;4$y", reply);
	reply_len = 0;
	feed("\x1b[?67h\x1b[?67$p");		/* DECBKM stored */
	TEST_ASSERT_EQUAL_STRING("\x1b[?67;1$y", reply);
	reply_len = 0;
	feed("\x1b[?67l\x1b[?67$p");
	TEST_ASSERT_EQUAL_STRING("\x1b[?67;2$y", reply);
	reply_len = 0;
	feed("\x1b[?7$p");			/* DECAWM: libvterm's own */
	TEST_ASSERT_EQUAL_STRING("\x1b[?7;1$y", reply);
}

static void
test_status_reports(void)
{
	feed("\x1b[3;7H\x1b[?6n");		/* DECXCPR with page */
	TEST_ASSERT_EQUAL_STRING("\x1b[?3;7;1R", reply);
	reply_len = 0;
	feed("\x1b[?15n");
	TEST_ASSERT_EQUAL_STRING("\x1b[?13n", reply);
	reply_len = 0;
	feed("\x1b[?63;9n");
	TEST_ASSERT_EQUAL_STRING("\x1bP9!~0000\x1b\\", reply);
}

static void
test_rep(void)
{
	feed("x\x1b[3b");
	for (unsigned col = 0; col < 4; col++)
		TEST_ASSERT_EQUAL(glyph('x'), cell_at(0, col)->glyph);
	TEST_ASSERT_EQUAL(4, term.screen->cursor_col);
}

static void
test_xtgettcap_and_special_colours(void)
{
	feed("\x1bP+q436F\x1b\\");		/* "Co" */
	TEST_ASSERT_EQUAL_STRING("\x1bP1+r436F=323536\x1b\\", reply); /* 256 */
	reply_len = 0;
	feed("\x1bP+q7a7a\x1b\\");		/* unknown "zz" */
	TEST_ASSERT_EQUAL_STRING("\x1bP0+r7a7a\x1b\\", reply);
	reply_len = 0;
	feed("\x1b]4;256;#f00\x1b\\\x1b]5;0;?\x1b\\");	/* same slot */
	TEST_ASSERT_EQUAL_STRING("\x1b]5;0;rgb:f0f0/0000/0000\x1b\\", reply);
}

static void
test_rectangle_operations(void)
{
	feed("\x1b[88;2;2;3;4$x");		/* DECFRA 'X' rows 2-3, cols 2-4 */
	TEST_ASSERT_EQUAL(glyph('X'), cell_at(1, 1)->glyph);
	TEST_ASSERT_EQUAL(glyph('X'), cell_at(2, 3)->glyph);
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(1, 4)->glyph);
	TEST_ASSERT_EQUAL(0, term.screen->cursor_row);	/* cursor untouched */
	feed("\x1b[2;2;3;4;1;5;6;1$v");		/* DECCRA to row 5, col 6 */
	TEST_ASSERT_EQUAL(glyph('X'), cell_at(4, 5)->glyph);
	TEST_ASSERT_EQUAL(glyph('X'), cell_at(5, 7)->glyph);
	feed("\x1b[2;2;2;4$z");			/* DECERA row 2 */
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(1, 2)->glyph);
	TEST_ASSERT_EQUAL(glyph('X'), cell_at(2, 2)->glyph);
}

static void
test_scosc_and_reverse_wrap(void)
{
	feed("\x1b[5;6H\x1b[s\x1b[1;1H\x1b[u\x1b[6n");	/* SCOSC/SCORC */
	TEST_ASSERT_EQUAL_STRING("\x1b[5;6R", reply);
	reply_len = 0;
	/* Mode 45 backs up only onto a line that wrapped into this one. */
	feed("\x1b[?45h\x1b[3;1H\x08\x1b[6n");
	TEST_ASSERT_EQUAL_STRING("\x1b[3;1R", reply);	/* row 3 didn't wrap */
	reply_len = 0;
	feed("\x1b[10;79Habc\x1b[11;1H\x08\x1b[6n");	/* row 11 did */
	TEST_ASSERT_EQUAL_STRING("\x1b[10;80R", reply);
	/* Mode 1045 always does, and wraps from the top to the bottom. */
	reply_len = 0;
	feed("\x1b[?45l\x1b[?1045h\x1b[3;1H\x08\x1b[6n");
	TEST_ASSERT_EQUAL_STRING("\x1b[2;80R", reply);
	reply_len = 0;
	feed("\x1b[1;1H\x08\x1b[6n");
	TEST_ASSERT_EQUAL_STRING("\x1b[30;80R", reply);
	reply_len = 0;
	feed("\x1b[?1045l\x1b[3;1H\x08\x1b[6n");	/* off: stays */
	TEST_ASSERT_EQUAL_STRING("\x1b[3;1R", reply);
}

static void
test_decsc_saves_protection(void)
{
	feed("\x1b[1\"q\x1b" "7\x1b[0\"q\x1b" "8a");	/* DECSCA, DECSC, 0, DECRC */
	feed("\x1b[1;1;1;1${");			/* DECSERA */
	TEST_ASSERT_EQUAL(glyph('a'), cell_at(0, 0)->glyph);

	/* A soft reset clears the saved protection: DECRC after DECSTR
	 * must not bring it back. */
	feed("\x1b[1\"q\x1b" "7\x1b[!p\x1b" "8b");
	feed("\x1b[1;1;1;1${");
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 0)->glyph);
}

static void
test_decrqss(void)
{
	feed("\x1b[1m\x1bP$qm\x1b\\");
	TEST_ASSERT_EQUAL_STRING("\x1bP1$r0;1m\x1b\\", reply);
	reply_len = 0;
	feed("\x1b[0m\x1bP$qm\x1b\\");
	TEST_ASSERT_EQUAL_STRING("\x1bP1$r0m\x1b\\", reply);
	reply_len = 0;
	/* esctest's between-test reset, after OSC 10/11 changed defaults */
	feed("\x1b]10;rgb:ff/00/00\x1b\\\x1b]11;rgb:00/00/ff\x1b\\");
	feed("\x1b[64;1\"p\x1b[!p\x1b[8;25;80t\x1b[?1047l\x1b[?1048l"
	    "\x1b[?1049l\x1b[?69l\x1b[4l\x1b[20l");
	reply_len = 0;
	feed("\x1b[1m\x1bP$qm\x1b\\");
	TEST_ASSERT_EQUAL_STRING("\x1bP1$r0;1m\x1b\\", reply);
	reply_len = 0;
	feed("\x1bP$q\"p\x1b\\");			/* DECSCL, xterm level */
	TEST_ASSERT_EQUAL_STRING("\x1bP1$r64;1\"p\x1b\\", reply);
	reply_len = 0;
	feed("\x1bP$qt\x1b\\");				/* DECSLPP */
	TEST_ASSERT_EQUAL_STRING("\x1bP1$r30t\x1b\\", reply);
}

/* Start over on a 1280x720 screen (160 x 45 with the default font). */
static void
reinit_720p(void)
{
	term_free(&term);
	render_set_screen(&render, 1280, 720);
	TEST_ASSERT_TRUE(term_init(&term, font_builtin_find("notjam-clean-16"), &render,
	    capture_output, nullptr));
}

static void
test_deccolm(void)
{
	/* 640x480 has no room for 132 columns: like xterm when it can't
	 * resize, the mode is set and the screen cleared, width kept. */
	feed("x\x1b[?3h\x1b[?3$p");
	TEST_ASSERT_EQUAL(80, term.screen->cols);
	TEST_ASSERT_EQUAL_STRING("\x1b[?3;1$y", reply);
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 0)->glyph);	/* cleared */
	feed("\x1b[?3l");

	reinit_720p();
	TEST_ASSERT_EQUAL(160, term.screen->cols);
	feed("junk\x1b[5;5r");
	/* Bytes after ?3h in the same chunk land at the new width. */
	reply_len = 0;
	feed("\x1b[?3h\x1b[1;132HX\x1b[?3$p");
	TEST_ASSERT_EQUAL(132, term.screen->cols);
	TEST_ASSERT_EQUAL(45, term.screen->rows);
	TEST_ASSERT_EQUAL(glyph('X'), cell_at(0, 131)->glyph);
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 0)->glyph);	/* cleared */
	TEST_ASSERT_EQUAL_STRING("\x1b[?3;1$y", reply);
	/* Margins were reset: a newline on the last row scrolls the whole
	 * screen, so row 0's X moves off it. */
	feed("\x1b[45;1H\n");
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 131)->glyph);

	/* Back to normal = the configured (full) width, not 80. */
	feed("\x1b[?3l");
	TEST_ASSERT_EQUAL(160, term.screen->cols);
	TEST_ASSERT_EQUAL(0, term.screen->cursor_row);

	/* DECNCSM (mode 95) is a VT510 feature: at this level (VT420,
	 * like xterm's default) the switch clears anyway. */
	feed("abc\x1b[?95h\x1b[?3h");
	TEST_ASSERT_EQUAL(132, term.screen->cols);
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 1)->glyph);
	feed("\x1b[?95l");

	/* Mode 40 reset: DECCOLM ignored entirely. */
	feed("abc\x1b[?40l\x1b[?3l");
	TEST_ASSERT_EQUAL(132, term.screen->cols);
	TEST_ASSERT_EQUAL(glyph('b'), cell_at(0, 1)->glyph);
}

/* --- Sixel ---------------------------------------------------------- */

static size_t
plenty_of_heap(void)
{
	return 1024 * 1024;
}

static void
enable_sixel(void)
{
	term_set_graphics_budget(&term, 64 * 1024, plenty_of_heap);
	TEST_ASSERT_NOT_NULL(term.graphics.pool);
}

/* Palette slot of the pixel at (x, y) inside cell (row, col). */
static unsigned
tile_px(unsigned row, unsigned col, unsigned x, unsigned y)
{
	const struct cell *cell = cell_at(row, col);
	const struct graphics *graphics = &term.graphics;

	TEST_ASSERT_TRUE(cell->attr & CELL_GRAPHIC);
	const uint8_t *line = graphics->pool + cell->glyph *
	    graphics->tile_bytes + y * graphics->tile_row_bytes;
	unsigned bit = x * graphics->bpp;
	return (line[bit / 8] >> (bit % 8)) & graphics->transparent;
}

static void
test_sixel_basic(void)
{
	enable_sixel();
	feed("\x1b[c");				/* DA1 now claims Sixel */
	TEST_ASSERT_EQUAL_STRING("\x1b[?64;4;6;22c", reply);

	/* Two red columns, six pixels tall, at the home cell. */
	feed("\x1bPq#1;2;100;0;0#1~~\x1b\\");
	unsigned red = tile_px(0, 0, 0, 0);
	TEST_ASSERT_EQUAL_HEX16(0xf800, term.graphics.palette[red]);
	TEST_ASSERT_EQUAL(red, tile_px(0, 0, 1, 5));
	TEST_ASSERT_EQUAL(term.graphics.transparent, tile_px(0, 0, 2, 0));
	TEST_ASSERT_EQUAL(term.graphics.transparent, tile_px(0, 0, 0, 6));
	TEST_ASSERT_FALSE(cell_at(0, 1)->attr & CELL_GRAPHIC);
	/* Cursor: left column of the image, on the line below it. */
	TEST_ASSERT_EQUAL(1, term.screen->cursor_row);
	TEST_ASSERT_EQUAL(0, term.screen->cursor_col);

	/* Text over the picture makes the cell text again; its tile is
	 * reclaimed. */
	feed("\x1b[HA");
	TEST_ASSERT_FALSE(cell_at(0, 0)->attr & CELL_GRAPHIC);
	TEST_ASSERT_EQUAL(0, graphics_tiles_in_use(&term));
}

static void
test_sixel_runs_and_bands(void)
{
	enable_sixel();
	/* A 10-pixel run crosses into the second cell; '-' starts a band
	 * six pixels down; HLS 0;50;100 is DEC blue. */
	feed("\x1b[2;3H\x1bP0;1;0q#2;1;0;50;100#2!10~-~\x1b\\");
	unsigned blue = tile_px(1, 2, 0, 0);
	TEST_ASSERT_EQUAL_HEX16(0x001f, term.graphics.palette[blue]);
	TEST_ASSERT_EQUAL(blue, tile_px(1, 3, 1, 0));
	TEST_ASSERT_EQUAL(term.graphics.transparent, tile_px(1, 3, 2, 0));
	TEST_ASSERT_EQUAL(blue, tile_px(1, 2, 0, 11));
	TEST_ASSERT_EQUAL(term.graphics.transparent, tile_px(1, 2, 1, 11));
	TEST_ASSERT_EQUAL(2, term.screen->cursor_row);
	TEST_ASSERT_EQUAL(2, term.screen->cursor_col);
}

static void
test_sixel_scrolls(void)
{
	enable_sixel();
	/* 36 px tall (three cells of 16) from the last row: the screen
	 * scrolls so the image fits, then once more for the cursor. */
	feed("\x1b[30;1H\x1bPq~-~-~-~-~-~\x1b\\");
	TEST_ASSERT_TRUE(cell_at(26, 0)->attr & CELL_GRAPHIC);
	TEST_ASSERT_TRUE(cell_at(28, 0)->attr & CELL_GRAPHIC);
	TEST_ASSERT_FALSE(cell_at(29, 0)->attr & CELL_GRAPHIC);
	TEST_ASSERT_EQUAL(29, term.screen->cursor_row);

	/* DECSDM: top-left of the screen, no scrolling, cursor stays. */
	feed("\x1b[2J\x1b[5;5H\x1b[?80h\x1bPq~\x1b\\");
	TEST_ASSERT_TRUE(cell_at(0, 0)->attr & CELL_GRAPHIC);
	TEST_ASSERT_EQUAL(4, term.screen->cursor_row);
	TEST_ASSERT_EQUAL(4, term.screen->cursor_col);
}

static void
test_sixel_queries_and_off(void)
{
	enable_sixel();
	feed("\x1b[?1;1;0S");
	TEST_ASSERT_EQUAL_STRING("\x1b[?1;0;256S", reply);
	reply_len = 0;
	feed("\x1b[?2;1;0S");
	TEST_ASSERT_EQUAL_STRING("\x1b[?2;0;640;480S", reply);

	/* Sixel switched off: the image is swallowed, nothing drawn. */
	struct term_options options = term.options;
	options.sixel = false;
	TEST_ASSERT_TRUE(term_configure(&term, term.font_source, &options));
	feed("\x1bPq~~\x1b\\ok");
	TEST_ASSERT_FALSE(cell_at(0, 0)->attr & CELL_GRAPHIC);
	TEST_ASSERT_EQUAL(glyph('o'), cell_at(0, 0)->glyph);
}

static void
test_sixel_after_font_switch(void)
{
	enable_sixel();
	feed("\x1bPq~\x1b\\");
	TEST_ASSERT_TRUE(cell_at(0, 0)->attr & CELL_GRAPHIC);
	/* The pool is handed back and re-taken around the rebuild. */
	TEST_ASSERT_TRUE(term_set_font(&term, font_builtin_find("notjam-clean-13")));
	TEST_ASSERT_NOT_NULL(term.graphics.pool);
	TEST_ASSERT_NOT_EQUAL(0, term.graphics.tiles);
	TEST_ASSERT_EQUAL(term.font.width * term.font.height,
	    term.graphics.tile_bytes);
	feed("\x1bPq~\x1b\\");
	TEST_ASSERT_TRUE(cell_at(0, 0)->attr & CELL_GRAPHIC);
	TEST_ASSERT_EQUAL(1, term.screen->cursor_row);
}

/* --- Media Copy -------------------------------------------------------- */

static char printed[4096];
static size_t printed_len;
static unsigned print_jobs;
static enum term_printer_status printer_state;

static bool
fake_print(const uint8_t *bytes, size_t len, void *ctx)
{
	(void)ctx;
	memcpy(printed + printed_len, bytes, len);
	printed_len += len;
	printed[printed_len] = '\0';
	return true;
}

static void
fake_job_done(void *ctx)
{
	(void)ctx;
	print_jobs++;
}

static enum term_printer_status
fake_status(void *ctx)
{
	(void)ctx;
	return printer_state;
}

static void
attach_printer(void)
{
	static const struct term_printer printer = {
		.write = fake_print, .job_done = fake_job_done,
		.status = fake_status,
	};
	printed_len = 0;
	printed[0] = '\0';
	print_jobs = 0;
	printer_state = TERM_PRINTER_READY;
	term_set_printer(&term, &printer);
}

static void
test_print_screen_and_line(void)
{
	attach_printer();
	feed("hello\r\n\r\nworld  \x1b[i");
	/* 30 rows, trailing blanks dropped, CR LF each. */
	TEST_ASSERT_EQUAL_STRING_LEN("hello\r\n\r\nworld\r\n\r\n", printed,
	    18);
	unsigned lines = 0;
	for (size_t i = 0; i < printed_len; i++)
		lines += printed[i] == '\n';
	TEST_ASSERT_EQUAL(30, lines);
	TEST_ASSERT_EQUAL(1, print_jobs);

	/* Without DECPEX only the scrolling region is printed. */
	printed_len = 0;
	feed("\x1b[1;2r\x1b[0i");
	TEST_ASSERT_EQUAL_STRING("hello\r\n\r\n", printed);

	/* Print cursor line. */
	printed_len = 0;
	feed("\x1b[r\x1b[3;1H\x1b[?1i");
	TEST_ASSERT_EQUAL_STRING("world\r\n", printed);
}

static void
test_auto_print(void)
{
	attach_printer();
	feed("\x1b[?5iabc\r\ndef\r\n\x1b[?4ighi\r\n");
	TEST_ASSERT_EQUAL_STRING("abc\r\ndef\r\n", printed);
	TEST_ASSERT_EQUAL(glyph('g'), cell_at(2, 0)->glyph);	/* still shown */
}

static void
test_printer_controller(void)
{
	attach_printer();
	/* Split across chunks, mid-sequence both ways. */
	feed("x\x1b[");
	feed("5iHEL");
	feed("LO\x1b");
	feed("[4iy");
	TEST_ASSERT_EQUAL_STRING("HELLO", printed);
	TEST_ASSERT_EQUAL(1, print_jobs);
	TEST_ASSERT_EQUAL(glyph('x'), cell_at(0, 0)->glyph);
	TEST_ASSERT_EQUAL(glyph('y'), cell_at(0, 1)->glyph);

	/* Look-alikes go where they belong: ESC [ 5 m is blink. */
	printed_len = 0;
	printed[0] = '\0';
	feed("\x1b[5mZ\x1b[0m");
	TEST_ASSERT_EQUAL(0, printed_len);
	TEST_ASSERT_EQUAL(glyph('Z'), cell_at(0, 2)->glyph);
	TEST_ASSERT_TRUE(cell_at(0, 2)->attr & CELL_BLINK);
	/* ...and inside controller mode, ESC [ 5 m is printer data. */
	feed("\x1b[5i\x1b[5m\x1b[4i");
	TEST_ASSERT_EQUAL_STRING("\x1b[5m", printed);
}

static void
test_printer_status(void)
{
	feed("\x1b[?15n");
	TEST_ASSERT_EQUAL_STRING("\x1b[?13n", reply);	/* no printer */
	attach_printer();
	reply_len = 0;
	feed("\x1b[?15n");
	TEST_ASSERT_EQUAL_STRING("\x1b[?10n", reply);
	printer_state = TERM_PRINTER_NOT_READY;
	reply_len = 0;
	feed("\x1b[?15n");
	TEST_ASSERT_EQUAL_STRING("\x1b[?11n", reply);
}

/* Sixel at fewer bits a pixel: packed tiles, a smaller palette. */
static void
use_sixel_depth(unsigned bpp)
{
	struct term_options options = term.options;
	options.sixel_bpp = (uint8_t)bpp;
	TEST_ASSERT_TRUE(term_configure(&term, term.font_source, &options));
	enable_sixel();
	TEST_ASSERT_EQUAL(bpp, term.graphics.bpp);
}

/* Count each palette slot over the cell at (row, col). */
static void
count_slots(unsigned row, unsigned col, unsigned counts[256])
{
	memset(counts, 0, 256 * sizeof(unsigned));
	for (unsigned y = 0; y < term.graphics.tile_height; y++)
		for (unsigned x = 0; x < term.graphics.tile_width; x++)
			counts[tile_px(row, col, x, y)]++;
}

static void
test_sixel_depths(void)
{
	unsigned counts[256];

	/* 4 bits: the fixed CGA palette, dithered. */
	use_sixel_depth(4);
	TEST_ASSERT_EQUAL(4, term.graphics.tile_row_bytes);	/* 8 px */
	TEST_ASSERT_EQUAL(15, term.graphics.palette_used);
	TEST_ASSERT_EQUAL_HEX16(0xa800, term.graphics.palette[4]); /* red */
	/* A 40% blue 8x12 block (two bands), unpainted below: between
	 * black and CGA blue (0x0000aa), so a mix of the two. */
	feed("\x1b[H\x1bPq#1;2;0;0;40#1!8~-#1!8~\x1b\\");
	count_slots(0, 0, counts);
	TEST_ASSERT_EQUAL(8 * 12, counts[0] + counts[1]);
	TEST_ASSERT_TRUE(counts[0] > 8 && counts[1] > 8);	/* dithered */
	TEST_ASSERT_EQUAL(8 * 4, counts[15]);	/* rows 12-15 untouched */

	/* 2 bits: black, grey, white. A 25% grey is mostly a mix of black
	 * and grey. */
	use_sixel_depth(2);
	TEST_ASSERT_EQUAL(3, term.graphics.palette_used);
	feed("\x1b[H\x1bPq#1;2;25;25;25#1!8~-#1!8~-#1!8~\x1b\\");
	count_slots(0, 0, counts);
	TEST_ASSERT_TRUE(counts[0] > 16 && counts[1] > 16);
	TEST_ASSERT_EQUAL(0, counts[2]);			/* no white */

	/* The renderer unpacks 2-bit rows: white, transparent, white. */
	feed("\x1b[2J\x1b[2;1H\x1bPq#1;2;100;100;100#1~?~\x1b\\");
	uint16_t line[640];
	render_scanline(line, render.y_offset + term.font.height, &render);
	TEST_ASSERT_EQUAL_HEX16(0xffff, line[render.x_offset]);
	TEST_ASSERT_EQUAL_HEX16(cell_at(1, 0)->bg, line[render.x_offset + 1]);
	TEST_ASSERT_EQUAL_HEX16(0xffff, line[render.x_offset + 2]);

	/* 1 bit: ink (the foreground) or nothing. A 50% grey is about half
	 * ink, half see-through. */
	use_sixel_depth(1);
	TEST_ASSERT_EQUAL(1, term.graphics.palette_used);
	feed("\x1b[H\x1bPq#1;2;50;50;50#1!8~-#1!8~-#1!8~\x1b\\");
	count_slots(0, 0, counts);
	TEST_ASSERT_TRUE(counts[0] > 32 && counts[0] < 96);	/* ink */
}

static void
test_decbi_decfi(void)
{
	feed("\x1b[1;5H\x1b" "6");			/* DECBI: just moves */
	TEST_ASSERT_EQUAL(3, term.screen->cursor_col);
	feed("\x1b" "9\x1b" "9");			/* DECFI twice */
	TEST_ASSERT_EQUAL(5, term.screen->cursor_col);
	feed("\x1b[1;1H\x1b" "6");			/* left edge: nothing */
	TEST_ASSERT_EQUAL(0, term.screen->cursor_col);

	/* At the left margin the region scrolls right (esctest's case). */
	feed("\x1b[3;2Habcde\x1b[4;2Hfghij\x1b[5;2Hklmno"
	    "\x1b[?69h\x1b[3;5s\x1b[4;6r\x1b[5;3H\x1b" "6");
	TEST_ASSERT_EQUAL(glyph('f'), cell_at(3, 1)->glyph);
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(3, 2)->glyph);
	TEST_ASSERT_EQUAL(glyph('g'), cell_at(3, 3)->glyph);
	TEST_ASSERT_EQUAL(glyph('h'), cell_at(3, 4)->glyph);
	TEST_ASSERT_EQUAL(glyph('j'), cell_at(3, 5)->glyph);
	TEST_ASSERT_EQUAL(glyph('c'), cell_at(2, 3)->glyph);	/* above: kept */
	/* ...and DECFI at the right margin scrolls it back left. */
	feed("\x1b[5;5H\x1b" "9");
	TEST_ASSERT_EQUAL(glyph('g'), cell_at(3, 2)->glyph);
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(3, 4)->glyph);
}

static void
test_window_ops(void)
{
	feed("\x1b]0;both\x07\x1b]2;window\x07");
	feed("\x1b[21t");
	TEST_ASSERT_EQUAL_STRING("\x1b]lwindow\x1b\\", reply);
	reply_len = 0;
	feed("\x1b[20t");
	TEST_ASSERT_EQUAL_STRING("\x1b]Lboth\x1b\\", reply);

	/* Push both, change both, pop the icon only. */
	feed("\x1b[22;0t\x1b]1;x\x07\x1b]2;x\x07\x1b[23;1t");
	reply_len = 0;
	feed("\x1b[20t\x1b[21t");
	TEST_ASSERT_EQUAL_STRING("\x1b]Lboth\x1b\\\x1b]lx\x1b\\", reply);
	/* That pop used the entry up: popping the title does nothing. */
	reply_len = 0;
	feed("\x1b[23;2t\x1b[21t");
	TEST_ASSERT_EQUAL_STRING("\x1b]lx\x1b\\", reply);
	/* DECID answers as DA1. */
	reply_len = 0;
	feed("\x1bZ");
	TEST_ASSERT_EQUAL_STRING("\x1b[?64;6;22c", reply);

	/* Iconify and move are remembered for their reports. */
	reply_len = 0;
	feed("\x1b[2t\x1b[11t\x1b[1t\x1b[11t\x1b[3;12;34t\x1b[13t");
	TEST_ASSERT_EQUAL_STRING("\x1b[2t\x1b[1t\x1b[3;12;34t", reply);
}

static void
test_saved_cursor_per_screen(void)
{
	/* Save on the main screen, save elsewhere on the alternate,
	 * restore on main: the main screen's save. */
	feed("\x1b[3;2H\x1b" "7\x1b[?1047h\x1b[7;6H\x1b" "7\x1b[?1047l"
	    "\x1b[1;1H\x1b" "8");
	TEST_ASSERT_EQUAL(2, term.screen->cursor_row);
	TEST_ASSERT_EQUAL(1, term.screen->cursor_col);
	/* The same with xterm's original mode 47. */
	feed("\x1b[3;2H\x1b" "7\x1b[?47h\x1b[7;6H\x1b" "7\x1b[?47l"
	    "\x1b[1;1H\x1b" "8");
	TEST_ASSERT_EQUAL(2, term.screen->cursor_row);
	/* 1049 still brings the cursor back. */
	feed("\x1b[5;5H\x1b[?1049h\x1b[10;10H\x1b[?1049l");
	TEST_ASSERT_EQUAL(4, term.screen->cursor_row);
	TEST_ASSERT_EQUAL(4, term.screen->cursor_col);
}

static void
test_index_outside_lr_margins(void)
{
	feed("\x1b[2;5r\x1b[?69h\x1b[2;5s\x1b[5;3Hx");
	feed("\x1b[5;6H\x1b" "D");		/* IND right of the margins */
	TEST_ASSERT_EQUAL(4, term.screen->cursor_row);
	TEST_ASSERT_EQUAL(glyph('x'), cell_at(4, 2)->glyph);	/* no scroll */
	feed("\x1b[2;6H\x1b" "M");		/* RI at the top margin */
	TEST_ASSERT_EQUAL(1, term.screen->cursor_row);
	TEST_ASSERT_EQUAL(glyph('x'), cell_at(4, 2)->glyph);
	feed("\x1b[5;3H\x1b" "D");		/* inside: scrolls */
	TEST_ASSERT_EQUAL(glyph('x'), cell_at(3, 2)->glyph);
}

static void
test_text_lr_margins(void)
{
	/* Margins 5..10: printing wraps at 10 to column 5 of the next line. */
	feed("\x1b[?69h\x1b[5;10s\x1b[1;9Habcd");
	TEST_ASSERT_EQUAL(glyph('a'), cell_at(0, 8)->glyph);
	TEST_ASSERT_EQUAL(glyph('b'), cell_at(0, 9)->glyph);
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 10)->glyph);
	TEST_ASSERT_EQUAL(glyph('c'), cell_at(1, 4)->glyph);
	TEST_ASSERT_EQUAL(glyph('d'), cell_at(1, 5)->glyph);
	/* Autowrap off: stuck at the right margin, last char wins. */
	feed("\x1b[?7l\x1b[3;9Hxyz");
	TEST_ASSERT_EQUAL(glyph('z'), cell_at(2, 9)->glyph);
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(2, 10)->glyph);
	feed("\x1b[?7h");
}

static void
test_decscl_levels(void)
{
	/* Level 3 (VT320): no left/right margins. */
	feed("\x1b[63;1\"p\x1b[?69h\x1b[5;6s\x1b[1;5Habc");
	TEST_ASSERT_EQUAL(7, term.screen->cursor_col);
	/* Level 2 (VT220): DECRQM isn't answered at all. */
	reply_len = 0;
	reply[0] = '\0';
	feed("\x1b[62;1\"p\x1b[?7$p\x1b[4$p");
	TEST_ASSERT_EQUAL(0, reply_len);
	/* DECRQSS reports the level, capped at the emulation's (64). */
	feed("\x1b[65;1\"p\x1bP$q\"p\x1b\\");
	TEST_ASSERT_EQUAL_STRING("\x1bP1$r64;1\"p\x1b\\", reply);
}

static void
test_rep_margins(void)
{
	/* REP prints like text: wraps at the right margin (2..4) to the left
	 * margin of the next line. */
	feed("\x1b[?69h\x1b[2;4s\x1b[1;2Ha\x1b[3b");
	TEST_ASSERT_EQUAL(glyph('a'), cell_at(0, 3)->glyph);
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 4)->glyph);
	TEST_ASSERT_EQUAL(glyph('a'), cell_at(1, 1)->glyph);
}

static void
test_xtsave(void)
{
	/* libvterm's own mode (DECAWM) and one of term.c's (DECPEX, 19). */
	feed("\x1b[?7h\x1b[?19h\x1b[?7;19s\x1b[?7l\x1b[?19l\x1b[?7;19r");
	reply_len = 0;
	reply[0] = '\0';
	feed("\x1b[?7$p\x1b[?19$p");
	TEST_ASSERT_EQUAL_STRING("\x1b[?7;1$y\x1b[?19;1$y", reply);
	/* A mode never saved is left as it is. */
	feed("\x1b[?6h\x1b[?6r");
	reply_len = 0;
	reply[0] = '\0';
	feed("\x1b[?6$p");
	TEST_ASSERT_EQUAL_STRING("\x1b[?6;1$y", reply);
	feed("\x1b[?6l");
}

static void
test_tab_margins(void)
{
	/* Margins 10..20: tabs from column 1 go 9, 17, then stop at 20. */
	feed("\x1b[?69h\x1b[10;20s\x1b[1;1H\t\t\t\t");
	reply_len = 0;
	reply[0] = '\0';
	feed("\x1b[6n");
	TEST_ASSERT_EQUAL_STRING("\x1b[1;20R", reply);
	/* CBT ignores the left margin. */
	feed("\x1b[3Z");
	reply_len = 0;
	reply[0] = '\0';
	feed("\x1b[6n");
	TEST_ASSERT_EQUAL_STRING("\x1b[1;1R", reply);
	feed("\x1b[s\x1b[?69l");
}

static void
test_more_fix(void)
{
	/* Fill row 1, then tab: with mode 41 the tab lands on row 2. */
	char line[GRID_MAX_COLS + 1];
	unsigned cols = term.screen->cols;

	memset(line, 'x', cols);
	line[cols] = '\0';
	feed("\x1b[?7h\x1b[?41h\x1b[1;1H");
	feed(line);
	feed("\t");
	reply_len = 0;
	reply[0] = '\0';
	feed("\x1b[6n");
	TEST_ASSERT_EQUAL_STRING("\x1b[2;9R", reply);
	feed("\x1b[?41l");
}

static void
test_altbuf_47(void)
{
	/* DECSET 47 switches screens; writing there shows there. */
	feed("\x1b[64;1\"p\x1b[!p\x1b[8;25;80t\x1b[?1047l\x1b[?1049l"
	    "\x1b[?47l\x1b[?69l\x1b[?7h\x1b[?41l\x1b[2J");
	feed("abc\r\nabc\x1b[?47h\x1b[2J\x1b[2;1Hdef\r\ndef");
	TEST_ASSERT_TRUE(term.screen == &term.alternate);
	TEST_ASSERT_EQUAL(glyph('d'), cell_at(1, 0)->glyph);
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 0)->glyph);
	feed("\x1b[?47l");
	TEST_ASSERT_EQUAL(glyph('a'), cell_at(0, 0)->glyph);
	/* 47 never clears: the alternate keeps "def" for next time. */
	feed("\x1b[?47h");
	TEST_ASSERT_EQUAL(glyph('d'), cell_at(1, 0)->glyph);
	/* 1047 clears on the way out... */
	feed("\x1b[?1047l\x1b[?47h");
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(1, 0)->glyph);
	/* ...and 1049 on the way in. */
	feed("\x1b[2;1Hy\x1b[?47l\x1b[?1049h");
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(1, 0)->glyph);
	feed("\x1b[?1049l");
	TEST_ASSERT_EQUAL(glyph('a'), cell_at(0, 0)->glyph);
}

static void
test_hpa_origin(void)
{
	/* Margins rows 6..11, columns 5..10, DECOM: HPA 2 is column 6. */
	feed("\x1b[6;11r\x1b[?69h\x1b[5;10s\x1b[?6h\x1b[2`");
	TEST_ASSERT_EQUAL(5, term.screen->cursor_col);
	feed("\x1b[3G");
	TEST_ASSERT_EQUAL(6, term.screen->cursor_col);
	feed("\x1b[?6l\x1b[s\x1b[?69l\x1b[r");
}

static void
test_osc104_specials(void)
{
	/* A bare OSC 104 resets the special colours too (as 4;256+). */
	feed("\x1b]4;256;rgb:8080/8080/8080\x1b\\\x1b]104\x1b\\");
	reply_len = 0;
	reply[0] = '\0';
	feed("\x1b]5;0;?\x1b\\");
	TEST_ASSERT_NULL(strstr(reply, "8080"));
	/* So does OSC 104;257 for special colour 1. */
	feed("\x1b]5;1;rgb:8080/8080/8080\x1b\\\x1b]104;257\x1b\\");
	reply_len = 0;
	reply[0] = '\0';
	feed("\x1b]5;1;?\x1b\\");
	TEST_ASSERT_NULL(strstr(reply, "8080"));
	TEST_ASSERT_NOT_NULL(strstr(reply, "\x1b]5;1;rgb:"));
}

static void
test_iso_protection(void)
{
	/* SPA ... EPA protects "ab"; EL then spares it, ECH too. */
	feed("\x1b[2J\x1b[1;1H\x1bVab\x1bWcd\r\x1b[2K");
	TEST_ASSERT_EQUAL(glyph('a'), cell_at(0, 0)->glyph);
	TEST_ASSERT_EQUAL(glyph('b'), cell_at(0, 1)->glyph);
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 2)->glyph);
	feed("\x1b[1;1H\x1b[4X");
	TEST_ASSERT_EQUAL(glyph('a'), cell_at(0, 0)->glyph);
	/* DECSERA doesn't honour ISO protection. */
	feed("\x1b[1;1;1;2${");
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 1)->glyph);
	/* DECSCA protection doesn't stop a plain ED. */
	feed("\x1b[1\"qx\x1b[0\"q\x1b[2J");
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 0)->glyph);
	TEST_ASSERT_EQUAL(glyph(' '), cell_at(0, 2)->glyph);
}

/* --- the status line and user lights (status.c) ------------------------ */

static void
set_status_mode(uint8_t mode)
{
	struct term_options options = term.options;

	options.status_mode = mode;
	options.peek_seconds = 3;
	TEST_ASSERT_TRUE(term_configure(&term, term.font_source, &options));
}

/* A row of status cells as text, for comparing. */
static void
status_text(char *out, unsigned from, unsigned count)
{
	for (unsigned i = 0; i < count; i++) {
		uint16_t index = term.status.cells[from + i].glyph;
		out[i] = '?';
		for (unsigned c = 0x20; c < 0x7f; c++)
			if (glyph(c) == index) {
				out[i] = (char)c;
				break;
			}
	}
	out[count] = '\0';
}

static void
test_decll(void)
{
	feed("\x1b[1;3q");
	TEST_ASSERT_EQUAL_HEX8(0x05, term.status_lights);
	feed("\x1b[21;4q");		/* L1 off, L4 on */
	TEST_ASSERT_EQUAL_HEX8(0x0c, term.status_lights);
	feed("\x1b[5;25;2q");		/* out of range ones ignored */
	TEST_ASSERT_EQUAL_HEX8(0x0e, term.status_lights);
	feed("\x1b[q");			/* bare: all off */
	TEST_ASSERT_EQUAL_HEX8(0x00, term.status_lights);
	feed("\x1b[2;0;4q");		/* 0 in the middle clears what's before */
	TEST_ASSERT_EQUAL_HEX8(0x08, term.status_lights);
	feed("\x1b[!p");		/* DECSTR leaves them */
	TEST_ASSERT_EQUAL_HEX8(0x08, term.status_lights);
	feed("\x1b" "c");		/* RIS turns them off */
	TEST_ASSERT_EQUAL_HEX8(0x00, term.status_lights);
}

static void
test_decssdt(void)
{
	set_status_mode(TERM_STATUS_BOTTOM);
	TEST_ASSERT_EQUAL(TERM_STATUS_INDICATOR, term.status_type);
	feed("\x1b[0$~");
	TEST_ASSERT_EQUAL(TERM_STATUS_NONE, term.status_type);
	feed("\x1bP$q$~\x1b\\");
	TEST_ASSERT_EQUAL_STRING("\x1bP1$r0$~\x1b\\", reply);
	feed("\x1b[2$~");		/* host-writable: refused */
	TEST_ASSERT_EQUAL(TERM_STATUS_NONE, term.status_type);
	feed("\x1b[1$~");
	TEST_ASSERT_EQUAL(TERM_STATUS_INDICATOR, term.status_type);
	feed("\x1b[0$~\x1b" "c");	/* RIS: back to SET-UP's */
	TEST_ASSERT_EQUAL(TERM_STATUS_INDICATOR, term.status_type);
	set_status_mode(TERM_STATUS_HIDDEN);
	TEST_ASSERT_EQUAL(TERM_STATUS_NONE, term.status_type);
}

/* Bottom and Top take a row from the terminal; the renderer lays it out. */
static void
test_status_row_layout(void)
{
	TEST_ASSERT_EQUAL(30, term.screen->rows);
	set_status_mode(TERM_STATUS_BOTTOM);
	TEST_ASSERT_EQUAL(29, term.screen->rows);
	TEST_ASSERT_EQUAL(0, render.line_row[0]);
	TEST_ASSERT_EQUAL(28, render.line_row[29 * 16 - 1]);
	TEST_ASSERT_EQUAL(RENDER_LINE_STATUS, render.line_row[29 * 16]);
	TEST_ASSERT_EQUAL(15, render.line_sub[479]);

	set_status_mode(TERM_STATUS_TOP);	/* same rows, moved */
	TEST_ASSERT_EQUAL(29, term.screen->rows);
	TEST_ASSERT_EQUAL(RENDER_LINE_STATUS, render.line_row[0]);
	TEST_ASSERT_EQUAL(0, render.line_sub[0]);
	TEST_ASSERT_EQUAL(0, render.line_row[16]);
	TEST_ASSERT_EQUAL(28, render.line_row[479]);

	set_status_mode(TERM_STATUS_PEEK_BOTTOM);	/* no row of its own */
	TEST_ASSERT_EQUAL(30, term.screen->rows);
	TEST_ASSERT_EQUAL(29, render.line_row[479]);
}

static void
test_status_indicator(void)
{
	char text[16];

	set_status_mode(TERM_STATUS_BOTTOM);
	term_status_text(&term, "Printer");
	feed("\x1b[2q\x1b[4h\x1b[12;40H");
	term_status_poll(&term, 1000, true);

	status_text(text, 0, 12);
	TEST_ASSERT_EQUAL_STRING(" L1  L2  L3 ", text);
	/* Bar: the theme swapped; a lit light: the theme's own colours. */
	TEST_ASSERT_EQUAL_HEX16(term.default_bg, term.status.cells[0].fg);
	TEST_ASSERT_EQUAL_HEX16(term.default_fg, term.status.cells[0].bg);
	TEST_ASSERT_EQUAL_HEX16(term.default_fg, term.status.cells[4].fg);
	TEST_ASSERT_EQUAL_HEX16(term.default_bg, term.status.cells[4].bg);
	status_text(text, 17, 15);
	TEST_ASSERT_EQUAL_STRING("Printer  Insert", text);
	status_text(text, 74, 5);
	TEST_ASSERT_EQUAL_STRING("12,40", text);
	/* Indicator up: no corner lights. */
	TEST_ASSERT_NULL(render.overlay[RENDER_OVERLAY_LIGHTS]);

	/* DECSSDT 0: a blank row in the screen's own colours, and the
	 * lights go to the corner. */
	feed("\x1b[0$~");
	term_status_poll(&term, 1016, true);
	status_text(text, 0, 4);
	TEST_ASSERT_EQUAL_STRING("    ", text);
	TEST_ASSERT_EQUAL_HEX16(term.default_bg, term.status.cells[0].bg);
	TEST_ASSERT_NOT_NULL(render.overlay[RENDER_OVERLAY_LIGHTS]);
}

static void
test_status_lights_corner(void)
{
	const struct render_overlay *over;
	char text[8];

	term_status_poll(&term, 0, true);	/* hidden: nothing lit */
	TEST_ASSERT_NULL(render.overlay[RENDER_OVERLAY_LIGHTS]);
	feed("\x1b[1;3q");
	term_status_poll(&term, 16, true);
	over = render.overlay[RENDER_OVERLAY_LIGHTS];
	TEST_ASSERT_NOT_NULL(over);
	TEST_ASSERT_EQUAL(0, over->row);
	TEST_ASSERT_EQUAL(7, over->cols);
	TEST_ASSERT_EQUAL(80 - 7, over->col);
	for (unsigned i = 0; i < 7; i++) {
		uint16_t index = over->cells[i].glyph;
		text[i] = index == glyph('L') ? 'L' : index == glyph('1') ?
		    '1' : index == glyph('3') ? '3' : index == glyph(' ') ?
		    ' ' : '?';
	}
	text[7] = '\0';
	TEST_ASSERT_EQUAL_STRING(" L1 L3 ", text);
	term_status_poll(&term, 32, false);	/* SET-UP up: none */
	TEST_ASSERT_NULL(render.overlay[RENDER_OVERLAY_LIGHTS]);
	feed("\x1b[0q");
	term_status_poll(&term, 48, true);
	TEST_ASSERT_NULL(render.overlay[RENDER_OVERLAY_LIGHTS]);
}

/* Peek: news slides the row up over the last text row, then away. */
static void
test_status_peek(void)
{
	uint32_t now = 0;

	set_status_mode(TERM_STATUS_PEEK_BOTTOM);
	/* Let the first peek (the type became "indicator") run out. */
	for (; now < 5000; now += 16)
		term_status_poll(&term, now, true);
	TEST_ASSERT_EQUAL(0, term.status.peek_lines);
	TEST_ASSERT_EQUAL(29, render.line_row[479]);

	feed("\x1b[5;5H");		/* cursor moves aren't news */
	term_status_poll(&term, now, true);
	TEST_ASSERT_EQUAL(0, term.status.peek_lines);

	feed("\x1b[2q");		/* a light is */
	term_status_poll(&term, now, true);
	TEST_ASSERT_EQUAL(2, term.status.peek_lines);	/* 16 / 8 a frame */
	TEST_ASSERT_EQUAL(RENDER_LINE_STATUS, render.line_row[478]);
	TEST_ASSERT_EQUAL(0, render.line_sub[478]);	/* its top row */
	TEST_ASSERT_EQUAL(29, render.line_row[477]);
	/* Half-way in, the lights are still in the corner. */
	TEST_ASSERT_NOT_NULL(render.overlay[RENDER_OVERLAY_LIGHTS]);
	for (int i = 0; i < 7; i++)
		term_status_poll(&term, now += 16, true);
	TEST_ASSERT_EQUAL(16, term.status.peek_lines);
	TEST_ASSERT_EQUAL(RENDER_LINE_STATUS, render.line_row[464]);
	TEST_ASSERT_EQUAL(0, render.line_sub[464]);
	TEST_ASSERT_NULL(render.overlay[RENDER_OVERLAY_LIGHTS]);

	/* 3 s later it slides back down and the text row returns. */
	now += 3000;
	for (int i = 0; i < 8; i++)
		term_status_poll(&term, now += 16, true);
	TEST_ASSERT_EQUAL(0, term.status.peek_lines);
	TEST_ASSERT_EQUAL(29, render.line_row[464]);
	TEST_ASSERT_EQUAL(29, render.line_row[479]);
	TEST_ASSERT_EQUAL(15, render.line_sub[479]);

	/* A message is news; it running out isn't. */
	term_status_message(&term, "Saved /screens/0001.bmp", now);
	term_status_poll(&term, now += 16, true);
	TEST_ASSERT_EQUAL(2, term.status.peek_lines);
	for (int i = 0; i < 400; i++)
		term_status_poll(&term, now += 16, true);
	TEST_ASSERT_EQUAL(0, term.status.peek_lines);
	TEST_ASSERT_EQUAL('\0', term.status.message[0]);
}

/* Peek top: the row comes down over row 0, bottom glyph rows first. */
static void
test_status_peek_top(void)
{
	uint32_t now = 0;

	set_status_mode(TERM_STATUS_PEEK_TOP);
	term_status_poll(&term, now, true);
	TEST_ASSERT_EQUAL(2, term.status.peek_lines);
	TEST_ASSERT_EQUAL(RENDER_LINE_STATUS, render.line_row[0]);
	TEST_ASSERT_EQUAL(14, render.line_sub[0]);
	TEST_ASSERT_EQUAL(15, render.line_sub[1]);
	TEST_ASSERT_EQUAL(0, render.line_row[2]);
	TEST_ASSERT_EQUAL(2, render.line_sub[2]);
}

/* A UTF-8 character split between two feeds (a USB packet boundary). */
static void
test_utf8_split_feed(void)
{
	feed("A\xe2\x94");
	feed("\x80" "B\r\nC");
	TEST_ASSERT_EQUAL(glyph('A'), cell_at(0, 0)->glyph);
	TEST_ASSERT_EQUAL(glyph(0x2500), cell_at(0, 1)->glyph);
	TEST_ASSERT_EQUAL(glyph('B'), cell_at(0, 2)->glyph);
	TEST_ASSERT_EQUAL(glyph('C'), cell_at(1, 0)->glyph);
	/* Split after the first byte, too. */
	feed("\xe2");
	feed("\x94\x82" "D");
	TEST_ASSERT_EQUAL(glyph(0x2502), cell_at(1, 1)->glyph);
	TEST_ASSERT_EQUAL(glyph('D'), cell_at(1, 2)->glyph);
}

/* What USB keyboard keys send (term_key_bytes), against xterm. */
static void
expect_key(enum key_code code, uint8_t byte, uint8_t mods,
    const char *expected)
{
	struct key_event key = {.code = code, .byte = byte, .mods = mods};
	uint8_t out[16];
	size_t len = term_key_bytes(&term, &key, out, sizeof(out));

	TEST_ASSERT_EQUAL_MESSAGE(strlen(expected), len, expected);
	if (len > 0)
		TEST_ASSERT_EQUAL_MEMORY(expected, out, len);
}

static void
test_usb_key_bytes(void)
{
	expect_key(KEY_CHAR, 'a', 0, "a");
	expect_key(KEY_CHAR, 0x03, 0, "\x03");			/* Ctrl+C */
	expect_key(KEY_CHAR, 'x', KEY_MOD_ALT, "\x1bx");
	expect_key(KEY_CHAR, '1', KEY_MOD_CTRL, "1");		/* not CSI u */
	expect_key(KEY_UP, 0, 0, "\x1b[A");
	expect_key(KEY_ENTER, 0, 0, "\r");
	expect_key(KEY_BACKSPACE, 0, 0, "\x7f");
	expect_key(KEY_TAB, 0, KEY_MOD_SHIFT, "\x1b[Z");
	expect_key(KEY_F3, 0, 0, "\x1bOR");
	expect_key(KEY_F3, 0, KEY_MOD_CTRL, "\x1b[1;5R");
	expect_key(KEY_DELETE, 0, 0, "\x1b[3~");
	expect_key(KEY_KP_7, 0, 0, "7");
	expect_key(KEY_PRINT_SCREEN, 0, 0, "");
	/* The terminal's modes decide: DECCKM, DECKPAM, LNM. */
	feed("\x1b[?1h\x1b=\x1b[20h");
	expect_key(KEY_UP, 0, 0, "\x1bOA");
	expect_key(KEY_KP_7, 0, 0, "\x1bOw");
	expect_key(KEY_ENTER, 0, 0, "\r\n");
	/* None of it went to the host. */
	TEST_ASSERT_EQUAL(0, reply_len);
}

/* --- scrollback ------------------------------------------------------- */

/* Enough for a few hundred 80-column lines; uint32_t for the alignment. */
static uint32_t history[64 * 1024];

/* Print `count` numbered lines, "line 0" first, each ending in CR LF. */
static void
feed_lines(unsigned count)
{
	char text[24];

	for (unsigned line = 0; line < count; line++) {
		snprintf(text, sizeof(text), "line %u\r\n", line);
		feed(text);
	}
}

/* The number on a "line N" row of `grid`, or -1 if it isn't one. */
static int
line_number(struct grid *grid, unsigned row)
{
	const struct cell *cells = grid_row(grid, row);
	int number = 0;
	unsigned col = 5;

	if (cells[0].glyph != glyph('l') || cells[4].glyph != glyph(' '))
		return -1;
	if ((cells[col].attr & CELL_ERASED) != 0)
		return -1;
	for (; col < grid->cols && (cells[col].attr & CELL_ERASED) == 0; col++) {
		unsigned digit = 0;

		while (digit < 10 && cells[col].glyph != glyph('0' + digit))
			digit++;
		if (digit == 10)
			return -1;
		number = number * 10 + (int)digit;
	}
	return number;
}

/* The ring on its own: trimming, the fill, wrapping, widths. */
static void
test_scrollback_ring(void)
{
	static uint32_t memory[3 * (16 + 8 * 8) / 4];	/* three 8-col slots */
	struct scrollback ring;
	struct cell blank = grid_make_cell(1, 0xffff, 0x0000, CELL_ERASED);
	struct cell bar = grid_make_cell(2, 0x0000, 0x07e0, 0);
	struct cell line[8], out[10];
	uint8_t attr = 0;

	scrollback_init(&ring, memory, sizeof(memory));
	/* No width yet: holds nothing, and says so harmlessly. */
	scrollback_push(&ring, line, 8, ROW_NORMAL, blank);
	TEST_ASSERT_EQUAL_UINT(0, ring.count);
	TEST_ASSERT_FALSE(scrollback_read(&ring, 0, out, 8, &attr, blank));

	scrollback_clear(&ring, 8);
	TEST_ASSERT_EQUAL_UINT(3, ring.capacity);

	/* "AB" then a tail of green bar: two cells stored, bar as fill. */
	for (unsigned col = 0; col < 8; col++)
		line[col] = bar;
	line[0] = grid_make_cell('A', 0xffff, 0, 0);
	line[1] = grid_make_cell('B', 0xffff, 0, 0);
	scrollback_push(&ring, line, 8, ROW_DOUBLE_WIDTH, blank);
	TEST_ASSERT_EQUAL_UINT(1, ring.count);
	/* Read back wider than it was: bar to column 8, blank beyond. */
	TEST_ASSERT_TRUE(scrollback_read(&ring, 0, out, 10, &attr, blank));
	TEST_ASSERT_EQUAL_UINT(ROW_DOUBLE_WIDTH, attr);
	TEST_ASSERT_EQUAL_UINT16('A', out[0].glyph);
	TEST_ASSERT_EQUAL_UINT16('B', out[1].glyph);
	TEST_ASSERT_EQUAL_MEMORY(&bar, &out[2], sizeof(bar));
	TEST_ASSERT_EQUAL_MEMORY(&bar, &out[7], sizeof(bar));
	TEST_ASSERT_EQUAL_MEMORY(&blank, &out[8], sizeof(blank));
	TEST_ASSERT_EQUAL_MEMORY(&blank, &out[9], sizeof(blank));
	/* And narrower: clipped. */
	out[1] = blank;
	TEST_ASSERT_TRUE(scrollback_read(&ring, 0, out, 1, nullptr, blank));
	TEST_ASSERT_EQUAL_UINT16('A', out[0].glyph);
	TEST_ASSERT_EQUAL_MEMORY(&blank, &out[1], sizeof(blank));

	/* A full line (nothing to trim) with a graphic cell in it. */
	for (unsigned col = 0; col < 8; col++)
		line[col] = grid_make_cell((uint16_t)('a' + col), 0xffff, 0, 0);
	line[3].attr |= CELL_GRAPHIC;
	scrollback_push(&ring, line, 8, ROW_NORMAL, blank);
	TEST_ASSERT_TRUE(scrollback_read(&ring, 0, out, 8, &attr, blank));
	TEST_ASSERT_EQUAL_UINT16('a', out[0].glyph);
	TEST_ASSERT_EQUAL_MEMORY(&blank, &out[3], sizeof(blank));
	TEST_ASSERT_EQUAL_UINT16('h', out[7].glyph);
	/* The older line is one further back. */
	TEST_ASSERT_TRUE(scrollback_read(&ring, 1, out, 8, &attr, blank));
	TEST_ASSERT_EQUAL_UINT16('A', out[0].glyph);

	/* Two more: the ring holds three, so "AB" has gone. */
	line[0].glyph = '1';
	scrollback_push(&ring, line, 8, ROW_NORMAL, blank);
	line[0].glyph = '2';
	scrollback_push(&ring, line, 8, ROW_NORMAL, blank);
	TEST_ASSERT_EQUAL_UINT(3, ring.count);
	TEST_ASSERT_EQUAL_UINT32(4, ring.pushed);
	TEST_ASSERT_TRUE(scrollback_read(&ring, 0, out, 8, &attr, blank));
	TEST_ASSERT_EQUAL_UINT16('2', out[0].glyph);
	TEST_ASSERT_TRUE(scrollback_read(&ring, 2, out, 8, &attr, blank));
	TEST_ASSERT_EQUAL_UINT16('a', out[0].glyph);
	TEST_ASSERT_FALSE(scrollback_read(&ring, 3, out, 8, &attr, blank));

	/* A line all of one cell is all fill. */
	for (unsigned col = 0; col < 8; col++)
		line[col] = blank;
	scrollback_push(&ring, line, 8, ROW_NORMAL, blank);
	TEST_ASSERT_TRUE(scrollback_read(&ring, 0, out, 8, &attr, blank));
	TEST_ASSERT_EQUAL_MEMORY(&blank, &out[0], sizeof(blank));
	TEST_ASSERT_EQUAL_MEMORY(&blank, &out[7], sizeof(blank));
}

/* Lines that leave by the top are kept, and can be looked at again. */
static void
test_scrollback_keeps_lines(void)
{
	unsigned rows = term.screen->rows;
	struct grid view;

	/* Without memory: nothing kept, nothing to view. */
	feed_lines(rows + 3);
	TEST_ASSERT_EQUAL_UINT(0, term_scrollback_lines(&term));

	term_set_scrollback(&term, history, sizeof(history));
	feed("\x1b[2J\x1b[H");
	/*
	 * rows + 9 lines, each with its newline: the cursor ends on the
	 * blank row under the last, so 10 lines have left (0..9) and the
	 * screen shows 10.. and that blank row.
	 */
	feed_lines(rows + 9);
	TEST_ASSERT_EQUAL_UINT(10, term_scrollback_lines(&term));
	TEST_ASSERT_EQUAL_UINT32(10, term_scrollback_pushed(&term));
	TEST_ASSERT_EQUAL_INT(10, line_number(term.screen, 0));

	TEST_ASSERT_TRUE(grid_init(&view, term.screen->cols, rows,
	    *cell_at(rows - 1, 0)));
	/* Four back: lines 6..9 from history, then the screen's top. */
	TEST_ASSERT_EQUAL_UINT(4, term_scrollback_view(&term, &view, 4));
	TEST_ASSERT_EQUAL_INT(6, line_number(&view, 0));
	TEST_ASSERT_EQUAL_INT(9, line_number(&view, 3));
	TEST_ASSERT_EQUAL_INT(10, line_number(&view, 4));
	TEST_ASSERT_EQUAL_INT((int)(rows + 5), line_number(&view, rows - 1));
	TEST_ASSERT_FALSE(view.cursor_visible);
	/* Further than there is: clamped to the oldest line. */
	TEST_ASSERT_EQUAL_UINT(10, term_scrollback_view(&term, &view, 500));
	TEST_ASSERT_EQUAL_INT(0, line_number(&view, 0));
	TEST_ASSERT_EQUAL_INT(10, line_number(&view, 10));
	/* Nowhere: nothing to draw. */
	TEST_ASSERT_EQUAL_UINT(0, term_scrollback_view(&term, &view, 0));

	/* The wrong size of view is refused, not overrun. */
	view.rows--;
	TEST_ASSERT_EQUAL_UINT(0, term_scrollback_view(&term, &view, 4));
	view.rows++;
	grid_free(&view);
}

/* What is not history: the alternate screen, and a region lower down. */
static void
test_scrollback_only_from_the_top(void)
{
	unsigned rows = term.screen->rows;
	struct grid view;

	term_set_scrollback(&term, history, sizeof(history));
	feed_lines(rows + 1);
	TEST_ASSERT_EQUAL_UINT(2, term_scrollback_lines(&term));

	/* The alternate screen scrolls into nothing, and has no history. */
	feed("\x1b[?1049h");
	feed_lines(rows + 5);
	TEST_ASSERT_EQUAL_UINT(2, term_scrollback_lines(&term));
	TEST_ASSERT_TRUE(grid_init(&view, term.screen->cols, rows,
	    *cell_at(rows - 1, 0)));
	TEST_ASSERT_EQUAL_UINT(0, term_scrollback_view(&term, &view, 1));
	grid_free(&view);
	feed("\x1b[?1049l");

	/* A region from row 2 down: its lines are the application's. */
	feed("\x1b[2;10r\x1b[10;1H\n\n\n");
	TEST_ASSERT_EQUAL_UINT(2, term_scrollback_lines(&term));
	/* A region from the top, shorter than the screen: kept (xterm). */
	feed("\x1b[1;10r\x1b[10;1H\n\n\n");
	TEST_ASSERT_EQUAL_UINT(5, term_scrollback_lines(&term));
	/* Scrolling the other way keeps nothing. */
	feed("\x1b[r\x1b[H\x1bM\x1bM");
	TEST_ASSERT_EQUAL_UINT(5, term_scrollback_lines(&term));
}

/* What empties it: ED 3, and anything that makes stored cells stale. */
static void
test_scrollback_cleared(void)
{
	unsigned rows = term.screen->rows;

	term_set_scrollback(&term, history, sizeof(history));
	feed_lines(rows + 4);
	TEST_ASSERT_EQUAL_UINT(5, term_scrollback_lines(&term));
	feed("\x1b[3J");
	TEST_ASSERT_EQUAL_UINT(0, term_scrollback_lines(&term));
	/* Still working afterwards. */
	feed("\x1b[2J\x1b[H");
	feed_lines(rows + 1);
	TEST_ASSERT_EQUAL_UINT(2, term_scrollback_lines(&term));

	/* A new font: the glyph indices in history mean other letters. */
	TEST_ASSERT_TRUE(term_set_font(&term,
	    font_builtin_find("notjam-clean-16")));
	TEST_ASSERT_EQUAL_UINT(0, term_scrollback_lines(&term));
	feed_lines(term.screen->rows + 1);
	TEST_ASSERT_EQUAL_UINT(2, term_scrollback_lines(&term));
}

/* 132 columns and back (DECCOLM) keeps the history, at either width. */
static void
test_scrollback_across_deccolm(void)
{
	struct grid view;

	render_set_screen(&render, 1280, 720);
	TEST_ASSERT_TRUE(term_set_font(&term,
	    font_builtin_find("notjam-clean-16")));
	term_set_scrollback(&term, history, sizeof(history));
	unsigned rows = term.screen->rows;

	feed("\x1b[?3h");			/* 132 columns */
	TEST_ASSERT_EQUAL_UINT(132, term.screen->cols);
	feed_lines(rows + 2);
	TEST_ASSERT_EQUAL_UINT(3, term_scrollback_lines(&term));
	feed("\x1b[?3l");			/* back to the full width */
	TEST_ASSERT_EQUAL_UINT(3, term_scrollback_lines(&term));
	feed_lines(rows);			/* one more leaves: "line 0" */
	TEST_ASSERT_EQUAL_UINT(4, term_scrollback_lines(&term));

	TEST_ASSERT_TRUE(grid_init(&view, term.screen->cols, rows,
	    *cell_at(rows - 1, 0)));
	TEST_ASSERT_EQUAL_UINT(4, term_scrollback_view(&term, &view, 4));
	TEST_ASSERT_EQUAL_INT(0, line_number(&view, 0));
	TEST_ASSERT_EQUAL_INT(2, line_number(&view, 2));
	TEST_ASSERT_EQUAL_INT(0, line_number(&view, 3));
	/* Past a 132-column line's end the wider view is blank. */
	TEST_ASSERT_BITS_HIGH(CELL_ERASED,
	    grid_row(&view, 0)[view.cols - 1].attr);
	grid_free(&view);
}

/*
 * Parking (lib/term/park.c): the screens and the tile pool go to a cold
 * store and come back. The store here is the heap with a count on it,
 * and one that can be told to run out.
 */
static unsigned cold_blocks;	/* allocated and not released */
static unsigned cold_refuse_at;	/* refuse the Nth alloc (1-based); 0: never */
static unsigned cold_allocs;

static void *
cold_alloc(size_t bytes)
{
	if (++cold_allocs == cold_refuse_at)
		return nullptr;
	cold_blocks++;
	return malloc(bytes);
}

static void
cold_release(void *block)
{
	cold_blocks--;
	free(block);
}

static const struct term_cold cold_store = {cold_alloc, cold_release};

static void
test_park_round_trip(void)
{
	struct term_park park;
	size_t bytes = (size_t)term.primary.cols * term.primary.rows *
	    sizeof(struct cell);
	struct cell *primary_was = malloc(bytes);
	struct cell *alternate_was = malloc(bytes);
	uint8_t *pool_was;
	size_t pool_bytes;

	cold_blocks = cold_allocs = cold_refuse_at = 0;
	term_set_graphics_budget(&term, 64 * 1024, plenty_of_heap);
	TEST_ASSERT_NOT_NULL(term.graphics.pool);
	pool_bytes = term.graphics.pool_bytes;
	for (size_t index = 0; index < pool_bytes; index++)
		term.graphics.pool[index] = (uint8_t)(index * 7 + 3);
	pool_was = malloc(pool_bytes);
	memcpy(pool_was, term.graphics.pool, pool_bytes);

	/* Something on each screen, and left on the alternate one. */
	feed("primary\r\n\x1b[31mred\x1b[m");
	feed("\x1b[?1049h\x1b[5;9Halternate");
	TEST_ASSERT_EQUAL_PTR(&term.alternate, term.screen);
	memcpy(primary_was, term.primary.cells, bytes);
	memcpy(alternate_was, term.alternate.cells, bytes);

	TEST_ASSERT_TRUE(term_park(&term, &park, &cold_store));
	TEST_ASSERT_TRUE(park.parked);
	TEST_ASSERT_EQUAL_UINT(3, cold_blocks);
	TEST_ASSERT_NULL(term.primary.cells);
	TEST_ASSERT_NULL(term.alternate.cells);
	TEST_ASSERT_NULL(term.graphics.pool);
	TEST_ASSERT_NULL(render.tiles);

	TEST_ASSERT_TRUE(term_unpark(&term, &park, &cold_store));
	TEST_ASSERT_FALSE(park.parked);
	TEST_ASSERT_EQUAL_UINT(0, cold_blocks);
	TEST_ASSERT_EQUAL_MEMORY(primary_was, term.primary.cells, bytes);
	TEST_ASSERT_EQUAL_MEMORY(alternate_was, term.alternate.cells, bytes);
	TEST_ASSERT_EQUAL_UINT(pool_bytes, term.graphics.pool_bytes);
	TEST_ASSERT_EQUAL_MEMORY(pool_was, term.graphics.pool, pool_bytes);
	TEST_ASSERT_EQUAL_PTR(term.graphics.pool, render.tiles);

	/* Still the alternate screen, cursor where it was, and alive. */
	TEST_ASSERT_EQUAL_PTR(&term.alternate, term.screen);
	TEST_ASSERT_EQUAL(4, term.screen->cursor_row);
	TEST_ASSERT_EQUAL(8 + 9, term.screen->cursor_col);
	feed("!");
	TEST_ASSERT_EQUAL(glyph('!'), cell_at(4, 17)->glyph);
	feed("\x1b[?1049l");
	TEST_ASSERT_EQUAL(glyph('p'), cell_at(0, 0)->glyph);
	TEST_ASSERT_EQUAL(glyph('r'), cell_at(1, 0)->glyph);

	/* Unparking twice is a harmless yes. */
	TEST_ASSERT_TRUE(term_unpark(&term, &park, &cold_store));
	free(primary_was);
	free(alternate_was);
	free(pool_was);
}

/* No pool (Sixel off, or the Waveshare's lean heap): two blocks move. */
static void
test_park_without_pool(void)
{
	struct term_park park;

	cold_blocks = cold_allocs = cold_refuse_at = 0;
	feed("text");
	TEST_ASSERT_TRUE(term_park(&term, &park, &cold_store));
	TEST_ASSERT_EQUAL_UINT(2, cold_blocks);
	TEST_ASSERT_TRUE(term_unpark(&term, &park, &cold_store));
	TEST_ASSERT_EQUAL_UINT(0, cold_blocks);
	TEST_ASSERT_EQUAL(glyph('t'), cell_at(0, 0)->glyph);
}

/* A cold store that runs out part way: nothing moved, nothing leaked. */
static void
test_park_refused(void)
{
	struct term_park park;
	struct cell *cells = term.primary.cells;

	for (unsigned refuse = 1; refuse <= 2; refuse++) {
		cold_blocks = cold_allocs = 0;
		cold_refuse_at = refuse;
		feed("x");
		TEST_ASSERT_FALSE(term_park(&term, &park, &cold_store));
		TEST_ASSERT_FALSE(park.parked);
		TEST_ASSERT_EQUAL_UINT(0, cold_blocks);
		TEST_ASSERT_EQUAL_PTR(cells, term.primary.cells);
		TEST_ASSERT_NOT_NULL(term.alternate.cells);
	}
	cold_refuse_at = 0;
	feed("y");
	TEST_ASSERT_EQUAL(glyph('y'), cell_at(0, 2)->glyph);
}

int
main(void)
{
	UNITY_BEGIN();
	RUN_TEST(test_text_and_cursor);
	RUN_TEST(test_cup_and_erase);
	RUN_TEST(test_sgr_colours);
	RUN_TEST(test_attributes);
	RUN_TEST(test_scroll_at_bottom);
	RUN_TEST(test_scroll_region);
	RUN_TEST(test_insert_character_uses_moverect);
	RUN_TEST(test_alternate_screen);
	RUN_TEST(test_dec_special_graphics);
	RUN_TEST(test_modes_reach_grid);
	RUN_TEST(test_device_replies);
	RUN_TEST(test_utf8_split_across_writes);
	RUN_TEST(test_osc50_switches_font_and_resets);
	RUN_TEST(test_osc50_query_cycle_and_unknown);
	RUN_TEST(test_size_queries);
	RUN_TEST(test_inband_resize_reports);
	RUN_TEST(test_colour_module);
	RUN_TEST(test_device_attributes_per_level);
	RUN_TEST(test_colour_depths);
	RUN_TEST(test_utf8_off_and_alt_screen_off);
	RUN_TEST(test_decrqcra_checksums);
	RUN_TEST(test_selective_erase_keeps_protected);
	RUN_TEST(test_double_width_and_height_lines);
	RUN_TEST(test_osc_colours);
	RUN_TEST(test_mode_reports);
	RUN_TEST(test_status_reports);
	RUN_TEST(test_rep);
	RUN_TEST(test_xtgettcap_and_special_colours);
	RUN_TEST(test_rectangle_operations);
	RUN_TEST(test_scosc_and_reverse_wrap);
	RUN_TEST(test_decsc_saves_protection);
	RUN_TEST(test_decrqss);
	RUN_TEST(test_deccolm);
	RUN_TEST(test_sixel_basic);
	RUN_TEST(test_sixel_runs_and_bands);
	RUN_TEST(test_sixel_scrolls);
	RUN_TEST(test_sixel_queries_and_off);
	RUN_TEST(test_sixel_after_font_switch);
	RUN_TEST(test_sixel_depths);
	RUN_TEST(test_decbi_decfi);
	RUN_TEST(test_window_ops);
	RUN_TEST(test_saved_cursor_per_screen);
	RUN_TEST(test_index_outside_lr_margins);
	RUN_TEST(test_text_lr_margins);
	RUN_TEST(test_decscl_levels);
	RUN_TEST(test_rep_margins);
	RUN_TEST(test_xtsave);
	RUN_TEST(test_tab_margins);
	RUN_TEST(test_more_fix);
	RUN_TEST(test_altbuf_47);
	RUN_TEST(test_hpa_origin);
	RUN_TEST(test_osc104_specials);
	RUN_TEST(test_iso_protection);
	RUN_TEST(test_utf8_split_feed);
	RUN_TEST(test_usb_key_bytes);
	RUN_TEST(test_decll);
	RUN_TEST(test_decssdt);
	RUN_TEST(test_status_row_layout);
	RUN_TEST(test_status_indicator);
	RUN_TEST(test_status_lights_corner);
	RUN_TEST(test_status_peek);
	RUN_TEST(test_status_peek_top);
	RUN_TEST(test_print_screen_and_line);
	RUN_TEST(test_auto_print);
	RUN_TEST(test_printer_controller);
	RUN_TEST(test_printer_status);
	RUN_TEST(test_scrollback_ring);
	RUN_TEST(test_scrollback_keeps_lines);
	RUN_TEST(test_scrollback_only_from_the_top);
	RUN_TEST(test_scrollback_cleared);
	RUN_TEST(test_scrollback_across_deccolm);
	RUN_TEST(test_park_round_trip);
	RUN_TEST(test_park_without_pool);
	RUN_TEST(test_park_refused);
	return UNITY_END();
}
