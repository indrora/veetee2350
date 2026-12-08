/*
 * edid.h — what a monitor says about itself.
 *
 * A monitor holds a little ROM, the EDID, in 128-byte blocks: a base
 * block (VESA E-EDID 1.3 / 1.4) and, on anything with an HDMI socket, a
 * CTA-861 extension block after it. This turns those bytes into a struct
 * the firmware can ask questions of: what is it called, which timing
 * does it prefer, which modes does it list, how fast a pixel clock will
 * it take.
 *
 * It only reports. Choosing a video mode from the answer is somebody
 * else's job (docs/plan-board-split.md): read what is safe first, decide
 * what to offer afterwards.
 *
 * A block at a time, so whoever reads the ROM (lib/hal/ddc.h) needs one
 * 128-byte buffer and no more:
 *
 *	struct edid_info info;
 *	if (edid_parse_base(block0, &info) == EDID_OK)
 *		for (n = 1; n <= info.extensions; n++)
 *			edid_parse_extension(blockn, &info);
 *
 * Trust: the bytes come down a cable from a device we didn't make. Every
 * block is checksummed before a field of it is believed, every offset
 * inside it is bounded by the block, and the lists here have fixed sizes
 * and say when they overflowed. A monitor can lie; it can't make this
 * read or write outside its arguments.
 *
 * What is NOT parsed, on purpose, until something needs it: colour
 * characteristics, audio, speaker and colorimetry blocks, DisplayID
 * extensions, the range limits' GTF/CVT formula data, and the 1.4
 * "offset" flags that push a range limit past 255 (no monitor we can
 * drive needs them).
 *
 * Layering: pure. No hardware headers, no allocation; host-tested
 * (test/test_edid).
 */
#ifndef EDID_H
#define EDID_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define EDID_BLOCK_SIZE		128

/* Sizes of the fixed lists. A list that fills sets info->truncated. */
#define EDID_MAX_DETAILED	6
#define EDID_MAX_MODES		48

enum edid_status {
	EDID_OK,
	EDID_BAD_HEADER,	/* base block: not 00 FF FF FF FF FF FF 00 */
	EDID_BAD_CHECKSUM,	/* the block's bytes don't sum to 0 mod 256 */
	EDID_UNKNOWN_BLOCK,	/* an extension that isn't CTA-861: skipped */
};

/* Where a mode in the list came from: how much to believe it, roughly. */
enum edid_source {
	EDID_FROM_ESTABLISHED,	/* a bit in the base block's fixed list */
	EDID_FROM_STANDARD,	/* a two-byte "standard timing" */
	EDID_FROM_DETAILED,	/* a full detailed timing descriptor */
	EDID_FROM_CTA,		/* a video code (VIC) in the CTA block */
};

/*
 * A detailed timing: everything a video driver needs to produce the
 * mode, in pixels and lines. Totals are active + front + sync + back.
 */
struct edid_timing {
	uint32_t	pixel_khz;
	uint16_t	h_active, h_front, h_sync, h_back;
	uint16_t	v_active, v_front, v_sync, v_back;
	bool		h_sync_positive;
	bool		v_sync_positive;
	bool		interlaced;
};

/* A mode the monitor lists, by its numbers only. */
struct edid_mode {
	uint16_t	width;
	uint16_t	height;		/* of a frame, also when interlaced */
	uint8_t		refresh_hz;	/* rounded: 59.94 is 60 */
	uint8_t		source;		/* enum edid_source */
	bool		interlaced;
};

struct edid_info {
	/* Identity. */
	char		vendor[4];	/* PNP id, e.g. "DEL"; NUL-ended */
	uint16_t	product;
	uint32_t	serial;
	uint16_t	year;		/* of manufacture, or of the model */
	uint8_t		version;	/* 1 */
	uint8_t		revision;	/* 3 or 4, mostly */
	char		name[14];	/* monitor name descriptor, or "" */

	bool		digital;	/* input type bit; false: analogue */
	uint8_t		width_cm;	/* 0: unknown (a projector) */
	uint8_t		height_cm;

	/*
	 * Range limits descriptor, if there was one. max_pixel_mhz is 0
	 * when the monitor gave limits but left the clock out.
	 */
	bool		has_range;
	uint8_t		min_v_hz, max_v_hz;
	uint8_t		min_h_khz, max_h_khz;
	uint16_t	max_pixel_mhz;

	/*
	 * Detailed timings, in the order found; the base block's come
	 * first, and detailed[0] is the monitor's preferred timing (1.3
	 * and later say the first one always is).
	 */
	struct edid_timing detailed[EDID_MAX_DETAILED];
	uint8_t		detailed_count;

	/* Every mode listed anywhere, each once. */
	struct edid_mode modes[EDID_MAX_MODES];
	uint8_t		mode_count;

	uint8_t		extensions;	/* blocks that follow the base one */

	/* From the CTA block's HDMI vendor data, if any. */
	bool		hdmi;		/* false: treat as DVI, no audio */
	uint16_t	max_tmds_mhz;	/* 0: not stated (then 165 is safe) */

	bool		truncated;	/* a list above was too short */
};

/* Do a block's 128 bytes sum to zero? Any block, base or extension. */
bool	edid_block_ok(const uint8_t block[EDID_BLOCK_SIZE]);

/*
 * Parse block 0 into *info, replacing all of it. On anything but
 * EDID_OK *info is zeroed: nothing half-read.
 */
enum edid_status edid_parse_base(const uint8_t block[EDID_BLOCK_SIZE],
	    struct edid_info *info);

/*
 * Add what an extension block says to an *info from edid_parse_base. On
 * anything but EDID_OK *info is left as it was.
 */
enum edid_status edid_parse_extension(const uint8_t block[EDID_BLOCK_SIZE],
	    struct edid_info *info);

/* A detailed timing's refresh rate in Hz, rounded; 0 if it is nonsense. */
unsigned edid_timing_refresh(const struct edid_timing *timing);

/*
 * Does the monitor list this progressive mode? A listing is a promise;
 * no listing is not a refusal (many monitors take modes they never
 * mention), so false means "ask more carefully", not "no".
 */
bool	edid_lists_mode(const struct edid_info *info, unsigned width,
	    unsigned height, unsigned refresh_hz);

#endif /* EDID_H */
