/*
 * about.h -- the About screen: the splash's logo rocking over a quiet
 * plasma, four lines of facts and a line of credits scrolling by.
 *
 * Layering: pure module (hardware-free; host-testable), beside splash.
 * It is given its memory's worth of heap, a font, a picture and some
 * text, and knows nothing of PSRAM or of the terminal it displaces:
 * making the room (term_park) and handing the screen over
 * (video_set_scanline) are the app's (src/app.c, "About").
 *
 * It is the one thing in the firmware that draws a framebuffer. The
 * terminal never could: 640x480 at 16 bits is 600 KB and the chip has
 * 520. But a 320x240 one is 150 KB, every mode shows it doubled or
 * tripled, and with the terminal's screens parked in the cold store
 * there is the room (devlog 053).
 *
 * Two halves, two cores:
 *
 *   about_scanline   the render IRQ. Copies one row of the framebuffer
 *                    out, each pixel `scale` times, between borders.
 *                    RAM-resident, reads only SRAM (the framebuffer and
 *                    this struct), and tells core 0 how far it has got.
 *   about_draw       the main loop. Draws the picture into that same
 *                    framebuffer, a row at a time, BEHIND the scanline:
 *                    only rows it has already read this frame. So one
 *                    buffer is enough and nothing tears: a row redrawn
 *                    behind the beam is first seen a frame later, with
 *                    all the others. Should the main loop fall a whole
 *                    frame behind, the frame is finished anyway and one
 *                    picture shows a seam; nothing worse.
 *
 * The picture, in framebuffer rows (font cell `height` tall):
 *
 *	0 ...			plasma everywhere, the logo over it:
 *				turning a little, zooming a little
 *	240 - 5*height		facts line 0	} plasma at half
 *				...		} brightness behind
 *				facts line 3	} the text
 *	240 - height		the credits, scrolling
 *
 * Text is drawn once into a one-bit mask (the credits' row of it every
 * frame) and laid over the rows as they are drawn.
 */
#ifndef ABOUT_H
#define ABOUT_H

#include <stddef.h>
#include <stdint.h>

#include "font.h"

#define ABOUT_WIDTH	320
#define ABOUT_HEIGHT	240
#define ABOUT_FACTS	4
#define ABOUT_TEXT_LINES (ABOUT_FACTS + 1)	/* and the credits */
#define ABOUT_FACT_MAX	64	/* longer than any font shows */
/* The logo is the splash's: this many pixels square, RGB565. */
#define ABOUT_LOGO_SIZE	256
/*
 * What is kept of it in SRAM: half the size each way, each texel the
 * mean of four of the logo's pixels. A whole copy is 128 KB, and with
 * the framebuffer that was more than the parked heap could give as two
 * blocks (hw2: 318 KB free, in pieces; devlog 053). A quarter of it is
 * also the better picture: the logo is drawn 116 to 160 rows tall, so
 * the full image was being sampled every 1.6 to 2.2 pixels and its thin
 * diagonal lines shimmered as it turned. At this size a texel is about
 * a pixel.
 */
#define ABOUT_TEXTURE_SIZE (ABOUT_LOGO_SIZE / 2)
/*
 * The framebuffer is not one block but this many rows to a strip, each
 * strip its own allocation (10 KB). One block of 150 KB is what the
 * first try asked for, and a heap with 318 KB free refused it: the room
 * the parked screens leave is in pieces. Strips fit in the pieces. The
 * scanline pays nothing for it: it finds a row through `rows[]`, one
 * load, where it had a multiply.
 */
#define ABOUT_STRIP_ROWS 16
#define ABOUT_STRIPS	(ABOUT_HEIGHT / ABOUT_STRIP_ROWS)
static_assert(ABOUT_STRIPS * ABOUT_STRIP_ROWS == ABOUT_HEIGHT);
/* Rows about_draw draws in one call, so the main loop keeps turning. */
#define ABOUT_ROWS_PER_DRAW 40

/* What is fixed for one pass over the framebuffer (one picture). */
struct about_pass {
	int32_t		 u_origin;	/* logo coordinate of pixel (0, 0), */
	int32_t		 v_origin;	/* 16.16 texels */
	int32_t		 u_per_col;	/* step per pixel right ... */
	int32_t		 v_per_col;
	int32_t		 u_per_row;	/* ... and per row down */
	int32_t		 v_per_row;
	uint8_t		 phase_row;	/* the plasma's three waves */
	uint8_t		 phase_diagonal;
	uint8_t		 column[ABOUT_WIDTH];	/* the wave along x */
};

struct about {
	/*
	 * Read by the scanline (the render IRQ; on hw2, core 1). All of
	 * it is set before the callback is installed and none changes
	 * while it is: the pointers, not the pixels, are what must hold
	 * still.
	 */
	uint16_t	*rows[ABOUT_HEIGHT];	/* each ABOUT_WIDTH pixels */
	uint16_t	*strips[ABOUT_STRIPS];	/* what rows[] points into */
	uint16_t	 screen_width;
	uint16_t	 left;		/* first column of the picture, even */
	uint16_t	 top;		/* its first line */
	uint16_t	 lines;		/* ABOUT_HEIGHT * scale */
	uint8_t		 scale;
	uint32_t	 border;	/* the border colour, twice */
	/*
	 * Written by the scanline, read by about_draw: single writer,
	 * word-sized, volatile. `scan_frame` counts frames (bumped on
	 * line 0); `scan_row` is how many framebuffer rows of this frame
	 * have been read (0 on line 0, ABOUT_HEIGHT below the picture).
	 */
	volatile uint32_t scan_frame;
	volatile uint32_t scan_row;

	/* The rest is the main loop's. */
	uint16_t	*logo;		/* ABOUT_TEXTURE_SIZE squared, heap */
	uint16_t	 logo_key;	/* this colour of it is see-through */
	uint8_t		*mask;		/* text: 1 bit a pixel, heap */
	const struct font *font;
	const char	*credits;	/* the caller's; must outlive us */
	size_t		 credits_len;
	uint16_t	 text_top;	/* first row of the text band */
	uint16_t	 mask_row_bytes;
	uint32_t	 opened_ms;
	uint32_t	 pass_frame;	/* scan_frame when this pass began */
	unsigned	 draw_row;	/* next row to draw; HEIGHT: done */
	uint32_t	 passes;	/* pictures drawn (for the devlog) */
	uint32_t	 lapped;	/* of them, ones the beam caught */
	struct about_pass pass;
	uint8_t		 sine[256];	/* 128 + 127 sin(2 pi i / 256) */
	uint16_t	 palette[256];	/* the plasma's colours, cyclic */
};

/* What the screen says. Lines too long for the font are clipped. */
struct about_text {
	const char	*facts[ABOUT_FACTS];
	const char	*credits;	/* kept by pointer: static storage */
};

/* Heap about_open will ask for, for the app to check and to report. */
size_t	about_bytes(const struct font *font);

/*
 * Set up for a width x height screen: allocate the framebuffer, a
 * half-size copy of `logo` (ABOUT_LOGO_SIZE squared; it may be in flash,
 * the copy is what gets read) and the text mask, and draw the first picture whole,
 * so the scanline has something to show the moment it is installed.
 * `key` is the logo colour the plasma shows through, and the border's.
 * False, with nothing allocated, if there isn't the memory or the font
 * is too big for the text to fit. `font` must outlive the screen.
 */
[[nodiscard]] bool about_open(struct about *about, unsigned width,
	    unsigned height, const struct font *font, const uint16_t *logo,
	    uint16_t key, const struct about_text *text, uint32_t now_ms);

/*
 * Free it all. The scanline callback must be gone first, and the line
 * it was on finished (video.h: it changes between lines).
 */
void	about_close(struct about *about);

/* Main loop, as often as it likes: draw what the beam has passed. */
void	about_draw(struct about *about, uint32_t now_ms);

/* video_scanline_fn-compatible: ctx is the struct about. */
void	about_scanline(uint16_t *pixels, unsigned line, void *ctx);

#endif /* ABOUT_H */
