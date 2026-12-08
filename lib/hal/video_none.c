/*
 * video_none.c — video.h for a board with no picture yet.
 *
 * Bring-up scaffolding (docs/plan-board-split.md, phase 2): the RP2350
 * Pi Console's DVI is on HSTX and has no driver, but everything else in
 * the firmware can run and be tested over a line port without one. This
 * keeps video.h's promises as far as they can be kept by something that
 * draws nothing:
 *
 * - The scanline callback is accepted and never called. So render.frame
 *   never advances and whatever the main loop does "once a frame" (the
 *   status line, the frame plan) doesn't happen. A screenshot still
 *   works: it runs the renderer itself.
 * - video_in_gap() comes and goes on a timer, as a 60 Hz picture's
 *   blanking would: the main loop feeds the terminal mostly in the gap
 *   (app.c, feed_line), and "always" or "never" would each be a state
 *   the real drivers never show it.
 * - Clocks, core voltage and core 1 are left exactly as the core booted
 *   them. Flash is always safe to take away: nothing runs on core 1.
 *
 * Layering: hal. Compiled only where machine.h says VEETEE_VIDEO_NONE.
 */
#include "video.h"

#include "machine.h"

#ifdef VEETEE_VIDEO_NONE

#include "hardware/clocks.h"
#include "hardware/timer.h"

#include "videomode.h"

/*
 * A pretend 640x480 @ 60 Hz frame: 16 667 us, of which the 45 blank
 * lines of 525 are 45 / 525 x 16 667 = 1429 us.
 */
#define FRAME_US	16'667u
#define GAP_US		1'429u
#define LINES_PER_FRAME	525u

static unsigned active_width;
static unsigned active_height;
static video_scanline_fn scanline_fn;	/* kept, never called */
static void *scanline_ctx;

void
video_init(unsigned mode, video_scanline_fn scanline, void *ctx)
{
	/* An empty monitor slot (lib/videomode) has no size: the safe mode. */
	if (video_mode(mode)->width == 0)
		mode = VIDEO_MODE_640x480;
	active_width = video_mode(mode)->width;
	active_height = video_mode(mode)->height;
	video_set_scanline(scanline, ctx);
}

void
video_set_scanline(video_scanline_fn scanline, void *ctx)
{
	scanline_fn = scanline;
	scanline_ctx = ctx;
}

bool
video_in_gap(void)
{
	return time_us_32() % FRAME_US < GAP_US;
}

unsigned
video_width(void)
{
	return active_width;
}

unsigned
video_height(void)
{
	return active_height;
}

/* sysclk cycles in one line of the pretend frame: what a renderer on
 * this clock would have, for the numbers that are shown against it. */
unsigned
video_line_budget(void)
{
	return clock_get_hz(clk_sys) / (60u * LINES_PER_FRAME);
}

/* Frames by the clock; nothing is encoded or rendered, so the rest is 0. */
void
video_get_stats(struct video_stats *out)
{
	*out = (struct video_stats){
		.frames = (uint32_t)(time_us_64() / FRAME_US),
	};
}

bool
video_flash_safe(void)
{
	return true;
}

void
video_poll(void)
{
}

void
video_set_priority(uint8_t priority)
{
	(void)priority;
}

bool
video_can_interlace(void)
{
	return false;
}

#endif /* VEETEE_VIDEO_NONE */
