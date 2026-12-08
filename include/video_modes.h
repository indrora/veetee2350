/*
 * video_modes.h — the output resolutions VeeTee can drive.
 *
 * Pure data: the FIXED modes, shared by the video drivers (which map
 * each to a timing and a core voltage). Their index is what the
 * settings store. After them come the ids of the "monitor slots", modes
 * generated at boot for sizes the monitor lists; those, and the lookup
 * for any id (video_mode()), are lib/videomode's. Nothing but
 * lib/videomode and the drivers' tables should index
 * video_modes_fixed[] itself.
 *
 * Every mode runs the system clock at its TMDS bit clock (10 x pixel
 * clock). Budgets below are per line, from measured costs of ~6.8
 * cycles/pixel for TMDS encode (core 1) and ~5.7 for text render (core 0);
 * both must stay under the line period with margin:
 *
 *   mode            sysclk   line    encode  render
 *   640x480 @60     252 MHz   8000    ~4350   ~3650
 *   640x480 @72     315 MHz   8320    ~4350   ~3650
 *   720x480 @60     270 MHz   8580    ~4900   ~4100
 *   800x480 @60     295 MHz   9920    ~5450   ~4550
 *   960x540 @60     372 MHz  11040    ~6500   ~5500
 *   1280x720 @30    372 MHz  16500    ~8700   ~7300
 *   1280x720 @24    297 MHz  16500    ~8700   ~7300
 *   800x600 @60     360 MHz   9600    ~5450   ~4550
 *   1024x768 @40    372 MHz  11840    ~6950   ~5850
 *   1024x768 @30    288 MHz  11840    ~6950   ~5850
 *   854x480 @60     312 MHz  10140    ~5800   ~4850
 *   1024x576 @53    372 MHz  11840    ~6950   ~5850
 *   1280x800 @32    372 MHz  14400    ~8700   ~7300
 *   1024x576 @60    432 MHz  11840    ~6950   ~5850   overclocked
 *   1024x768 @50    468 MHz  11840    ~6950   ~5850   overclocked
 *   1024x768i @60   372 MHz  11840    ~6950   ~5850   interlaced
 *   960x1080i @60   372 MHz  11000    ~6520   ~5490   interlaced
 * (From 800x600 down the costs are scaled from the per-pixel figures,
 * not measured; and the encode column is the PIO driver's. HSTX encodes
 * in hardware.)
 *
 * 640x480 @72 is VESA's (31.5 MHz pixel clock, 832 x 520 total): the
 * same picture with 25% more CPU, at 1.25 V. It's the default since
 * the board got a heatsink (devlog 025); 60 Hz stays for sinks that
 * want it. The per-line budget barely moves (8320 vs 8000 cycles: the
 * line is 832 pixels long, not 800) -- sysclk is the bit clock, so a
 * faster clock means more lines a second, not more cycles a line. What
 * grows is the main loop's share: parsing and scrolling run 25% faster.
 *
 * 800x600 @60 as VESA has it (40 MHz, so 400 MHz) is left out: beyond
 * what the RP2350 sensibly overclocks to. The 800x600 @60 here is the
 * same picture with CVT's reduced blanking (960 x 625 total rather than
 * 1056 x 628), which needs only 36 MHz. A CRT wouldn't take it; a flat
 * panel has no beam to fly back and mostly does. The two 1024x768 modes
 * are the same idea pushed further: reduced blanking and then as many
 * frames a second as the clock allows (372 MHz: 40) or a round, gentler
 * 30. No monitor lists those; whether one takes them is for SET-UP's
 * trial to find out (devlog 042). 1280x720 @30 is PicoDVI's nonstandard half-rate 720p
 * (37.125 MHz pixel clock); sinks that only take CEA 720p60 won't lock.
 * 1280x720 @24 is the same frame at 29.7 MHz: the per-line budget is
 * identical (it depends only on the line length), but sysclk drops to
 * 297 MHz at 1.2 V -- a much gentler overclock, for anyone happy with 24
 * frames a second on a text terminal.
 */
#ifndef VIDEO_MODES_H
#define VIDEO_MODES_H

#include <stdint.h>

struct video_mode {
	const char	*name;
	uint16_t	 width;
	uint16_t	 height;
	uint8_t		 refresh_hz;
};

enum video_mode_id {
	VIDEO_MODE_640x480,
	VIDEO_MODE_720x480,
	VIDEO_MODE_800x480,
	VIDEO_MODE_960x540,
	VIDEO_MODE_1280x720,
	VIDEO_MODE_1280x720_24,
	VIDEO_MODE_640x480_72,	/* appended: settings store the index */
	VIDEO_MODE_800x600,
	VIDEO_MODE_1024x768_40,
	VIDEO_MODE_1024x768_30,
	VIDEO_MODE_854x480,	/* FWVGA */
	VIDEO_MODE_1024x576,	/* WSVGA, the 16:9 one */
	VIDEO_MODE_1280x800,	/* WXGA */
	/* Overclocked: sysclk above 372 MHz (videomode.h). Always tried
	 * first, never just set. */
	VIDEO_MODE_1024x576_60,
	VIDEO_MODE_1024x768_50,
	/* Interlaced: two fields a frame (videomode.h). A spike, devlog
	 * 047: HSTX driver and debug builds only. */
	VIDEO_MODE_1024x768I_60,
	VIDEO_MODE_960x1080I_60,	/* 1080i at half the pixel clock */
	VIDEO_MODE_FIXED_COUNT,
	/*
	 * Monitor slots (lib/videomode): ids, with no table entry here.
	 * They start well clear of the fixed ids, so that appending a
	 * fixed mode never renumbers a slot somebody has saved. The ids
	 * between are nothing (video_mode_exists()).
	 */
	VIDEO_MODE_MONITOR_0 = 24,
	VIDEO_MODE_COUNT = VIDEO_MODE_MONITOR_0 + 6
};
static_assert(VIDEO_MODE_FIXED_COUNT <= VIDEO_MODE_MONITOR_0);

#define VIDEO_MONITOR_SLOTS	(VIDEO_MODE_COUNT - VIDEO_MODE_MONITOR_0)
/* Ids are bits of a uint32_t in places (the modes on trial), and one
 * crosses a restart in five bits (board_reboot_trying). */
static_assert(VIDEO_MODE_COUNT <= 32);

/*
 * The widest and the tallest picture any mode has: not one mode (the
 * widest is 1280x720, the tallest 960x1080i). Line buffers are sized
 * by the width, the renderer's per-line tables by the height (two
 * bytes a line: 1080 over 1024 cost 112 bytes).
 */
#define VIDEO_MAX_WIDTH		1280
#define VIDEO_MAX_HEIGHT	1080

static const struct video_mode video_modes_fixed[VIDEO_MODE_FIXED_COUNT] = {
	[VIDEO_MODE_640x480] = {"640x480 @ 60 Hz", 640, 480, 60},
	[VIDEO_MODE_720x480] = {"720x480 @ 60 Hz", 720, 480, 60},
	[VIDEO_MODE_800x480] = {"800x480 @ 60 Hz", 800, 480, 60},
	[VIDEO_MODE_960x540] = {"960x540 @ 60 Hz", 960, 540, 60},
	[VIDEO_MODE_1280x720] = {"1280x720 @ 30 Hz", 1280, 720, 30},
	[VIDEO_MODE_1280x720_24] = {"1280x720 @ 24 Hz (low clock)", 1280, 720,
	    24},
	[VIDEO_MODE_640x480_72] = {"640x480 @ 72 Hz", 640, 480, 72},
	[VIDEO_MODE_800x600] = {"800x600 @ 60 Hz (reduced blanking)", 800,
	    600, 60},
	[VIDEO_MODE_1024x768_40] = {"1024x768 @ 40 Hz", 1024, 768, 40},
	[VIDEO_MODE_1024x768_30] = {"1024x768 @ 30 Hz (low clock)", 1024,
	    768, 30},
	[VIDEO_MODE_854x480] = {"854x480 @ 60 Hz", 854, 480, 60},
	[VIDEO_MODE_1024x576] = {"1024x576 @ 53 Hz", 1024, 576, 53},
	[VIDEO_MODE_1280x800] = {"1280x800 @ 32 Hz", 1280, 800, 32},
	[VIDEO_MODE_1024x576_60] = {"1024x576 @ 60 Hz (overclock)", 1024,
	    576, 60},
	[VIDEO_MODE_1024x768_50] = {"1024x768 @ 50 Hz (overclock)", 1024,
	    768, 50},
	[VIDEO_MODE_1024x768I_60] = {"1024x768i @ 60 Hz (interlaced)", 1024,
	    768, 60},
	[VIDEO_MODE_960x1080I_60] = {"960x1080i @ 60 Hz (interlaced)", 960,
	    1080, 60},
};

/* The order SET-UP lists them in (the enum's is storage order). */
static const uint8_t video_mode_order[VIDEO_MODE_FIXED_COUNT] = {
	VIDEO_MODE_640x480,
	VIDEO_MODE_640x480_72,
	VIDEO_MODE_720x480,
	VIDEO_MODE_800x480,
	VIDEO_MODE_854x480,
	VIDEO_MODE_800x600,
	VIDEO_MODE_960x540,
	VIDEO_MODE_1024x576,
	VIDEO_MODE_1024x576_60,
	VIDEO_MODE_1024x768_50,
	VIDEO_MODE_1024x768_40,
	VIDEO_MODE_1024x768_30,
	VIDEO_MODE_1024x768I_60,
	VIDEO_MODE_960x1080I_60,
	VIDEO_MODE_1280x720,
	VIDEO_MODE_1280x720_24,
	VIDEO_MODE_1280x800,
};

#endif /* VIDEO_MODES_H */
