/*
 * The About screen's picture (lib/render/about.c): where the framebuffer
 * lands in each mode, that the scanline copies it out and reports how
 * far it has read, and that the main loop only ever draws behind it.
 */
#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "about.h"
#include "font.h"
#include "grid.h"

#define KEY	0x3186u		/* the logo's see-through colour */
#define LOGO	0xf800u		/* and what the rest of it is here */

static struct about about;
static struct font font;
static uint16_t logo[ABOUT_LOGO_SIZE * ABOUT_LOGO_SIZE];
static uint16_t line[1280] __attribute__((aligned(4)));
static const struct about_text text = {
	.facts = {"VeeTee 2350", "release build 1234abc", "A board",
	    "example.org/source"},
	.credits = "credits go by",
};

void
setUp(void)
{
	const struct font_builtin *builtin = font_builtin_find("fmtowns-8x16");

	TEST_ASSERT_NOT_NULL(builtin);
	TEST_ASSERT_EQUAL(FONT_OK,
	    font_load_psf2(&font, builtin->data, builtin->len));
	/* A solid square in the middle of a see-through card. */
	for (unsigned y = 0; y < ABOUT_LOGO_SIZE; y++)
		for (unsigned x = 0; x < ABOUT_LOGO_SIZE; x++)
			logo[y * ABOUT_LOGO_SIZE + x] =
			    x >= 96 && x < 160 && y >= 96 && y < 160 ?
			    LOGO : KEY;
}

void
tearDown(void)
{
	about_close(&about);
	font_free(&font);
}

static void
open_at(unsigned width, unsigned height)
{
	TEST_ASSERT_TRUE(about_open(&about, width, height, &font, logo, KEY,
	    &text, 1000));
}

static void
test_layout(void)
{
	open_at(640, 480);
	TEST_ASSERT_EQUAL_UINT(2, about.scale);
	TEST_ASSERT_EQUAL_UINT(0, about.left);
	TEST_ASSERT_EQUAL_UINT(0, about.top);
	about_close(&about);

	open_at(800, 600);
	TEST_ASSERT_EQUAL_UINT(2, about.scale);
	TEST_ASSERT_EQUAL_UINT(80, about.left);
	TEST_ASSERT_EQUAL_UINT(60, about.top);
	about_close(&about);

	open_at(1024, 768);
	TEST_ASSERT_EQUAL_UINT(3, about.scale);
	TEST_ASSERT_EQUAL_UINT(32, about.left);
	TEST_ASSERT_EQUAL_UINT(24, about.top);
	about_close(&about);

	/* 960x540: the height is what limits it. */
	open_at(960, 540);
	TEST_ASSERT_EQUAL_UINT(2, about.scale);
	TEST_ASSERT_EQUAL_UINT(160, about.left);
	TEST_ASSERT_EQUAL_UINT(30, about.top);
}

/* Too small a screen, or a font whose four lines want over half of it. */
static void
test_refuses_what_cannot_fit(void)
{
	struct font tall = font;

	TEST_ASSERT_FALSE(about_open(&about, 300, 480, &font, logo, KEY,
	    &text, 0));
	TEST_ASSERT_NULL(about.rows[0]);
	tall.height = 32;
	TEST_ASSERT_FALSE(about_open(&about, 640, 480, &tall, logo, KEY,
	    &text, 0));
	TEST_ASSERT_NULL(about.rows[0]);
}

/* Every line of a mode: borders, each pixel `scale` times, and rows. */
static void
check_scanout(unsigned width, unsigned height)
{
	open_at(width, height);
	unsigned scale = about.scale;

	for (unsigned y = 0; y < height; y++) {
		memset(line, 0xaa, sizeof(line));
		about_scanline(line, y, &about);
		bool inside_rows = y >= about.top &&
		    y < about.top + ABOUT_HEIGHT * scale;
		unsigned row = inside_rows ? (y - about.top) / scale : 0;

		for (unsigned x = 0; x < width; x++) {
			uint16_t want = KEY;

			if (inside_rows && x >= about.left &&
			    x < about.left + ABOUT_WIDTH * scale)
				want = about.rows[row][(x - about.left) / scale];
			TEST_ASSERT_EQUAL_HEX16(want, line[x]);
		}
		TEST_ASSERT_EQUAL_HEX16(0xaaaa, line[width]);
		/* Rows wholly read so far this frame. */
		unsigned read = y < about.top ? 0 :
		    !inside_rows ? ABOUT_HEIGHT :
		    (y - about.top + 1) / scale;
		TEST_ASSERT_EQUAL_UINT(read, about.scan_row);
	}
	TEST_ASSERT_EQUAL_UINT(1, about.scan_frame);
	about_close(&about);
}

static void
test_scanout(void)
{
	check_scanout(640, 480);
	check_scanout(800, 600);
	check_scanout(1024, 768);
}

/* The first picture is whole: plasma, the logo, and text in the band. */
static void
test_first_picture(void)
{
	unsigned logo_pixels = 0, facts = 0, credits = 0;

	open_at(640, 480);
	TEST_ASSERT_EQUAL_UINT(ABOUT_HEIGHT - 5 * 16, about.text_top);
	for (unsigned y = 0; y < ABOUT_HEIGHT; y++) {
		for (unsigned x = 0; x < ABOUT_WIDTH; x++) {
			uint16_t pixel = about.rows[y][x];

			if (y < about.text_top && pixel == LOGO)
				logo_pixels++;
			/* The key colour is never drawn: it is the hole. */
			if (y < about.text_top)
				TEST_ASSERT_NOT_EQUAL(KEY, pixel);
			if (y >= about.text_top && y < ABOUT_HEIGHT - 16 &&
			    pixel == grid_rgb565(235, 235, 225))
				facts++;
			if (y >= ABOUT_HEIGHT - 16 &&
			    pixel == grid_rgb565(150, 215, 40))
				credits++;
		}
	}
	/* A 64-pixel square of the logo, drawn at 1/1.9: about 34 squared. */
	TEST_ASSERT_UINT_WITHIN(300, 1135, logo_pixels);
	/* The middle of the logo is the middle of the upper part. */
	TEST_ASSERT_EQUAL_HEX16(LOGO,
	    about.rows[about.text_top / 2][160]);
	TEST_ASSERT_GREATER_THAN_UINT(100, facts);
	/* At 0 ms the credits are still off the right edge. */
	TEST_ASSERT_EQUAL_UINT(0, credits);
}

/* The credits arrive from the right and are gone again a lap later. */
static void
test_credits_scroll(void)
{
	unsigned lit = 0;

	open_at(640, 480);
	/* 2 s at 48 pixels a second: 96 pixels in, 12 letters showing. */
	about.scan_frame = 1;
	about.scan_row = ABOUT_HEIGHT;
	for (unsigned call = 0; call < ABOUT_HEIGHT; call++)
		about_draw(&about, 3000);
	for (unsigned y = ABOUT_HEIGHT - 16; y < ABOUT_HEIGHT; y++)
		for (unsigned x = 0; x < ABOUT_WIDTH; x++)
			if (about.rows[y][x] ==
			    grid_rgb565(150, 215, 40)) {
				TEST_ASSERT_GREATER_OR_EQUAL_UINT(
				    ABOUT_WIDTH - 96, x);
				lit++;
			}
	TEST_ASSERT_GREATER_THAN_UINT(50, lit);
}

/* Rows changed since `before` was taken, as a [first, end) run. */
static void
rows_changed(const uint16_t *before, unsigned *first, unsigned *end)
{
	*first = *end = 0;
	for (unsigned y = 0; y < ABOUT_HEIGHT; y++) {
		if (memcmp(before + y * ABOUT_WIDTH, about.rows[y],
		    ABOUT_WIDTH * sizeof(uint16_t)) == 0)
			continue;
		if (*end == 0)
			*first = y;
		*end = y + 1;
	}
}

/*
 * The point of the whole arrangement: with the beam at row N of a
 * frame, the main loop touches no row from N down.
 */
static void
test_draws_behind_the_beam(void)
{
	size_t bytes = (size_t)ABOUT_WIDTH * ABOUT_HEIGHT * sizeof(uint16_t);
	uint16_t *before = malloc(bytes);
	unsigned first, end;

	open_at(640, 480);
	for (unsigned y = 0; y < ABOUT_HEIGHT; y++)
		memcpy(before + y * ABOUT_WIDTH, about.rows[y],
		    ABOUT_WIDTH * sizeof(uint16_t));

	/* Same frame as the picture was drawn in: nothing to do. */
	about_draw(&about, 5000);
	rows_changed(before, &first, &end);
	TEST_ASSERT_EQUAL_UINT(0, end);

	/* A new frame begins; the beam has read 10 rows. */
	about.scan_frame = 1;
	about.scan_row = 10;
	about_draw(&about, 5000);
	rows_changed(before, &first, &end);
	TEST_ASSERT_EQUAL_UINT(0, first);
	TEST_ASSERT_LESS_OR_EQUAL_UINT(10, end);
	TEST_ASSERT_EQUAL_UINT(10, about.draw_row);

	/* It gets to 100: no more than a call's worth at once. */
	about.scan_row = 100;
	about_draw(&about, 5000);
	TEST_ASSERT_EQUAL_UINT(10 + ABOUT_ROWS_PER_DRAW, about.draw_row);
	about_draw(&about, 5000);
	about_draw(&about, 5000);
	about_draw(&about, 5000);
	TEST_ASSERT_EQUAL_UINT(100, about.draw_row);
	rows_changed(before, &first, &end);
	TEST_ASSERT_LESS_OR_EQUAL_UINT(100, end);

	/* The frame ends: the rest is drawn, and the picture is done. */
	about.scan_row = ABOUT_HEIGHT;
	for (unsigned call = 0; call < 10; call++)
		about_draw(&about, 5000);
	TEST_ASSERT_EQUAL_UINT(ABOUT_HEIGHT, about.draw_row);
	TEST_ASSERT_EQUAL_UINT(1, about.passes);
	TEST_ASSERT_EQUAL_UINT(0, about.lapped);
	/* And it waits for the next frame before starting another. */
	about_draw(&about, 6000);
	TEST_ASSERT_EQUAL_UINT(1, about.passes);
	free(before);
}

/* A main loop held up for a frame: the picture is finished, and counted. */
static void
test_lapped_is_counted(void)
{
	open_at(640, 480);
	about.scan_frame = 1;
	about.scan_row = 50;
	about_draw(&about, 2000);		/* rows 0..39 */
	TEST_ASSERT_EQUAL_UINT(ABOUT_ROWS_PER_DRAW, about.draw_row);
	/* The next frame, and the beam already past where we are. */
	about.scan_frame = 2;
	about.scan_row = 120;
	for (unsigned call = 0; call < 10; call++)
		about_draw(&about, 2000);
	TEST_ASSERT_EQUAL_UINT(1, about.lapped);
	TEST_ASSERT_EQUAL_UINT(120, about.draw_row);
}

int
main(void)
{
	UNITY_BEGIN();
	RUN_TEST(test_layout);
	RUN_TEST(test_refuses_what_cannot_fit);
	RUN_TEST(test_scanout);
	RUN_TEST(test_first_picture);
	RUN_TEST(test_credits_scroll);
	RUN_TEST(test_draws_behind_the_beam);
	RUN_TEST(test_lapped_is_counted);
	return UNITY_END();
}
