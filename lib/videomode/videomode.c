/*
 * videomode.c -- see videomode.h.
 */
#include "videomode.h"

#include <stdio.h>
#include <string.h>

struct slot {
	struct video_mode   mode;	/* width 0: empty */
	struct video_timing timing;
	char		    name[40];
};

static struct slot slots[VIDEO_MONITOR_SLOTS];

/*
 * The fixed modes' timings: front porch, sync, back porch, active, for
 * lines and for the frame; sync polarities (true: the pulse is high);
 * the TMDS bit clock. One table for both video drivers and for SET-UP,
 * which shows them. Where each comes from:
 *
 *   640x480, 720x480, 800x480, 960x540, 1280x720 @ 30: PicoDVI's
 *     dvi_timing.c, number for number (960x540 is its 372 MHz version
 *     with short blanking, not CVT's 40.75 MHz one; 1280x720 @ 30 is
 *     CEA 720p's frame at half the clock).
 *   1280x720 @ 24: the same frame at 29.7 MHz.
 *   640x480 @ 72: VESA DMT, 31.5 MHz, 832 x 520 total.
 *   800x600 and the two 1024x768: CVT reduced blanking, as
 *     videomode_fit makes it (a test holds 800x600 to that); the back
 *     porch padded so the frame rate comes out round (devlog 042).
 *   854x480 (FWVGA), 1024x576 (WSVGA), 1280x800 (WXGA): likewise
 *     (devlog 044). None of the three has been seen on a monitor.
 */
static const struct video_timing fixed_timing[VIDEO_MODE_FIXED_COUNT] = {
	[VIDEO_MODE_640x480] = {16, 96, 48, 640, 10, 2, 33, 480,
	    false, false, 252'000},
	[VIDEO_MODE_720x480] = {16, 62, 60, 720, 9, 6, 30, 480,
	    false, false, 270'000},
	[VIDEO_MODE_800x480] = {24, 72, 96, 800, 3, 10, 7, 480,
	    false, true, 295'200},
	[VIDEO_MODE_960x540] = {16, 32, 96, 960, 2, 6, 15, 540,
	    true, true, 372'000},
	[VIDEO_MODE_1280x720] = {110, 40, 220, 1280, 5, 5, 20, 720,
	    true, true, 372'000},
	[VIDEO_MODE_1280x720_24] = {110, 40, 220, 1280, 5, 5, 20, 720,
	    true, true, 297'000},
	[VIDEO_MODE_640x480_72] = {24, 40, 128, 640, 9, 3, 28, 480,
	    false, false, 315'000},
	[VIDEO_MODE_800x600] = {48, 32, 80, 800, 3, 4, 18, 600,
	    true, false, 360'000},
	[VIDEO_MODE_1024x768_40] = {48, 32, 80, 1024, 3, 4, 10, 768,
	    true, false, 372'000},
	/*
	 * 1024x768 interlaced (devlog 047). The line of 1024x768 @ 40:
	 * 1184 pixels at 37.2 MHz, 31.4 kHz. A field is 139 lines of
	 * blanking and 384 of picture, a frame 2 x 139 + 1 + 768 = 1047
	 * lines, so 60.02 fields a second where the whole frame at once
	 * gets 40. The blanking is long because the field rate is set by
	 * padding it: the clock is already as fast as it goes.
	 */
	[VIDEO_MODE_1024x768I_60] = {48, 32, 80, 1024, 3, 5, 131, 768,
	    true, true, 372'000, true},
	/*
	 * 1080i, for grins (devlog 048). The real thing is 2200 x 1125 at
	 * 74.25 MHz, twice the clock we have. This is CEA-861's 1080i60
	 * with every horizontal number halved: 960 pixels of 1100 at 37.2
	 * MHz (37.125 would be exact; ours come in 1.2 MHz steps), and the
	 * vertical numbers untouched, 1125 lines, 2 + 5 + 15 of blanking
	 * a field. So the syncs arrive when a 1080i sink expects them,
	 * 33.8 kHz and 60.1 fields, and only the pixels are twice as wide.
	 */
	[VIDEO_MODE_960x1080I_60] = {44, 22, 74, 960, 2, 5, 15, 1080,
	    true, true, 372'000, true},
	[VIDEO_MODE_1024x768_30] = {48, 32, 80, 1024, 3, 4, 36, 768,
	    true, false, 288'000},
	/* These three are videomode_fit's, untouched (a test says so):
	 * 60 Hz at 31.2 MHz; then the most 37.2 MHz gives, 53 and 32. */
	[VIDEO_MODE_854x480] = {48, 32, 80, 854, 3, 10, 20, 480,
	    true, false, 312'000},
	[VIDEO_MODE_1024x576] = {48, 32, 80, 1024, 3, 5, 7, 576,
	    true, false, 372'000},
	[VIDEO_MODE_1280x800] = {48, 32, 80, 1280, 3, 6, 6, 800,
	    true, false, 372'000},
	/*
	 * Overclocked. 1024x576's is the generator's: what the size needs
	 * for a true 60 Hz. 1024x768's is not: the generator would take
	 * all 480 MHz for 52 Hz, and this is a round 50 (49.97) at 468,
	 * a rate monitors know, with the back porch padded to get it.
	 */
	[VIDEO_MODE_1024x576_60] = {48, 32, 80, 1024, 3, 5, 24, 576,
	    true, false, 432'000},
	[VIDEO_MODE_1024x768_50] = {48, 32, 80, 1024, 3, 4, 16, 768,
	    true, false, 468'000},
};

/*
 * CVT 1.1, reduced blanking (version 1). Horizontal blanking is 160
 * pixels whatever the width; vertical is 3 lines of front porch, a
 * sync whose length tells the monitor the aspect ratio, and a back
 * porch of at least 6 lines, the whole of it lasting at least 460 us
 * (time a panel's electronics get between frames). Hsync positive,
 * vsync negative: that pair is how a monitor knows it is reduced
 * blanking at all.
 */
#define RB_H_FRONT	48u
#define RB_H_SYNC	32u
#define RB_H_BACK	80u
#define RB_H_BLANK	(RB_H_FRONT + RB_H_SYNC + RB_H_BACK)
#define RB_V_FRONT	3u
#define RB_V_BACK_MIN	6u
#define RB_V_BLANK_US	460u

/* CVT's vsync length for an aspect ratio; 10 for one it has no code for. */
static unsigned
sync_lines(unsigned width, unsigned height)
{
	if (width * 3 == height * 4)
		return 4;		/* 4:3 */
	if (width * 9 == height * 16)
		return 5;		/* 16:9 */
	if (width * 10 == height * 16)
		return 6;		/* 16:10 */
	if (width * 4 == height * 5 || width * 9 == height * 15)
		return 7;		/* 5:4, 15:9 */
	return 10;
}

bool
videomode_fit(unsigned width, unsigned height, unsigned max_refresh,
    struct video_timing *timing, unsigned *refresh_hz)
{
	return videomode_fit_clock(width, height, max_refresh,
	    VIDEOMODE_MAX_BIT_KHZ, timing, refresh_hz);
}

bool
videomode_fit_clock(unsigned width, unsigned height, unsigned max_refresh,
    uint32_t max_bit_khz, struct video_timing *timing, unsigned *refresh_hz)
{
	/* Even widths only: the renderer draws two pixels at a time. */
	if (width < 320 || width > VIDEO_MAX_WIDTH || (width & 1u) != 0 ||
	    height < 200 || height > VIDEO_MAX_HEIGHT || max_refresh == 0)
		return false;
	if (max_refresh > VIDEOMODE_MAX_REFRESH)
		max_refresh = VIDEOMODE_MAX_REFRESH;

	const unsigned h_total = width + RB_H_BLANK;
	const unsigned sync = sync_lines(width, height);
	unsigned v_total = 0;
	uint32_t bit_khz = 0;
	uint32_t millihertz = 0;

	/*
	 * The slowest clock that reaches max_refresh; or, none doing so,
	 * the fastest clock with the least blanking, which is the most
	 * frames a second there are to be had (the rate only rises with
	 * the clock: blanking grows by a line every few MHz, the lines a
	 * second by far more).
	 */
	for (uint32_t khz = VIDEOMODE_MIN_BIT_KHZ;
	    khz <= max_bit_khz; khz += VIDEOMODE_STEP_BIT_KHZ) {
		const uint64_t pixel_hz = (uint64_t)khz * 100u;
		/* Lines in 460 us, rounded up as CVT does (floor + 1). */
		unsigned blank = (unsigned)(pixel_hz * RB_V_BLANK_US /
		    ((uint64_t)h_total * 1'000'000u)) + 1;
		if (blank < RB_V_FRONT + sync + RB_V_BACK_MIN)
			blank = RB_V_FRONT + sync + RB_V_BACK_MIN;
		const unsigned least = height + blank;

		bit_khz = khz;
		v_total = least;
		millihertz = (uint32_t)(pixel_hz * 1000u /
		    ((uint64_t)h_total * least));
		if (millihertz >= max_refresh * 1000u) {
			/* More lines than the least: pad the back porch
			 * until the rate is the one asked for. */
			v_total = (unsigned)((pixel_hz + (uint64_t)h_total *
			    max_refresh / 2) / ((uint64_t)h_total *
			    max_refresh));
			if (v_total < least)
				v_total = least;
			millihertz = (uint32_t)(pixel_hz * 1000u /
			    ((uint64_t)h_total * v_total));
			break;
		}
	}
	const unsigned rounded = (millihertz + 500u) / 1000u;
	if (rounded < VIDEOMODE_MIN_REFRESH)
		return false;

	*timing = (struct video_timing){
		.h_front = RB_H_FRONT, .h_sync = RB_H_SYNC,
		.h_back = RB_H_BACK, .h_active = (uint16_t)width,
		.v_front = RB_V_FRONT, .v_sync = (uint16_t)sync,
		.v_back = (uint16_t)(v_total - height - RB_V_FRONT - sync),
		.v_active = (uint16_t)height,
		.h_positive = true, .v_positive = false,
		.bit_clk_khz = bit_khz,
	};
	*refresh_hz = rounded;
	return true;
}

const struct video_mode *
video_mode(unsigned id)
{
	if (video_mode_is_monitor(id))
		return &slots[id - VIDEO_MODE_MONITOR_0].mode;
	if (id >= VIDEO_MODE_FIXED_COUNT)
		id = VIDEO_MODE_640x480;
	return &video_modes_fixed[id];
}

const struct video_timing *
video_mode_timing(unsigned id)
{
	if (id < VIDEO_MODE_FIXED_COUNT)
		return &fixed_timing[id];
	if (!video_mode_is_monitor(id) ||
	    slots[id - VIDEO_MODE_MONITOR_0].mode.width == 0)
		return nullptr;
	return &slots[id - VIDEO_MODE_MONITOR_0].timing;
}

bool
video_mode_overclocked(unsigned id)
{
	const struct video_timing *timing = video_mode_timing(id);

	return timing != nullptr && video_timing_overclocked(timing);
}

static bool overclock_offered;	/* videomode_offer_overclock() */
static bool interlace_offered;	/* videomode_offer_interlace() */

void
videomode_offer_interlace(bool offer)
{
	interlace_offered = offer;
}

void
videomode_offer_overclock(bool offer)
{
	overclock_offered = offer;
}

bool
videomode_overclock_offered(void)
{
	return overclock_offered;
}

bool
video_mode_offered(unsigned id)
{
	const struct video_timing *timing = video_mode_timing(id);

	return timing != nullptr &&
	    (overclock_offered || !video_timing_overclocked(timing)) &&
	    (interlace_offered || !timing->interlaced);
}

bool
video_mode_define(unsigned id, unsigned width, unsigned height,
    bool overclock)
{
	if (!video_mode_is_monitor(id))
		return false;
	struct slot *slot = &slots[id - VIDEO_MODE_MONITOR_0];
	unsigned refresh;

	memset(slot, 0, sizeof(*slot));
	if (overclock && !overclock_offered)
		return false;
	if (!videomode_fit_clock(width, height, VIDEOMODE_MAX_REFRESH,
	    overclock ? VIDEOMODE_OVERCLOCK_BIT_KHZ : VIDEOMODE_MAX_BIT_KHZ,
	    &slot->timing, &refresh))
		return false;
	snprintf(slot->name, sizeof(slot->name), "%ux%u @ %u Hz (%s)",
	    width, height, refresh,
	    video_timing_overclocked(&slot->timing) ? "overclock" :
	    "monitor");
	slot->mode = (struct video_mode){slot->name, (uint16_t)width,
	    (uint16_t)height, (uint8_t)refresh};
	return true;
}

/* Is there a mode of this size among the fixed ones, or in a slot? */
static bool
have_size(unsigned width, unsigned height)
{
	for (unsigned id = 0; id < VIDEO_MODE_COUNT; id++) {
		const struct video_mode *mode = video_mode(id);
		if (mode->width == width && mode->height == height)
			return true;
	}
	return false;
}

/*
 * Is slot `id`'s timing one the monitor says it can show? Its range
 * limits are whole Hz and kHz, so compare rounded the kind way: a line
 * rate of 31.4 kHz passes a 31 kHz floor.
 */
static bool
in_range(const struct edid_info *info, unsigned id)
{
	const struct slot *slot = &slots[id - VIDEO_MODE_MONITOR_0];
	const struct video_timing *timing = &slot->timing;
	unsigned refresh = slot->mode.refresh_hz;

	if (!info->has_range)
		return refresh >= VIDEOMODE_ASSUMED_MIN_REFRESH;
	unsigned h_total = timing->h_front + timing->h_sync +
	    timing->h_back + timing->h_active;
	unsigned line_hz = timing->bit_clk_khz * 100u / h_total;

	return refresh >= info->min_v_hz && refresh <= info->max_v_hz &&
	    line_hz >= info->min_h_khz * 1000u &&
	    line_hz <= info->max_h_khz * 1000u + 999u;
}

void
video_modes_from_edid(const struct edid_info *info, int pinned)
{
	unsigned next = VIDEO_MODE_MONITOR_0;

	for (unsigned id = VIDEO_MODE_MONITOR_0; id < VIDEO_MODE_COUNT; id++)
		if ((int)id != pinned)
			memset(&slots[id - VIDEO_MODE_MONITOR_0], 0,
			    sizeof(slots[0]));
	for (unsigned i = 0; i < info->mode_count; i++) {
		const struct edid_mode *listed = &info->modes[i];

		if (listed->interlaced ||
		    have_size(listed->width, listed->height))
			continue;
		if ((int)next == pinned)
			next++;
		if (next >= VIDEO_MODE_COUNT)
			break;
		/* A size we can't do, or can only do out of the monitor's
		 * range, leaves the slot for the next one. */
		if ((video_mode_define(next, listed->width, listed->height,
		    false) && in_range(info, next)) ||
		    (overclock_offered && video_mode_define(next,
		    listed->width, listed->height, true) &&
		    in_range(info, next)))
			next++;
		else
			memset(&slots[next - VIDEO_MODE_MONITOR_0], 0,
			    sizeof(slots[0]));
	}
}

enum videomode_reach
videomode_reach(const struct edid_info *info, const struct edid_mode *listed,
    unsigned *best_hz)
{
	struct video_timing timing;
	unsigned wanted = info->has_range ? info->min_v_hz :
	    VIDEOMODE_ASSUMED_MIN_REFRESH;

	*best_hz = 0;
	if (listed->interlaced)
		return VIDEOMODE_REACH_INTERLACED;
	if (listed->width > VIDEO_MAX_WIDTH || (listed->width & 1u) != 0 ||
	    listed->height > VIDEO_MAX_HEIGHT)
		return VIDEOMODE_REACH_TOO_BIG;
	/* A monitor listing 1080p at 30 Hz takes 30, whatever its range. */
	if (listed->refresh_hz != 0 && listed->refresh_hz < wanted)
		wanted = listed->refresh_hz;
	if (!videomode_fit_clock(listed->width, listed->height,
	    VIDEOMODE_MAX_REFRESH, overclock_offered ?
	    VIDEOMODE_OVERCLOCK_BIT_KHZ : VIDEOMODE_MAX_BIT_KHZ, &timing,
	    best_hz)) {
		*best_hz = 0;
		return VIDEOMODE_REACH_TOO_SLOW;
	}
	return *best_hz >= wanted ? VIDEOMODE_REACH_YES :
	    VIDEOMODE_REACH_TOO_SLOW;
}

unsigned
video_mode_list(uint8_t ids[VIDEO_MODE_COUNT])
{
	unsigned count = 0;

	for (unsigned i = 0; i < VIDEO_MODE_FIXED_COUNT; i++)
		if (video_mode_offered(video_mode_order[i]))
			ids[count++] = video_mode_order[i];
	for (unsigned id = VIDEO_MODE_MONITOR_0; id < VIDEO_MODE_COUNT; id++)
		if (video_mode(id)->width != 0)
			ids[count++] = (uint8_t)id;
	return count;
}
