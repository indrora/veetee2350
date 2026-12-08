/*
 * Host tests for lib/videomode: the timing generator and the monitor
 * slots.
 */
#include <string.h>

#include <unity.h>

#include "videomode.h"

void setUp(void) {}
void tearDown(void) {}

/* Frames a second of a timing, in millihertz. */
static unsigned
millihertz(const struct video_timing *timing)
{
	unsigned h_total = timing->h_front + timing->h_sync +
	    timing->h_back + timing->h_active;
	unsigned v_total = timing->v_front + timing->v_sync +
	    timing->v_back + timing->v_active;

	return (unsigned)((uint64_t)timing->bit_clk_khz * 100'000u /
	    ((uint64_t)h_total * v_total));
}

/* Microseconds of vertical blanking. */
static unsigned
blank_us(const struct video_timing *timing)
{
	unsigned h_total = timing->h_front + timing->h_sync +
	    timing->h_back + timing->h_active;
	unsigned lines = timing->v_front + timing->v_sync + timing->v_back;

	return (unsigned)((uint64_t)lines * h_total * 10'000u /
	    timing->bit_clk_khz);
}

/*
 * 800x600 at 60 Hz must come out as the fixed mode that was run on
 * hardware (devlog 042): 960 x 625 total at 36 MHz.
 */
static void
test_fit_800x600(void)
{
	struct video_timing timing;
	unsigned refresh;

	TEST_ASSERT_TRUE(videomode_fit(800, 600, 60, &timing, &refresh));
	TEST_ASSERT_EQUAL(60, refresh);
	TEST_ASSERT_EQUAL(360'000, timing.bit_clk_khz);
	TEST_ASSERT_EQUAL(48, timing.h_front);
	TEST_ASSERT_EQUAL(32, timing.h_sync);
	TEST_ASSERT_EQUAL(80, timing.h_back);
	TEST_ASSERT_EQUAL(3, timing.v_front);
	TEST_ASSERT_EQUAL(4, timing.v_sync);	/* 4:3 */
	TEST_ASSERT_EQUAL(18, timing.v_back);
	TEST_ASSERT_TRUE(timing.h_positive);
	TEST_ASSERT_FALSE(timing.v_positive);
	TEST_ASSERT_UINT_WITHIN(10, 60'000, millihertz(&timing));
}

/* Too many pixels for 60 Hz: the fastest clock, the least blanking. */
static void
test_fit_slower_than_asked(void)
{
	struct video_timing timing;
	unsigned refresh;

	TEST_ASSERT_TRUE(videomode_fit(1024, 768, 60, &timing, &refresh));
	TEST_ASSERT_EQUAL(VIDEOMODE_MAX_BIT_KHZ, timing.bit_clk_khz);
	TEST_ASSERT_EQUAL(40, refresh);
	TEST_ASSERT_TRUE(blank_us(&timing) >= 460);
	TEST_ASSERT_TRUE(timing.v_back >= 6);

	TEST_ASSERT_TRUE(videomode_fit(1280, 1024, 60, &timing, &refresh));
	TEST_ASSERT_EQUAL(7, timing.v_sync);	/* 5:4 */
	TEST_ASSERT_TRUE(refresh >= VIDEOMODE_MIN_REFRESH && refresh < 30);

	/* Asked for less than the clock could give: exactly that. */
	TEST_ASSERT_TRUE(videomode_fit(1024, 768, 30, &timing, &refresh));
	TEST_ASSERT_EQUAL(30, refresh);
	TEST_ASSERT_TRUE(timing.bit_clk_khz < VIDEOMODE_MAX_BIT_KHZ);
}

/* Every size it accepts keeps the rules, whatever the size. */
static void
test_fit_rules_hold(void)
{
	for (unsigned width = 320; width <= VIDEO_MAX_WIDTH; width += 32)
		for (unsigned height = 200; height <= VIDEO_MAX_HEIGHT;
		    height += 24) {
			struct video_timing timing;
			unsigned refresh;

			if (!videomode_fit(width, height, 60, &timing,
			    &refresh))
				continue;
			TEST_ASSERT_TRUE(timing.bit_clk_khz >=
			    VIDEOMODE_MIN_BIT_KHZ);
			TEST_ASSERT_TRUE(timing.bit_clk_khz <=
			    VIDEOMODE_MAX_BIT_KHZ);
			TEST_ASSERT_EQUAL(0, timing.bit_clk_khz %
			    VIDEOMODE_STEP_BIT_KHZ);
			TEST_ASSERT_TRUE(blank_us(&timing) >= 460);
			TEST_ASSERT_TRUE(timing.v_back >= 6);
			TEST_ASSERT_TRUE(refresh >= VIDEOMODE_MIN_REFRESH);
			TEST_ASSERT_TRUE(refresh <= 60);
			TEST_ASSERT_UINT_WITHIN(500, refresh * 1000u,
			    millihertz(&timing));
		}
}

static void
test_fit_refuses(void)
{
	struct video_timing timing;
	unsigned refresh;

	/* Too wide, too tall, odd, tiny, and too slow to be worth it. */
	TEST_ASSERT_FALSE(videomode_fit(1920, 1080, 60, &timing, &refresh));
	TEST_ASSERT_FALSE(videomode_fit(1280, 1200, 60, &timing, &refresh));
	TEST_ASSERT_FALSE(videomode_fit(801, 600, 60, &timing, &refresh));
	TEST_ASSERT_FALSE(videomode_fit(100, 100, 60, &timing, &refresh));
	TEST_ASSERT_FALSE(videomode_fit(800, 600, 0, &timing, &refresh));
}

static void
add_mode(struct edid_info *info, unsigned width, unsigned height,
    unsigned refresh, bool interlaced)
{
	info->modes[info->mode_count++] = (struct edid_mode){
		.width = (uint16_t)width, .height = (uint16_t)height,
		.refresh_hz = (uint8_t)refresh, .interlaced = interlaced,
	};
}

/*
 * The bench monitor's list (devlog 039), with range limits wide enough
 * for everything we can generate: 24-75 Hz, 15-80 kHz.
 */
static void
bench_monitor(struct edid_info *info)
{
	memset(info, 0, sizeof(*info));
	info->has_range = true;
	info->min_v_hz = 24;
	info->max_v_hz = 75;
	info->min_h_khz = 15;
	info->max_h_khz = 80;
	add_mode(info, 1920, 1080, 60, false);
	add_mode(info, 640, 480, 60, false);
	add_mode(info, 800, 600, 60, false);
	add_mode(info, 1024, 768, 60, false);
	add_mode(info, 1024, 640, 60, false);
	add_mode(info, 1152, 864, 60, false);
	add_mode(info, 1280, 1024, 60, false);
	add_mode(info, 1280, 960, 60, false);
	add_mode(info, 1280, 720, 60, false);
	add_mode(info, 1920, 1080, 60, true);
}

static void
test_fixed_modes(void)
{
	TEST_ASSERT_EQUAL(640, video_mode(VIDEO_MODE_640x480)->width);
	TEST_ASSERT_EQUAL(1024, video_mode(VIDEO_MODE_1024x768_30)->width);
	/* Out of range: the mode everything takes. */
	TEST_ASSERT_EQUAL(640, video_mode(200)->width);
	TEST_ASSERT_FALSE(video_mode_is_monitor(VIDEO_MODE_1024x768_30));
	TEST_ASSERT_TRUE(video_mode_is_monitor(VIDEO_MODE_MONITOR_0));
	TEST_ASSERT_FALSE(video_mode_is_monitor(VIDEO_MODE_COUNT));
}

/*
 * From the bench monitor: the sizes no fixed mode has and the clock
 * reaches, in its order; 1920x1080 is too wide, 640x480, 800x600,
 * 1024x768 and 1280x720 are fixed modes already.
 */
static void
test_from_edid(void)
{
	struct edid_info info;
	uint8_t ids[VIDEO_MODE_COUNT];

	bench_monitor(&info);
	video_modes_from_edid(&info, -1);
	TEST_ASSERT_EQUAL_STRING("1024x640 @ 48 Hz (monitor)",
	    video_mode(VIDEO_MODE_MONITOR_0)->name);
	TEST_ASSERT_EQUAL(1152, video_mode(VIDEO_MODE_MONITOR_0 + 1)->width);
	TEST_ASSERT_EQUAL(864, video_mode(VIDEO_MODE_MONITOR_0 + 1)->height);
	TEST_ASSERT_EQUAL(1024, video_mode(VIDEO_MODE_MONITOR_0 + 2)->height);
	TEST_ASSERT_EQUAL(960, video_mode(VIDEO_MODE_MONITOR_0 + 3)->height);
	TEST_ASSERT_EQUAL(0, video_mode(VIDEO_MODE_MONITOR_0 + 4)->width);
	TEST_ASSERT_NULL(video_mode_timing(VIDEO_MODE_MONITOR_0 + 4));
	TEST_ASSERT_EQUAL(1152,
	    video_mode_timing(VIDEO_MODE_MONITOR_0 + 1)->h_active);

	/* SET-UP's list: the fixed ones in their order, then these four. */
	TEST_ASSERT_EQUAL(VIDEO_MODE_FIXED_COUNT + 4, video_mode_list(ids));
	TEST_ASSERT_EQUAL(video_mode_order[0], ids[0]);
	TEST_ASSERT_EQUAL(VIDEO_MODE_MONITOR_0 + 3,
	    ids[VIDEO_MODE_FIXED_COUNT + 3]);

	/* No monitor: no slots. */
	memset(&info, 0, sizeof(info));
	video_modes_from_edid(&info, -1);
	TEST_ASSERT_EQUAL(VIDEO_MODE_FIXED_COUNT, video_mode_list(ids));
}

/*
 * A size we can only show slower than the monitor takes is not offered.
 */
static void
test_range_limits(void)
{
	struct edid_info info;

	/* 30 Hz and up: 1280x1024 @ 25 and 1280x960 @ 27 go. */
	bench_monitor(&info);
	info.min_v_hz = 30;
	video_modes_from_edid(&info, -1);
	TEST_ASSERT_EQUAL(640, video_mode(VIDEO_MODE_MONITOR_0)->height);
	TEST_ASSERT_EQUAL(864, video_mode(VIDEO_MODE_MONITOR_0 + 1)->height);
	TEST_ASSERT_EQUAL(0, video_mode(VIDEO_MODE_MONITOR_0 + 2)->width);

	/* Lines a second too: 1152x864 runs at 28.4 kHz, 1024x640 at
	 * 31.4, which a floor of 31 kHz lets through and 32 does not. */
	info.min_h_khz = 31;
	video_modes_from_edid(&info, -1);
	TEST_ASSERT_EQUAL(640, video_mode(VIDEO_MODE_MONITOR_0)->height);
	TEST_ASSERT_EQUAL(0, video_mode(VIDEO_MODE_MONITOR_0 + 1)->width);
	info.min_h_khz = 32;
	video_modes_from_edid(&info, -1);
	TEST_ASSERT_EQUAL(0, video_mode(VIDEO_MODE_MONITOR_0)->width);

	/* No limits given: 50 Hz or more, which none of these reach... */
	bench_monitor(&info);
	info.has_range = false;
	video_modes_from_edid(&info, -1);
	TEST_ASSERT_EQUAL(0, video_mode(VIDEO_MODE_MONITOR_0)->width);
	/* ...but a size that makes 60 Hz does. */
	add_mode(&info, 848, 480, 60, false);
	video_modes_from_edid(&info, -1);
	TEST_ASSERT_EQUAL_STRING("848x480 @ 60 Hz (monitor)",
	    video_mode(VIDEO_MODE_MONITOR_0)->name);

	memset(&info, 0, sizeof(info));
	video_modes_from_edid(&info, -1);
}

/* Every fixed mode has a timing of its own size; 800x600's is the one
 * the generator makes. */
static void
test_fixed_timings(void)
{
	struct video_timing made;
	unsigned refresh;

	for (unsigned id = 0; id < VIDEO_MODE_FIXED_COUNT; id++) {
		const struct video_timing *timing = video_mode_timing(id);

		TEST_ASSERT_NOT_NULL(timing);
		TEST_ASSERT_EQUAL(video_mode(id)->width, timing->h_active);
		TEST_ASSERT_EQUAL(video_mode(id)->height, timing->v_active);
		/* Within a hertz: VESA's "72 Hz" is 72.8. */
		TEST_ASSERT_UINT_WITHIN(1000, video_mode(id)->refresh_hz *
		    1000u, millihertz(timing));
		TEST_ASSERT_TRUE(timing->bit_clk_khz <=
		    VIDEOMODE_MAX_BIT_KHZ);
	}
	/* These four are the generator's own, and named by its rate. */
	static const uint8_t generated[] = {VIDEO_MODE_800x600,
	    VIDEO_MODE_854x480, VIDEO_MODE_1024x576, VIDEO_MODE_1280x800};
	for (unsigned i = 0; i < sizeof(generated); i++) {
		const struct video_mode *mode = video_mode(generated[i]);
		const struct video_timing *timing =
		    video_mode_timing(generated[i]);

		memset(&made, 0, sizeof(made));
		TEST_ASSERT_TRUE(videomode_fit(mode->width, mode->height, 60,
		    &made, &refresh));
		TEST_ASSERT_EQUAL(mode->refresh_hz, refresh);
		TEST_ASSERT_EQUAL(made.bit_clk_khz, timing->bit_clk_khz);
		TEST_ASSERT_EQUAL(made.v_sync, timing->v_sync);
		TEST_ASSERT_EQUAL(made.v_back, timing->v_back);
		TEST_ASSERT_EQUAL(made.h_front, timing->h_front);
		TEST_ASSERT_EQUAL(made.h_positive, timing->h_positive);
	}
	TEST_ASSERT_NULL(video_mode_timing(VIDEO_MODE_FIXED_COUNT));
	TEST_ASSERT_NULL(video_mode_timing(VIDEO_MODE_COUNT));
}

/* What we can't show of a monitor's list, and why. */
static void
test_reach(void)
{
	struct edid_info info;
	unsigned best;

	bench_monitor(&info);
	info.min_v_hz = 56;		/* as the bench monitor really says */
	TEST_ASSERT_EQUAL(VIDEOMODE_REACH_TOO_BIG,
	    videomode_reach(&info, &info.modes[0], &best));	/* 1080p */
	TEST_ASSERT_EQUAL(VIDEOMODE_REACH_YES,
	    videomode_reach(&info, &info.modes[2], &best));	/* 800x600 */
	TEST_ASSERT_EQUAL(60, best);
	TEST_ASSERT_EQUAL(VIDEOMODE_REACH_TOO_SLOW,
	    videomode_reach(&info, &info.modes[3], &best));	/* 1024x768 */
	TEST_ASSERT_EQUAL(40, best);
	TEST_ASSERT_EQUAL(VIDEOMODE_REACH_INTERLACED,
	    videomode_reach(&info, &info.modes[9], &best));
	/* Listed at 30 Hz: 40 will do, whatever the range's floor. */
	info.modes[3].refresh_hz = 30;
	TEST_ASSERT_EQUAL(VIDEOMODE_REACH_YES,
	    videomode_reach(&info, &info.modes[3], &best));
	/* No range given: 50 Hz is assumed, and 40 is short of it. */
	info.modes[3].refresh_hz = 60;
	info.has_range = false;
	TEST_ASSERT_EQUAL(VIDEOMODE_REACH_TOO_SLOW,
	    videomode_reach(&info, &info.modes[3], &best));
}

/*
 * A slot defined before the EDID was read (the saved mode) stays where
 * it is, and its size is not given a second slot.
 */
static void
test_pinned_slot(void)
{
	struct edid_info info;
	unsigned pinned = VIDEO_MODE_MONITOR_0 + 1;

	memset(&info, 0, sizeof(info));
	video_modes_from_edid(&info, -1);
	TEST_ASSERT_TRUE(video_mode_define(pinned, 1280, 1024));
	bench_monitor(&info);
	video_modes_from_edid(&info, (int)pinned);
	TEST_ASSERT_EQUAL(640, video_mode(VIDEO_MODE_MONITOR_0)->height);
	TEST_ASSERT_EQUAL(1024, video_mode(pinned)->height);
	TEST_ASSERT_EQUAL(864, video_mode(VIDEO_MODE_MONITOR_0 + 2)->height);
	TEST_ASSERT_EQUAL(960, video_mode(VIDEO_MODE_MONITOR_0 + 3)->height);
	TEST_ASSERT_EQUAL(0, video_mode(VIDEO_MODE_MONITOR_0 + 4)->width);

	/* The same again gives the same: a trial's id relies on it. */
	video_modes_from_edid(&info, (int)pinned);
	TEST_ASSERT_EQUAL(864, video_mode(VIDEO_MODE_MONITOR_0 + 2)->height);

	/* A size nothing fits empties the slot; a fixed id is refused. */
	TEST_ASSERT_FALSE(video_mode_define(pinned, 1920, 1080));
	TEST_ASSERT_EQUAL(0, video_mode(pinned)->width);
	TEST_ASSERT_FALSE(video_mode_define(VIDEO_MODE_640x480, 800, 600));
	memset(&info, 0, sizeof(info));
	video_modes_from_edid(&info, -1);
}

int
main(void)
{
	UNITY_BEGIN();
	RUN_TEST(test_fit_800x600);
	RUN_TEST(test_fit_slower_than_asked);
	RUN_TEST(test_fit_rules_hold);
	RUN_TEST(test_fit_refuses);
	RUN_TEST(test_fixed_modes);
	RUN_TEST(test_from_edid);
	RUN_TEST(test_fixed_timings);
	RUN_TEST(test_reach);
	RUN_TEST(test_range_limits);
	RUN_TEST(test_pinned_slot);
	return UNITY_END();
}
