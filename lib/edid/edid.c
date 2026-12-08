/*
 * edid.c — EDID base block and CTA-861 extension parsing (see edid.h).
 *
 * Byte offsets below are from VESA E-EDID 1.4 (base block) and CTA-861
 * (extension), written out where they are used rather than as a wall of
 * #defines: each is used once, and the comment beside it says more than
 * a name would.
 */
#include "edid.h"

#include <string.h>

/* The base block's four 18-byte descriptors. */
#define DESCRIPTOR_SIZE		18
#define BASE_DESCRIPTORS	54
#define BASE_DESCRIPTOR_COUNT	4

/* Display descriptor tags (byte 3 of a descriptor that isn't a timing). */
#define TAG_NAME		0xfc
#define TAG_RANGE		0xfd

/* CTA-861 extension. */
#define CTA_EXTENSION_TAG	0x02
#define CTA_BLOCK_VIDEO		2
#define CTA_BLOCK_VENDOR	3

static unsigned
le16(const uint8_t *bytes)
{
	return (unsigned)bytes[0] | (unsigned)bytes[1] << 8;
}

bool
edid_block_ok(const uint8_t block[EDID_BLOCK_SIZE])
{
	uint8_t sum = 0;

	for (size_t i = 0; i < EDID_BLOCK_SIZE; i++)
		sum = (uint8_t)(sum + block[i]);
	return sum == 0;
}

unsigned
edid_timing_refresh(const struct edid_timing *timing)
{
	uint32_t h_total = (uint32_t)timing->h_active + timing->h_front +
	    timing->h_sync + timing->h_back;
	uint32_t v_total = (uint32_t)timing->v_active + timing->v_front +
	    timing->v_sync + timing->v_back;
	uint32_t pixels = h_total * v_total;	/* < 2^26: 13-bit fields */

	if (pixels == 0)
		return 0;
	/*
	 * Hz = clock / pixels per frame, rounded to nearest. An
	 * interlaced timing describes one field, so this is its field
	 * rate, which is what such modes are named by (1080i60). The
	 * clock is at most 655 350 kHz, so * 1000 needs 64 bits.
	 */
	return (unsigned)(((uint64_t)timing->pixel_khz * 1000u + pixels / 2) /
	    pixels);
}

/* Add a mode to the list unless it is there already or is nonsense. */
static void
add_mode(struct edid_info *info, unsigned width, unsigned height,
    unsigned refresh_hz, bool interlaced, enum edid_source source)
{
	if (width == 0 || height == 0 || refresh_hz == 0 || refresh_hz > 255)
		return;
	for (unsigned i = 0; i < info->mode_count; i++) {
		const struct edid_mode *mode = &info->modes[i];
		if (mode->width == width && mode->height == height &&
		    mode->refresh_hz == refresh_hz &&
		    mode->interlaced == interlaced)
			return;
	}
	if (info->mode_count == EDID_MAX_MODES) {
		info->truncated = true;
		return;
	}
	info->modes[info->mode_count++] = (struct edid_mode){
		.width = (uint16_t)width,
		.height = (uint16_t)height,
		.refresh_hz = (uint8_t)refresh_hz,
		.source = (uint8_t)source,
		.interlaced = interlaced,
	};
}

/*
 * An 18-byte detailed timing descriptor, whose first two bytes (the
 * pixel clock in units of 10 kHz) the caller has found to be non-zero.
 * Twelve-bit and ten-bit fields are split between a low byte and
 * nibbles or bit pairs of a shared high byte.
 */
static void
add_detailed(struct edid_info *info, const uint8_t *d)
{
	struct edid_timing timing = {
		.pixel_khz = le16(d) * 10u,
		.h_active = (uint16_t)(d[2] | (d[4] & 0xf0u) << 4),
		.v_active = (uint16_t)(d[5] | (d[7] & 0xf0u) << 4),
		.h_front = (uint16_t)(d[8] | (d[11] & 0xc0u) << 2),
		.h_sync = (uint16_t)(d[9] | (d[11] & 0x30u) << 4),
		.v_front = (uint16_t)(d[10] >> 4 | (d[11] & 0x0cu) << 2),
		.v_sync = (uint16_t)((d[10] & 0x0fu) | (d[11] & 0x03u) << 4),
		.interlaced = (d[17] & 0x80) != 0,
	};
	unsigned h_blank = d[3] | (d[4] & 0x0fu) << 8;
	unsigned v_blank = d[6] | (d[7] & 0x0fu) << 8;

	/*
	 * The back porch isn't stored: it is what is left of the
	 * blanking. A descriptor whose front porch and sync don't fit in
	 * its blanking is broken; drop it rather than wrap around.
	 */
	if (timing.h_active == 0 || timing.v_active == 0 ||
	    h_blank < (unsigned)timing.h_front + timing.h_sync ||
	    v_blank < (unsigned)timing.v_front + timing.v_sync)
		return;
	timing.h_back = (uint16_t)(h_blank - timing.h_front - timing.h_sync);
	timing.v_back = (uint16_t)(v_blank - timing.v_front - timing.v_sync);
	/*
	 * Sync polarity only means anything for "digital separate" sync
	 * (bits 4-3 both set), which is what every DVI/HDMI sink says.
	 * Otherwise leave both negative.
	 */
	if ((d[17] & 0x18) == 0x18) {
		timing.v_sync_positive = (d[17] & 0x04) != 0;
		timing.h_sync_positive = (d[17] & 0x02) != 0;
	}

	if (info->detailed_count < EDID_MAX_DETAILED)
		info->detailed[info->detailed_count++] = timing;
	else
		info->truncated = true;
	/* An interlaced descriptor gives a field's lines; modes are named
	 * by the frame's. */
	add_mode(info, timing.h_active,
	    timing.interlaced ? timing.v_active * 2u : timing.v_active,
	    edid_timing_refresh(&timing), timing.interlaced,
	    EDID_FROM_DETAILED);
}

/*
 * The monitor name: up to 13 characters, ended by a line feed and padded
 * with spaces if shorter. Anything outside printable ASCII becomes '?':
 * this string goes to a terminal screen.
 */
static void
read_name(struct edid_info *info, const uint8_t *text)
{
	size_t len = 0;

	while (len < 13 && text[len] != '\n' && text[len] != '\0') {
		info->name[len] = text[len] >= 0x20 && text[len] < 0x7f ?
		    (char)text[len] : '?';
		len++;
	}
	while (len > 0 && info->name[len - 1] == ' ')
		len--;
	info->name[len] = '\0';
}

/* The base block's "established timings": one bit each, bytes 35-37. */
static void
read_established(struct edid_info *info, const uint8_t *block)
{
	static const struct {
		uint16_t width, height;
		uint8_t refresh_hz;
		bool interlaced;
	} established[] = {
		/* byte 35, bit 7 first */
		{720, 400, 70, false}, {720, 400, 88, false},
		{640, 480, 60, false}, {640, 480, 67, false},
		{640, 480, 72, false}, {640, 480, 75, false},
		{800, 600, 56, false}, {800, 600, 60, false},
		/* byte 36 */
		{800, 600, 72, false}, {800, 600, 75, false},
		{832, 624, 75, false}, {1024, 768, 87, true},
		{1024, 768, 60, false}, {1024, 768, 70, false},
		{1024, 768, 75, false}, {1280, 1024, 75, false},
		/* byte 37: bit 7 only; the rest are the maker's own */
		{1152, 870, 75, false},
	};

	for (unsigned i = 0; i < sizeof(established) / sizeof(established[0]);
	    i++) {
		if ((block[35 + i / 8] & (0x80u >> (i % 8))) == 0)
			continue;
		add_mode(info, established[i].width, established[i].height,
		    established[i].refresh_hz, established[i].interlaced,
		    EDID_FROM_ESTABLISHED);
	}
}

/*
 * The eight "standard timings", bytes 38-53: width / 8 - 31, then an
 * aspect ratio in two bits and refresh - 60 in six.
 */
static void
read_standard(struct edid_info *info, const uint8_t *block)
{
	for (unsigned i = 0; i < 8; i++) {
		const uint8_t *pair = &block[38 + i * 2];
		unsigned width, height;

		/*
		 * Unused is 01 01 by the book. Real ROMs also write 01 00
		 * (the bench's capture dongle, six times: test_edid) and
		 * 00 00, so any first byte of 0 or 1 is unused: taken at
		 * its word it would be a 248- or 256-pixel-wide monitor.
		 */
		if (pair[0] <= 0x01)
			continue;
		width = (pair[0] + 31u) * 8u;
		switch (pair[1] >> 6) {
		case 0:
			/* 16:10 since 1.3; the code meant 1:1 before. */
			height = info->revision >= 3 ? width * 10u / 16u :
			    width;
			break;
		case 1:
			height = width * 3u / 4u;
			break;
		case 2:
			height = width * 4u / 5u;
			break;
		default:
			height = width * 9u / 16u;
			break;
		}
		add_mode(info, width, height, (pair[1] & 0x3fu) + 60u, false,
		    EDID_FROM_STANDARD);
	}
}

enum edid_status
edid_parse_base(const uint8_t block[EDID_BLOCK_SIZE], struct edid_info *info)
{
	static const uint8_t header[8] = {
		0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00,
	};

	memset(info, 0, sizeof(*info));
	if (memcmp(block, header, sizeof(header)) != 0)
		return EDID_BAD_HEADER;
	if (!edid_block_ok(block))
		return EDID_BAD_CHECKSUM;

	/*
	 * Maker: three letters, five bits each ('A' is 1), in a
	 * big-endian 16 bits. A value outside A-Z shows as '?'.
	 */
	unsigned maker = (unsigned)block[8] << 8 | block[9];
	for (unsigned i = 0; i < 3; i++) {
		unsigned letter = (maker >> (10 - 5 * i)) & 0x1f;
		info->vendor[i] = letter >= 1 && letter <= 26 ?
		    (char)('A' + letter - 1) : '?';
	}
	info->product = (uint16_t)le16(&block[10]);
	info->serial = (uint32_t)le16(&block[12]) |
	    (uint32_t)le16(&block[14]) << 16;
	info->year = (uint16_t)(1990u + block[17]);
	info->version = block[18];
	info->revision = block[19];
	info->digital = (block[20] & 0x80) != 0;
	info->width_cm = block[21];
	info->height_cm = block[22];
	info->extensions = block[126];

	/* Descriptors first: the preferred timing leads the mode list. */
	for (unsigned i = 0; i < BASE_DESCRIPTOR_COUNT; i++) {
		const uint8_t *d = &block[BASE_DESCRIPTORS +
		    i * DESCRIPTOR_SIZE];

		if (le16(d) != 0) {
			add_detailed(info, d);
		} else if (d[2] != 0) {
			/* reserved: not a display descriptor either */
		} else if (d[3] == TAG_NAME) {
			read_name(info, &d[5]);
		} else if (d[3] == TAG_RANGE) {
			info->has_range = true;
			info->min_v_hz = d[5];
			info->max_v_hz = d[6];
			info->min_h_khz = d[7];
			info->max_h_khz = d[8];
			/* In units of 10 MHz; 0xff: not given. */
			info->max_pixel_mhz = d[9] == 0xff ? 0 :
			    (uint16_t)(d[9] * 10u);
		}
	}
	read_established(info, block);
	read_standard(info, block);
	return EDID_OK;
}

/*
 * CTA-861 video codes we can name. Not the whole table (it runs past
 * 200): the 4:3 and 16:9 codes up to 1080p, which is every mode a
 * 640x480-to-720p terminal could want to know about and then some. An
 * unknown code is skipped; the monitor's detailed timings still stand.
 */
static const struct {
	uint8_t vic;
	uint16_t width, height;
	uint8_t refresh_hz;
	bool interlaced;
} cta_modes[] = {
	{1, 640, 480, 60, false},
	{2, 720, 480, 60, false}, {3, 720, 480, 60, false},
	{4, 1280, 720, 60, false},
	{5, 1920, 1080, 60, true},
	{16, 1920, 1080, 60, false},
	{17, 720, 576, 50, false}, {18, 720, 576, 50, false},
	{19, 1280, 720, 50, false},
	{20, 1920, 1080, 50, true},
	{31, 1920, 1080, 50, false},
	{32, 1920, 1080, 24, false},
	{33, 1920, 1080, 25, false},
	{34, 1920, 1080, 30, false},
	{60, 1280, 720, 24, false},
	{61, 1280, 720, 25, false},
	{62, 1280, 720, 30, false},
};

static void
add_vic(struct edid_info *info, unsigned code)
{
	/*
	 * A short video descriptor is a VIC with, for codes 1-64 only, a
	 * "native" flag in bit 7 (so 129-192 are 1-64 again). Codes from
	 * 65 use all eight bits.
	 */
	unsigned vic = code >= 129 && code <= 192 ? code & 0x7f : code;

	for (unsigned i = 0; i < sizeof(cta_modes) / sizeof(cta_modes[0]);
	    i++) {
		if (cta_modes[i].vic != vic)
			continue;
		add_mode(info, cta_modes[i].width, cta_modes[i].height,
		    cta_modes[i].refresh_hz, cta_modes[i].interlaced,
		    EDID_FROM_CTA);
		return;
	}
}

enum edid_status
edid_parse_extension(const uint8_t block[EDID_BLOCK_SIZE],
    struct edid_info *info)
{
	if (!edid_block_ok(block))
		return EDID_BAD_CHECKSUM;
	if (block[0] != CTA_EXTENSION_TAG)
		return EDID_UNKNOWN_BLOCK;

	/*
	 * Byte 2 is where the detailed timings start: data blocks run
	 * from byte 4 up to it. 0 means neither is present, and 4 means
	 * no data blocks. Everything stops short of the checksum (byte
	 * 127) whatever the ROM claims.
	 */
	unsigned timings = block[2];
	unsigned end = EDID_BLOCK_SIZE - 1;

	if (timings == 0)
		return EDID_OK;
	if (timings < 4 || timings > end)
		timings = end;	/* nonsense: read no timings at all */

	for (unsigned at = 4; at < timings;) {
		unsigned tag = block[at] >> 5;
		unsigned len = block[at] & 0x1fu;
		const uint8_t *payload = &block[at + 1];

		if (at + 1 + len > timings)
			break;	/* a block that runs off the end */
		if (tag == CTA_BLOCK_VIDEO) {
			for (unsigned i = 0; i < len; i++)
				add_vic(info, payload[i]);
		} else if (tag == CTA_BLOCK_VENDOR && len >= 5 &&
		    payload[0] == 0x03 && payload[1] == 0x0c &&
		    payload[2] == 0x00) {
			/*
			 * HDMI Licensing's id, 00-0C-03, low byte first:
			 * this sink speaks HDMI, not just DVI. Its
			 * seventh byte, if present, is the fastest TMDS
			 * clock it takes, in units of 5 MHz.
			 */
			info->hdmi = true;
			if (len >= 7)
				info->max_tmds_mhz = (uint16_t)(payload[6] *
				    5u);
		}
		at += 1 + len;
	}
	/* Then 18-byte timings until one starts with a zero clock. */
	for (unsigned at = timings; at + DESCRIPTOR_SIZE <= end;
	    at += DESCRIPTOR_SIZE) {
		if (le16(&block[at]) == 0)
			break;
		add_detailed(info, &block[at]);
	}
	return EDID_OK;
}

bool
edid_lists_mode(const struct edid_info *info, unsigned width, unsigned height,
    unsigned refresh_hz)
{
	for (unsigned i = 0; i < info->mode_count; i++) {
		const struct edid_mode *mode = &info->modes[i];
		if (mode->width == width && mode->height == height &&
		    mode->refresh_hz == refresh_hz && !mode->interlaced)
			return true;
	}
	return false;
}
