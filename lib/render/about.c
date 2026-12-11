/*
 * about.c -- the About screen's picture (about.h has the design).
 *
 * Two kinds of code in one file, and the difference matters:
 *
 *   about_scanline runs in the render IRQ and obeys its rules
 *   (hal/video.h, STYLE.md section 6): HOT_FUNC so it is in RAM, no
 *   calls out (its helpers are HOT_INLINE, its loops carry an empty asm
 *   so GCC can't make them memset or memcpy, which live in flash), and
 *   every byte it reads is SRAM. Its cost is one load and one store a
 *   framebuffer pixel: less than a line of text costs the renderer.
 *
 *   Everything else is main-loop code, in flash, free to use floats and
 *   libm. It runs a few hundred times a second at most.
 */
#include "about.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "grid.h"
#include "hot.h"

/* Text colours: the facts near white, the credits the logo's green. */
#define FACTS_COLOUR	grid_rgb565(235, 235, 225)
#define CREDITS_COLOUR	grid_rgb565(150, 215, 40)
/*
 * Half brightness in RGB565: shift every field right one and drop the
 * bit each field shifted into its neighbour (0x7BEF = 01111 011111
 * 01111).
 */
#define HALF(pixel)	((uint16_t)(((pixel) >> 1) & 0x7BEFu))

/* How fast the credits go by, in framebuffer pixels a second. */
#define CREDITS_SPEED	48u

/* --- the scanline (render IRQ) ----------------------------------------- */

/* `count` words of `value`; see splash.c's for why it is written so. */
HOT_INLINE void
fill_words(uint32_t *out, unsigned count, uint32_t value)
{
	for (unsigned index = 0; index < count; index++) {
		out[index] = value;
		__asm__ volatile ("" ::: "memory");
	}
}

void
HOT_FUNC(about_scanline)(uint16_t *pixels, unsigned line, void *ctx)
{
	struct about *about = ctx;
	uint32_t *out = (uint32_t *)pixels;	/* 4-byte aligned (video.h) */
	const unsigned scale = about->scale;

	/*
	 * A new frame: no row of it read yet. The row count first, then
	 * the frame: about_draw reads them the other way round, so the
	 * worst it can pair up is the old frame with no rows read, on
	 * which it does nothing. The other order could show it the new
	 * frame with every row "read", and it would draw ahead of us.
	 */
	if (line == 0) {
		about->scan_row = 0;
		about->scan_frame = about->scan_frame + 1;
	}

	if (line < about->top || line >= (unsigned)about->top + about->lines) {
		fill_words(out, about->screen_width / 2, about->border);
		return;
	}

	unsigned left_words = about->left / 2;
	fill_words(out, left_words, about->border);
	out += left_words;

	unsigned inside = line - about->top;
	const uint16_t *source = about->rows[inside / scale];
	if (scale == 2) {
		/* The usual case: a pixel is a word, as the splash at 2x. */
		for (unsigned index = 0; index < ABOUT_WIDTH; index++)
			*out++ = source[index] * 0x10001u;
	} else {
		uint16_t *narrow = (uint16_t *)out;

		for (unsigned index = 0; index < ABOUT_WIDTH; index++) {
			uint16_t pixel = source[index];

			for (unsigned copy = 0; copy < scale; copy++) {
				*narrow++ = pixel;
				__asm__ volatile ("" ::: "memory");
			}
		}
		/* ABOUT_WIDTH is even, so this is a word boundary again. */
		out = (uint32_t *)narrow;
	}

	unsigned used = about->left + ABOUT_WIDTH * scale;
	fill_words(out, (about->screen_width - used) / 2, about->border);

	/*
	 * A framebuffer row is read `scale` times; it is free to be
	 * redrawn only after the last. Hence the + 1 before the divide.
	 */
	about->scan_row = (inside + 1) / scale;
}

/* --- the text mask ----------------------------------------------------- */

/* Rows of mask: the text band, ABOUT_TEXT_LINES cells tall. */
static unsigned
mask_rows(const struct font *font)
{
	return ABOUT_TEXT_LINES * font->height;
}

/*
 * OR one glyph into the mask with its left edge at `left` (which may be
 * off either side: the credits slide in and out) on text line `line`.
 * Glyph rows are PSF2's: MSB first, row_bytes to a row.
 */
static void
mask_glyph(struct about *about, unsigned line, int left, uint16_t glyph)
{
	const struct font *font = about->font;

	for (unsigned row = 0; row < font->height; row++) {
		const uint8_t *bits = font_glyph_row(font, glyph, row);
		uint8_t *mask = about->mask +
		    (line * font->height + row) * about->mask_row_bytes;

		for (unsigned col = 0; col < font->width; col++) {
			int x = left + (int)col;

			if (x < 0 || x >= ABOUT_WIDTH ||
			    !(bits[col / 8] & (0x80u >> (col % 8))))
				continue;
			mask[x / 8] |= (uint8_t)(0x80u >> (x % 8));
		}
	}
}

/* A fact, centred on its line, clipped to what the font can show. */
static void
mask_fact(struct about *about, unsigned line, const char *text)
{
	const struct font *font = about->font;
	size_t length = text != nullptr ? strlen(text) : 0;
	size_t shown = ABOUT_WIDTH / font->width;

	if (length > shown)
		length = shown;
	int left = (int)(ABOUT_WIDTH - length * font->width) / 2;
	for (size_t index = 0; index < length; index++)
		mask_glyph(about, line, left + (int)(index * font->width),
		    font_glyph_for(font, (uint8_t)text[index]));
}

/*
 * The credits' line as it stands `elapsed_ms` in: the text enters at
 * the right edge, leaves at the left, and comes round again after a
 * screen's width of nothing.
 */
static void
mask_credits(struct about *about, uint32_t elapsed_ms)
{
	const struct font *font = about->font;
	unsigned width = font->width;
	uint32_t lap = (uint32_t)about->credits_len * width + ABOUT_WIDTH;
	uint32_t travelled = (uint32_t)((uint64_t)elapsed_ms *
	    CREDITS_SPEED / 1000u) % lap;
	int left = ABOUT_WIDTH - (int)travelled;

	memset(about->mask + (size_t)ABOUT_FACTS * font->height *
	    about->mask_row_bytes, 0,
	    (size_t)font->height * about->mask_row_bytes);
	for (size_t index = 0; index < about->credits_len; index++) {
		int x = left + (int)(index * width);

		if (x <= -(int)width)
			continue;
		if (x >= ABOUT_WIDTH)
			break;
		mask_glyph(about, ABOUT_FACTS, x, font_glyph_for(font,
		    (uint8_t)about->credits[index]));
	}
}

/* --- the picture (main loop) ------------------------------------------- */

/*
 * Where the logo and the plasma are `now_ms` in. The logo turns about
 * its own centre, which sits in the middle of the rows above the text:
 *
 *	u = 128 + (x - cx) c + (y - cy) s
 *	v = 128 - (x - cx) s + (y - cy) c
 *
 * (128 being the logo's middle; here, of the half-size texture, 64)
 * with c and s the cosine and sine of the angle times `texels`, the
 * texels one screen pixel spans. Both swing slowly and at unlike
 * rates, so the motion doesn't visibly repeat: +-17 degrees every 7 s,
 * and 0.8 to 1.1 texels (the logo 116 to 160 rows tall, which is what
 * there is above the text with an 8x16 font) every 10 s.
 * The steps are kept 16.16 so a row is two adds a pixel.
 */
static void
pass_begin(struct about *about, uint32_t now_ms)
{
	struct about_pass *pass = &about->pass;
	uint32_t elapsed_ms = now_ms - about->opened_ms;
	float seconds = (float)elapsed_ms / 1000.0f;
	float angle = 0.30f * sinf(seconds * 0.9f);
	float texels = 0.95f + 0.15f * sinf(seconds * 0.6f);
	float cosine = cosf(angle) * texels * 65536.0f;
	float sine = sinf(angle) * texels * 65536.0f;
	float centre_x = ABOUT_WIDTH / 2.0f;
	float centre_y = about->text_top / 2.0f;
	float logo_centre = ABOUT_TEXTURE_SIZE / 2.0f * 65536.0f;

	pass->u_per_col = (int32_t)cosine;
	pass->v_per_col = (int32_t)-sine;
	pass->u_per_row = (int32_t)sine;
	pass->v_per_row = (int32_t)cosine;
	pass->u_origin = (int32_t)(logo_centre - centre_x * cosine -
	    centre_y * sine);
	pass->v_origin = (int32_t)(logo_centre + centre_x * sine -
	    centre_y * cosine);

	/* Three waves drifting at unlike speeds (units: 1/256 turn). */
	uint8_t phase_column = (uint8_t)(elapsed_ms * 31u / 1000u);
	pass->phase_row = (uint8_t)(elapsed_ms * 23u / 1000u);
	pass->phase_diagonal = (uint8_t)(0u - elapsed_ms * 17u / 1000u);
	for (unsigned x = 0; x < ABOUT_WIDTH; x++)
		pass->column[x] = about->sine[(uint8_t)(x + phase_column)];

	mask_credits(about, elapsed_ms);
}

/*
 * One row of the picture. Per pixel: the plasma's colour (three sines
 * summed, halved, wrapped round a cyclic palette, which is what makes
 * the contour bands), then the logo's pixel if this spot falls on the
 * logo and isn't its background colour.
 *
 * The bounds test is one compare: u and v are 16.16, so both are in
 * [0, 128) exactly when neither has a bit set at or above bit 23, and a
 * negative one has its top bits set.
 */
static void
draw_row(struct about *about, unsigned y)
{
	const struct about_pass *pass = &about->pass;
	uint16_t *out = about->rows[y];
	const uint16_t *logo = about->logo;
	const uint16_t key = about->logo_key;
	int32_t u = pass->u_origin + (int32_t)y * pass->u_per_row;
	int32_t v = pass->v_origin + (int32_t)y * pass->v_per_row;
	unsigned row_wave = about->sine[(uint8_t)(y * 3 / 2 +
	    pass->phase_row)];

	for (unsigned x = 0; x < ABOUT_WIDTH; x++) {
		unsigned wave = pass->column[x] + row_wave +
		    about->sine[(uint8_t)((x + y) / 2 +
		    pass->phase_diagonal)];
		uint16_t pixel = about->palette[(uint8_t)(wave / 2)];

		if ((((uint32_t)u | (uint32_t)v) >> 23) == 0) {
			uint16_t texel = logo[((uint32_t)v >> 16) *
			    ABOUT_TEXTURE_SIZE + ((uint32_t)u >> 16)];

			if (texel != key)
				pixel = texel;
		}
		out[x] = pixel;
		u += pass->u_per_col;
		v += pass->v_per_col;
	}

	if (y < about->text_top)
		return;
	/* The text band: the picture at half brightness, text over it. */
	unsigned band_row = y - about->text_top;
	const uint8_t *mask = about->mask + band_row * about->mask_row_bytes;
	uint16_t colour = band_row / about->font->height >= ABOUT_FACTS ?
	    CREDITS_COLOUR : FACTS_COLOUR;

	for (unsigned x = 0; x < ABOUT_WIDTH; x++)
		out[x] = mask[x / 8] & (0x80u >> (x % 8)) ? colour :
		    HALF(out[x]);
}

void
about_draw(struct about *about, uint32_t now_ms)
{
	/* Frame, then rows: the order about_scanline's comment needs. */
	uint32_t frame = about->scan_frame;
	uint32_t read = about->scan_row;

	if (about->draw_row >= ABOUT_HEIGHT) {
		/* One picture a frame: wait for the next to begin. */
		if (frame == about->pass_frame)
			return;
		about->pass_frame = frame;
		about->draw_row = 0;
		about->passes++;
		pass_begin(about, now_ms);
	}

	/*
	 * Behind the beam: in the frame the pass began, only rows already
	 * read. If that frame has ended with rows still to draw, the beam
	 * is back at the top and they are AHEAD of it now, so draw them
	 * all before it arrives; if it has already arrived (it is past
	 * where we are drawing), this picture has a seam. Counted, for
	 * the devlog's "does it keep up".
	 */
	unsigned limit = read;
	if (frame != about->pass_frame) {
		limit = ABOUT_HEIGHT;
		if (read > about->draw_row && about->draw_row != 0) {
			about->lapped++;
			/* Count a picture once, not each call. */
			about->pass_frame = frame;
		}
	}
	if (limit > about->draw_row + ABOUT_ROWS_PER_DRAW)
		limit = about->draw_row + ABOUT_ROWS_PER_DRAW;
	while (about->draw_row < limit)
		draw_row(about, about->draw_row++);
}

/* --- open and close ---------------------------------------------------- */

size_t
about_bytes(const struct font *font)
{
	return (size_t)ABOUT_WIDTH * ABOUT_HEIGHT * sizeof(uint16_t) +
	    (size_t)ABOUT_TEXTURE_SIZE * ABOUT_TEXTURE_SIZE *
	    sizeof(uint16_t) + (size_t)mask_rows(font) * (ABOUT_WIDTH / 8);
}

/*
 * The plasma's sine table and its palette. The palette goes once round
 * a circle of dark blues, violets and teals and meets itself, so the
 * wrapped sum in draw_row has no edge; nothing in it is brighter than
 * about 40%, so the logo and the text are what the eye finds.
 */
static void
make_tables(struct about *about)
{
	const float turn = 6.2831853f;

	for (unsigned index = 0; index < 256; index++) {
		float angle = turn * (float)index / 256.0f;

		about->sine[index] = (uint8_t)(128.0f + 127.0f * sinf(angle));
		about->palette[index] = grid_rgb565(
		    (uint8_t)(28.0f + 22.0f * sinf(angle)),
		    (uint8_t)(30.0f + 26.0f * sinf(angle + turn / 3.0f)),
		    (uint8_t)(60.0f + 44.0f * sinf(angle + turn * 2.0f /
		    3.0f)));
	}
}

/*
 * The texture: each texel the mean of a 2x2 block of the logo, field by
 * field. A block that is all background stays exactly the key colour
 * (the mean of four equal pixels is that pixel), so the plasma shows
 * through as before; a block on the logo's edge comes out between the
 * two, which is the edge's anti-aliasing and reads as that against a
 * dark plasma.
 */
static void
make_texture(uint16_t *texture, const uint16_t *logo)
{
	for (unsigned y = 0; y < ABOUT_TEXTURE_SIZE; y++) {
		const uint16_t *above = logo + 2 * y * ABOUT_LOGO_SIZE;
		const uint16_t *below = above + ABOUT_LOGO_SIZE;

		for (unsigned x = 0; x < ABOUT_TEXTURE_SIZE; x++) {
			uint16_t block[4] = {above[2 * x], above[2 * x + 1],
			    below[2 * x], below[2 * x + 1]};
			unsigned red = 0, green = 0, blue = 0;

			for (unsigned index = 0; index < 4; index++) {
				red += block[index] >> 11;
				green += block[index] >> 5 & 0x3f;
				blue += block[index] & 0x1f;
			}
			*texture++ = (uint16_t)((red / 4) << 11 |
			    (green / 4) << 5 | blue / 4);
		}
	}
}

bool
about_open(struct about *about, unsigned width, unsigned height,
    const struct font *font, const uint16_t *logo, uint16_t key,
    const struct about_text *text, uint32_t now_ms)
{
	unsigned scale = width / ABOUT_WIDTH;

	memset(about, 0, sizeof(*about));
	if (height / ABOUT_HEIGHT < scale)
		scale = height / ABOUT_HEIGHT;
	/* The text may have the bottom half at most, and scale is a byte. */
	if (scale == 0 || scale > 255 || font->width == 0 ||
	    mask_rows(font) > ABOUT_HEIGHT / 2)
		return false;

	size_t logo_bytes = (size_t)ABOUT_TEXTURE_SIZE * ABOUT_TEXTURE_SIZE *
	    sizeof(uint16_t);
	about->mask_row_bytes = ABOUT_WIDTH / 8;
	/* The one big block first, while the biggest hole is whole. */
	about->logo = malloc(logo_bytes);
	about->mask = calloc(mask_rows(font), about->mask_row_bytes);
	bool have = about->logo != nullptr && about->mask != nullptr;
	for (unsigned strip = 0; have && strip < ABOUT_STRIPS; strip++) {
		about->strips[strip] = malloc((size_t)ABOUT_STRIP_ROWS *
		    ABOUT_WIDTH * sizeof(uint16_t));
		have = about->strips[strip] != nullptr;
	}
	if (!have) {
		about_close(about);
		return false;
	}
	for (unsigned y = 0; y < ABOUT_HEIGHT; y++)
		about->rows[y] = about->strips[y / ABOUT_STRIP_ROWS] +
		    (y % ABOUT_STRIP_ROWS) * ABOUT_WIDTH;
	make_texture(about->logo, logo);
	about->logo_key = key;

	about->screen_width = (uint16_t)width;
	about->scale = (uint8_t)scale;
	about->lines = (uint16_t)(ABOUT_HEIGHT * scale);
	/* Even, so the picture starts on a word (two pixels a store). */
	about->left = (uint16_t)(((width - ABOUT_WIDTH * scale) / 2) & ~1u);
	about->top = (uint16_t)((height - ABOUT_HEIGHT * scale) / 2);
	about->border = (uint32_t)key * 0x10001u;

	about->font = font;
	about->text_top = (uint16_t)(ABOUT_HEIGHT - mask_rows(font));
	about->credits = text->credits != nullptr ? text->credits : "";
	about->credits_len = strlen(about->credits);
	about->opened_ms = now_ms;
	make_tables(about);
	for (unsigned line = 0; line < ABOUT_FACTS; line++)
		mask_fact(about, line, text->facts[line]);

	/* The first picture, whole: nobody is reading it yet. */
	pass_begin(about, now_ms);
	for (unsigned y = 0; y < ABOUT_HEIGHT; y++)
		draw_row(about, y);
	about->draw_row = ABOUT_HEIGHT;
	about->pass_frame = about->scan_frame;
	return true;
}

void
about_close(struct about *about)
{
	for (unsigned strip = 0; strip < ABOUT_STRIPS; strip++) {
		free(about->strips[strip]);
		about->strips[strip] = nullptr;
	}
	free(about->logo);
	free(about->mask);
	memset(about->rows, 0, sizeof(about->rows));
	about->logo = nullptr;
	about->mask = nullptr;
}
