/*
 * videomode.h -- the list of video modes: the fixed ones of
 * video_modes.h, then a few made for the monitor that is plugged in.
 *
 * Why two kinds. The fixed modes are timings somebody ran and measured;
 * they need no monitor to say anything and are where a factory reset
 * lands. But a monitor lists sizes of its own (EDID), and at the
 * timings it lists them nearly all want a faster pixel clock than the
 * 37.2 MHz we have (devlog 042). So for each such size we *generate* a
 * timing that fits: CVT's reduced blanking, at 60 Hz if the clock
 * reaches, else at as many frames a second as it does. Those go in the
 * "monitor slots", ids VIDEO_MODE_MONITOR_0 and up, after the fixed ids.
 *
 * A slot's meaning depends on the monitor, so an id alone cannot be
 * saved: settings keep the slot's width and height beside it
 * (settings.h, monitor_width), and the boot defines that slot from them
 * (video_mode_define) before it has read any EDID. The other slots are
 * filled from the EDID afterwards (video_modes_from_edid), around the
 * one already defined: "pinned".
 *
 * No existing library fits: libxcvt computes CVT timings for a given
 * refresh rate, in floating point with calloc; what we need is the
 * other way round (the best rate under a clock ceiling, on clocks our
 * PLL makes exactly) and is forty lines of integers.
 *
 * Layering: pure (uses lib/edid's struct only). One table, main-loop
 * code on core 0 only; the video drivers read a timing in video_init.
 */
#ifndef VIDEOMODE_H
#define VIDEOMODE_H

#include <stdbool.h>
#include <stdint.h>

#include "edid.h"
#include "video_modes.h"

/*
 * The clocks a generated mode may use: TMDS bit clocks, which the
 * drivers run sysclk at. Multiples of 12 MHz, because the crystal is 12
 * MHz (so the PLL makes them exactly) and the USB host's PIO wants a
 * sysclk it can divide to 48 MHz cleanly. 372 MHz is the most the
 * RP2350 does at 1.3 V (video_modes.h); nothing below 252 MHz, the
 * clock of 640x480 @ 60, so no mode runs the CPU slower than that one.
 */
#define VIDEOMODE_MIN_BIT_KHZ	252'000u
#define VIDEOMODE_MAX_BIT_KHZ	372'000u
#define VIDEOMODE_STEP_BIT_KHZ	12'000u

/*
 * Overclocking. Above 372 MHz the RP2350 is past what anybody promises
 * at 1.30 V (the most its regulator gives without being unlocked, which
 * we don't): some chips do 430, some fall over at 400, and heat moves
 * the line. So a mode that needs it is never simply set. It is always
 * tried first (app.c, "trying a video mode"), with the watchdog short
 * and a self-test running while the question is on screen, and a chip
 * that can't hold it is back in its old mode without anybody doing
 * anything. 480 MHz is where we stop offering: 48 MHz of pixels.
 */
#define VIDEOMODE_OVERCLOCK_BIT_KHZ	480'000u

/* Fewer frames a second than this is not offered: the cursor crawls. */
#define VIDEOMODE_MIN_REFRESH	24u
/* Nor more than this asked for: CVT's reduced blanking is a 60 Hz
 * timing, and a terminal gains nothing above it. */
#define VIDEOMODE_MAX_REFRESH	60u

/*
 * A monitor that gives no range limits is taken to want this many
 * frames a second or more: what the limits of ordinary flat panels say
 * (50 or 56 to 75 Hz). A capture box will lock to 25 Hz and say
 * nothing; the monitor behind it says "out of range" (devlog 043).
 */
#define VIDEOMODE_ASSUMED_MIN_REFRESH	50u

/* A whole timing, as both video drivers want it. */
struct video_timing {
	uint16_t	h_front, h_sync, h_back, h_active;
	uint16_t	v_front, v_sync, v_back, v_active;
	bool		h_positive, v_positive;	/* sync pulse is high */
	uint32_t	bit_clk_khz;		/* 10 x the pixel clock */
	/*
	 * Interlaced: the frame goes out as two fields, the even picture
	 * lines and then the odd ones, each behind a vertical blanking
	 * interval of its own. The sink sees a vertical sync twice a
	 * frame, so its "refresh rate" is the field rate: twice what the
	 * same clock gives a whole frame, which is the point. v_front,
	 * v_sync and v_back are the *first field's* blanking, in lines;
	 * the second field's is half a line later and one line longer
	 * (its sync starts and ends in mid-line: that half line is how a
	 * sink tells the fields apart), so a frame is
	 * 2 x blanking + 1 + v_active lines, an odd number. v_active is
	 * the whole picture's height, and must be even.
	 */
	bool		interlaced;
};

/* Lines in a whole frame of `timing`, blanking and all. */
static inline unsigned
video_timing_frame_lines(const struct video_timing *timing)
{
	unsigned blanking = timing->v_front + timing->v_sync + timing->v_back;

	return timing->interlaced ?
	    2u * blanking + 1u + timing->v_active :
	    blanking + timing->v_active;
}

/* Vertical syncs a second, in millihertz: frames, or fields when the
 * timing is interlaced. What a monitor calls the refresh rate. */
static inline unsigned
video_timing_millihertz(const struct video_timing *timing)
{
	unsigned h_total = timing->h_front + timing->h_sync +
	    timing->h_back + timing->h_active;
	uint64_t lines = (uint64_t)h_total * video_timing_frame_lines(timing);

	return (unsigned)((uint64_t)timing->bit_clk_khz * 100'000u *
	    (timing->interlaced ? 2u : 1u) / lines);
}

/*
 * A timing for width x height at `max_refresh` Hz, or at the highest
 * rate below it the clock allows. False: the size is out of range, or
 * would run under VIDEOMODE_MIN_REFRESH. `refresh_hz` gets the rate,
 * rounded.
 */
bool	videomode_fit(unsigned width, unsigned height, unsigned max_refresh,
	    struct video_timing *timing, unsigned *refresh_hz);
/* The same with a clock ceiling of the caller's: VIDEOMODE_MAX_BIT_KHZ
 * (what videomode_fit uses) or VIDEOMODE_OVERCLOCK_BIT_KHZ. */
bool	videomode_fit_clock(unsigned width, unsigned height,
	    unsigned max_refresh, uint32_t max_bit_khz,
	    struct video_timing *timing, unsigned *refresh_hz);

/*
 * Are overclocked modes offered at all? Not until somebody says so, and
 * the only somebody is a debug build (app.c, VEETEE_DEBUG_BUILD): on
 * the one chip they were tried on, none of them held (devlog 046). With
 * this off there are none: video_mode_list() and video_mode_offered()
 * leave the fixed ones out, video_modes_from_edid() makes none,
 * video_mode_define() refuses one, and videomode_reach() stops at the
 * ordinary clock. Call it before any of those; it does not go back
 * over slots already filled.
 */
void	videomode_offer_overclock(bool offer);
bool	videomode_overclock_offered(void);
/*
 * The same switch for interlaced modes, off until somebody says the
 * video driver can send fields (video.h, video_can_interlace) and that
 * this is a build that tries things (devlog 047).
 */
void	videomode_offer_interlace(bool offer);

/* Does this timing run the chip above its ordinary top clock? */
static inline bool
video_timing_overclocked(const struct video_timing *timing)
{
	return timing->bit_clk_khz > VIDEOMODE_MAX_BIT_KHZ;
}

static inline bool
video_mode_is_monitor(unsigned id)
{
	return id >= VIDEO_MODE_MONITOR_0 && id < VIDEO_MODE_COUNT;
}

/* Is `id` a mode at all: a fixed one or a monitor slot (even an empty
 * one), not one of the unused numbers between? */
static inline bool
video_mode_exists(unsigned id)
{
	return id < VIDEO_MODE_FIXED_COUNT || video_mode_is_monitor(id);
}

/*
 * Mode `id`: never nullptr. An id out of range gives 640x480 @ 60; a
 * monitor slot with nothing in it has width 0 and must not be offered.
 */
const struct video_mode *video_mode(unsigned id);

/* Mode `id`'s timing: a fixed mode's from the table, a monitor slot's
 * as generated. nullptr for an empty slot or an id out of range. */
const struct video_timing *video_mode_timing(unsigned id);

/* Is mode `id` an overclocked one? (False for an empty slot.) */
bool	video_mode_overclocked(unsigned id);

/*
 * May mode `id` be chosen in this build: a fixed mode or a filled slot,
 * and not an overclocked or interlaced one unless those are offered? Saved settings
 * and a trial's id come from another boot, perhaps another build, so
 * the boot asks this before it believes either.
 */
bool	video_mode_offered(unsigned id);

/* Put width x height in slot `id`, overclocking if told it may and it
 * must. False (slot emptied): no timing fits, `id` is not a slot, or
 * `overclock` is asked for and overclocked modes are not offered. */
bool	video_mode_define(unsigned id, unsigned width, unsigned height,
	    bool overclock);

/*
 * Fill the slots from what the monitor lists: each size once, in the
 * EDID's order, that isn't interlaced, isn't a fixed mode's size, that
 * a timing can be made for, and whose timing is inside the
 * monitor's range limits (frames a second and lines a second; with no
 * limits given, VIDEOMODE_ASSUMED_MIN_REFRESH or more). The ordinary
 * clock is tried first; if that falls short of the range, an
 * overclocked timing, and the mode is then an overclocked one. A size we can
 * only show slower than the monitor says it takes is not offered: it
 * is not one of the monitor's modes any more. `pinned` (a slot id, or -1) is left as it
 * is and its size not repeated. The same EDID and the same pinned slot
 * always give the same table: a mode's trial depends on that (it
 * crosses a restart as a bare id).
 */
void	video_modes_from_edid(const struct edid_info *info, int pinned);

/*
 * Can we show a size the monitor lists, and if not, why not? This is
 * arithmetic, not a guess:
 *
 *   TOO_BIG     wider than the line buffers or taller than the
 *               renderer's tables (VIDEO_MAX_WIDTH, VIDEO_MAX_HEIGHT),
 *               or an odd width.
 *   INTERLACED  neither driver sends fields.
 *   TOO_SLOW    it fits, but even with the least blanking CVT allows
 *               and the fastest clock, overclocked, the frame rate (`best_hz`; 0:
 *               under VIDEOMODE_MIN_REFRESH) is below what the monitor
 *               takes: its range's floor, or the listed rate if that
 *               is lower, or VIDEOMODE_ASSUMED_MIN_REFRESH with no
 *               range given.
 *
 * The clock is the wall: 37.2 MHz of pixels, 48 overclocked (above).
 * Both drivers run sysclk at the TMDS bit clock, 10 x the pixel clock,
 * and 372 MHz is the RP2350's limit at 1.3 V. HSTX itself goes faster (other firmware sends 640
 * Mbit/s and more by clocking it at sysclk rather than sysclk / 2), but
 * that leaves 5 sysclk cycles a pixel, and this renderer takes 5.7 on
 * one core (video_modes.h). Until it draws on two cores, TOO_SLOW is
 * final.
 */
enum videomode_reach {
	VIDEOMODE_REACH_YES,
	VIDEOMODE_REACH_TOO_SLOW,
	VIDEOMODE_REACH_TOO_BIG,
	VIDEOMODE_REACH_INTERLACED,
};

enum videomode_reach videomode_reach(const struct edid_info *info,
	    const struct edid_mode *listed, unsigned *best_hz);

/* The ids to offer, in SET-UP's order: the fixed ones (video_mode_order)
 * that are offered, then the slots that hold something. Returns how
 * many. */
unsigned video_mode_list(uint8_t ids[VIDEO_MODE_COUNT]);

#endif /* VIDEOMODE_H */
