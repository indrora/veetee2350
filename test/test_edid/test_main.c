/*
 * EDID parser against blocks built here field by field (so each test
 * says which bytes it is about) and against one real monitor's ROM, as
 * read off the bench over DDC.
 */
#include <string.h>

#include <unity.h>

#include "edid.h"

static uint8_t block[EDID_BLOCK_SIZE];
static struct edid_info info;

/* 1920x1080 @ 60, the CTA-861 timing as every 1080p monitor ships it. */
static const uint8_t dtd_1080p60[18] = {
	0x02, 0x3a,		/* 148.50 MHz */
	0x80, 0x18, 0x71,	/* 1920 active, 280 blank */
	0x38, 0x2d, 0x40,	/* 1080 active, 45 blank */
	0x58, 0x2c,		/* h front 88, sync 44 */
	0x45, 0x00,		/* v front 4, sync 5 */
	0x00, 0x00, 0x00, 0x00, 0x00,
	0x1e,			/* digital separate sync, +v +h */
};

/* Make the block's bytes sum to zero. */
static void
seal(void)
{
	uint8_t sum = 0;

	for (size_t i = 0; i < EDID_BLOCK_SIZE - 1; i++)
		sum = (uint8_t)(sum + block[i]);
	block[EDID_BLOCK_SIZE - 1] = (uint8_t)(0u - sum);
}

/* A display descriptor (not a timing) with `tag`, into slot 0-3. */
static uint8_t *
descriptor(unsigned slot, uint8_t tag)
{
	uint8_t *d = &block[54 + slot * 18];

	memset(d, 0, 18);
	d[3] = tag;
	return d;
}

/* A minimal valid 1.3 base block: maker "ABC", nothing listed. */
static void
base_block(void)
{
	static const uint8_t header[8] = {
		0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00,
	};

	memset(block, 0, sizeof(block));
	memcpy(block, header, sizeof(header));
	block[8] = 0x04;	/* 00001 00010 00011: A B C */
	block[9] = 0x43;
	block[10] = 0x34;	/* product 0x1234 */
	block[11] = 0x12;
	block[12] = 0x78;	/* serial 0x12345678 */
	block[13] = 0x56;
	block[14] = 0x34;
	block[15] = 0x12;
	block[17] = 30;		/* 2020 */
	block[18] = 1;
	block[19] = 3;
	block[20] = 0x80;	/* digital */
	block[21] = 53;
	block[22] = 30;
	memset(&block[38], 0x01, 16);	/* no standard timings */
	for (unsigned slot = 0; slot < 4; slot++)
		descriptor(slot, 0x10);	/* dummy descriptors */
	seal();
}

/* An empty CTA-861 extension: no data blocks, no timings. */
static void
cta_block(void)
{
	memset(block, 0, sizeof(block));
	block[0] = 0x02;
	block[1] = 0x03;
	block[2] = 0x04;
	seal();
}

void
setUp(void)
{
	base_block();
	memset(&info, 0xa5, sizeof(info));
}

void
tearDown(void)
{
}

static void
test_identity(void)
{
	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_base(block, &info));
	TEST_ASSERT_EQUAL_STRING("ABC", info.vendor);
	TEST_ASSERT_EQUAL_HEX16(0x1234, info.product);
	TEST_ASSERT_EQUAL_HEX32(0x12345678, info.serial);
	TEST_ASSERT_EQUAL(2020, info.year);
	TEST_ASSERT_EQUAL(1, info.version);
	TEST_ASSERT_EQUAL(3, info.revision);
	TEST_ASSERT_TRUE(info.digital);
	TEST_ASSERT_EQUAL(53, info.width_cm);
	TEST_ASSERT_EQUAL(30, info.height_cm);
	TEST_ASSERT_EQUAL_STRING("", info.name);
	TEST_ASSERT_EQUAL(0, info.mode_count);
	TEST_ASSERT_EQUAL(0, info.detailed_count);
	TEST_ASSERT_FALSE(info.has_range);
	TEST_ASSERT_FALSE(info.truncated);
}

static void
test_bad_header_and_checksum(void)
{
	block[1] = 0x00;
	seal();
	TEST_ASSERT_EQUAL(EDID_BAD_HEADER, edid_parse_base(block, &info));
	TEST_ASSERT_EQUAL(0, info.vendor[0]);	/* zeroed, not half-read */

	base_block();
	block[21] ^= 0x01;
	TEST_ASSERT_FALSE(edid_block_ok(block));
	TEST_ASSERT_EQUAL(EDID_BAD_CHECKSUM, edid_parse_base(block, &info));
	TEST_ASSERT_EQUAL(0, info.width_cm);
}

static void
test_detailed_timing(void)
{
	memcpy(&block[54], dtd_1080p60, sizeof(dtd_1080p60));
	seal();
	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_base(block, &info));
	TEST_ASSERT_EQUAL(1, info.detailed_count);

	const struct edid_timing *timing = &info.detailed[0];
	TEST_ASSERT_EQUAL(148500, timing->pixel_khz);
	TEST_ASSERT_EQUAL(1920, timing->h_active);
	TEST_ASSERT_EQUAL(88, timing->h_front);
	TEST_ASSERT_EQUAL(44, timing->h_sync);
	TEST_ASSERT_EQUAL(148, timing->h_back);
	TEST_ASSERT_EQUAL(1080, timing->v_active);
	TEST_ASSERT_EQUAL(4, timing->v_front);
	TEST_ASSERT_EQUAL(5, timing->v_sync);
	TEST_ASSERT_EQUAL(36, timing->v_back);
	TEST_ASSERT_TRUE(timing->h_sync_positive);
	TEST_ASSERT_TRUE(timing->v_sync_positive);
	TEST_ASSERT_FALSE(timing->interlaced);
	TEST_ASSERT_EQUAL(60, edid_timing_refresh(timing));

	TEST_ASSERT_EQUAL(1, info.mode_count);
	TEST_ASSERT_EQUAL(EDID_FROM_DETAILED, info.modes[0].source);
	TEST_ASSERT_TRUE(edid_lists_mode(&info, 1920, 1080, 60));
	TEST_ASSERT_FALSE(edid_lists_mode(&info, 1920, 1080, 50));
}

/* Front porch + sync wider than the blanking: dropped, no wrap-around. */
static void
test_broken_detailed_timing(void)
{
	memcpy(&block[54], dtd_1080p60, sizeof(dtd_1080p60));
	block[54 + 3] = 0x10;	/* h blank 16 < 88 + 44 */
	block[54 + 4] = 0x70;
	seal();
	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_base(block, &info));
	TEST_ASSERT_EQUAL(0, info.detailed_count);
	TEST_ASSERT_EQUAL(0, info.mode_count);
}

static void
test_name_and_range(void)
{
	uint8_t *name = descriptor(1, 0xfc);
	memcpy(&name[5], "VT\x01Mon\n      ", 13);
	uint8_t *range = descriptor(2, 0xfd);
	range[5] = 50;
	range[6] = 75;
	range[7] = 30;
	range[8] = 83;
	range[9] = 17;		/* 170 MHz */
	seal();
	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_base(block, &info));
	/* The control character is not let through to a terminal. */
	TEST_ASSERT_EQUAL_STRING("VT?Mon", info.name);
	TEST_ASSERT_TRUE(info.has_range);
	TEST_ASSERT_EQUAL(50, info.min_v_hz);
	TEST_ASSERT_EQUAL(75, info.max_v_hz);
	TEST_ASSERT_EQUAL(30, info.min_h_khz);
	TEST_ASSERT_EQUAL(83, info.max_h_khz);
	TEST_ASSERT_EQUAL(170, info.max_pixel_mhz);

	/* Thirteen characters and no line feed: all of it, and no more. */
	memcpy(&name[5], "ABCDEFGHIJKLM", 13);
	seal();
	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_base(block, &info));
	TEST_ASSERT_EQUAL_STRING("ABCDEFGHIJKLM", info.name);
}

static void
test_established_and_standard(void)
{
	block[35] = 0x21;	/* 640x480 @ 60, 800x600 @ 60 */
	block[36] = 0x08;	/* 1024x768 @ 60 */
	block[38] = 0x81;	/* (129 + 31) * 8 = 1280, */
	block[39] = 0xc0;	/* 16:9, 60 Hz: 1280x720 */
	block[40] = 0x81;
	block[41] = 0x80;	/* 5:4: 1280x1024 @ 60 */
	block[42] = 0x31;	/* (49 + 31) * 8 = 640, */
	block[43] = 0x40;	/* 4:3: 640x480 @ 60, a duplicate */
	block[44] = 0xa9;	/* (169 + 31) * 8 = 1600, */
	block[45] = 0x0f;	/* 16:10, 75 Hz: 1600x1000 */
	seal();
	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_base(block, &info));
	TEST_ASSERT_EQUAL(6, info.mode_count);
	TEST_ASSERT_TRUE(edid_lists_mode(&info, 640, 480, 60));
	TEST_ASSERT_TRUE(edid_lists_mode(&info, 800, 600, 60));
	TEST_ASSERT_TRUE(edid_lists_mode(&info, 1024, 768, 60));
	TEST_ASSERT_TRUE(edid_lists_mode(&info, 1280, 720, 60));
	TEST_ASSERT_TRUE(edid_lists_mode(&info, 1280, 1024, 60));
	TEST_ASSERT_TRUE(edid_lists_mode(&info, 1600, 1000, 75));
	TEST_ASSERT_FALSE(edid_lists_mode(&info, 640, 480, 72));
	TEST_ASSERT_EQUAL(EDID_FROM_ESTABLISHED, info.modes[0].source);
}

static void
test_cta_extension(void)
{
	block[126] = 1;
	seal();
	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_base(block, &info));
	TEST_ASSERT_EQUAL(1, info.extensions);

	cta_block();
	unsigned at = 4;
	block[at++] = 2 << 5 | 5;	/* video block, five codes */
	block[at++] = 0x90;		/* VIC 16, native: 1080p60 */
	block[at++] = 4;		/* 720p60 */
	block[at++] = 62;		/* 720p30 */
	block[at++] = 5;		/* 1080i60 */
	block[at++] = 97;		/* 2160p60: not in our table */
	block[at++] = 3 << 5 | 7;	/* vendor block: HDMI */
	block[at++] = 0x03;
	block[at++] = 0x0c;
	block[at++] = 0x00;
	block[at++] = 0x10;		/* physical address 1.0.0.0 */
	block[at++] = 0x00;
	block[at++] = 0x00;
	block[at++] = 45;		/* 225 MHz */
	block[2] = (uint8_t)at;
	memcpy(&block[at], dtd_1080p60, sizeof(dtd_1080p60));
	seal();

	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_extension(block, &info));
	TEST_ASSERT_TRUE(info.hdmi);
	TEST_ASSERT_EQUAL(225, info.max_tmds_mhz);
	TEST_ASSERT_TRUE(edid_lists_mode(&info, 1920, 1080, 60));
	TEST_ASSERT_TRUE(edid_lists_mode(&info, 1280, 720, 60));
	TEST_ASSERT_TRUE(edid_lists_mode(&info, 1280, 720, 30));
	/* 1080i60 is listed, but never as a progressive mode. */
	TEST_ASSERT_EQUAL(4, info.mode_count);
	TEST_ASSERT_TRUE(info.modes[3].interlaced);
	/* The timing after the data blocks: found, and not a new mode. */
	TEST_ASSERT_EQUAL(1, info.detailed_count);
	TEST_ASSERT_EQUAL(148500, info.detailed[0].pixel_khz);
}

static void
test_extension_refused(void)
{
	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_base(block, &info));
	struct edid_info before = info;

	cta_block();
	block[0] = 0x70;	/* DisplayID: not ours */
	seal();
	TEST_ASSERT_EQUAL(EDID_UNKNOWN_BLOCK,
	    edid_parse_extension(block, &info));
	cta_block();
	block[5] ^= 0xff;
	TEST_ASSERT_EQUAL(EDID_BAD_CHECKSUM,
	    edid_parse_extension(block, &info));
	TEST_ASSERT_EQUAL_MEMORY(&before, &info, sizeof(info));
}

/*
 * A hostile extension: every length says "more than there is". Nothing
 * may be read past the block; run under a sanitizer this is the test
 * that would say so, and without one it at least must not hang or list
 * garbage as HDMI.
 */
static void
test_extension_lies_about_lengths(void)
{
	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_base(block, &info));

	cta_block();
	block[2] = 0xff;		/* timings start past the block */
	memset(&block[4], 0x5f, 123);	/* video blocks, length 31, of 0x5f */
	block[126] = 3 << 5 | 31;	/* vendor block running off the end */
	seal();
	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_extension(block, &info));
	TEST_ASSERT_FALSE(info.hdmi);
	TEST_ASSERT_EQUAL(0, info.detailed_count);

	cta_block();
	block[2] = 0x02;		/* timings "start" inside the header */
	seal();
	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_extension(block, &info));
	TEST_ASSERT_EQUAL(0, info.detailed_count);
}

/* More timings than the list holds: the list stops and says so. */
static void
test_lists_overflow(void)
{
	for (unsigned slot = 0; slot < 4; slot++)
		memcpy(&block[54 + slot * 18], dtd_1080p60, 18);
	seal();
	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_base(block, &info));
	TEST_ASSERT_EQUAL(4, info.detailed_count);
	TEST_ASSERT_FALSE(info.truncated);

	cta_block();
	for (unsigned i = 0; i < 6; i++)
		memcpy(&block[4 + i * 18], dtd_1080p60, 18);
	seal();
	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_extension(block, &info));
	TEST_ASSERT_EQUAL(EDID_MAX_DETAILED, info.detailed_count);
	TEST_ASSERT_TRUE(info.truncated);
	TEST_ASSERT_EQUAL(1, info.mode_count);
}

/*
 * A real one: the "HD TO USB" HDMI capture dongle on the bench, both
 * blocks as read over DDC by the RP2350 Pi Console (devlog 037). It
 * claims to be a 1080p monitor that also takes 2560x1440, and it marks
 * its six unused standard timings 01 00 where the standard says 01 01.
 */
static const uint8_t real_base[EDID_BLOCK_SIZE] = {
	0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x21, 0x57, 0x30, 0x21,
	0x34, 0xb4, 0x34, 0x01, 0x34, 0x21, 0x01, 0x03, 0x80, 0x46, 0x27, 0x78,
	0x02, 0x28, 0x95, 0xa7, 0x55, 0x4e, 0xa3, 0x26, 0x0f, 0x50, 0x54, 0x21,
	0x08, 0x00, 0xd1, 0xc0, 0x81, 0xc0, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00,
	0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x02, 0x3a, 0x80, 0x18, 0x71, 0x38,
	0x2d, 0x40, 0x58, 0x2c, 0x45, 0x00, 0xc4, 0x8e, 0x21, 0x00, 0x00, 0x1e,
	0x00, 0x00, 0x00, 0xfd, 0x00, 0x18, 0x55, 0x1e, 0x64, 0x1e, 0x00, 0x0a,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x00, 0x00, 0x00, 0xfc, 0x00, 0x48,
	0x44, 0x20, 0x54, 0x4f, 0x20, 0x55, 0x53, 0x42, 0x0a, 0x20, 0x20, 0x20,
	0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0xf4,
};

static const uint8_t real_cta[EDID_BLOCK_SIZE] = {
	0x02, 0x03, 0x30, 0x71, 0x4e, 0x10, 0x1f, 0x22, 0x21, 0x20, 0x04, 0x13,
	0x3e, 0x3d, 0x3c, 0x5f, 0x64, 0x05, 0x14, 0x23, 0x09, 0x07, 0x07, 0x83,
	0x01, 0x00, 0x00, 0x6e, 0x03, 0x0c, 0x00, 0x10, 0x00, 0x00, 0x3c, 0x20,
	0x00, 0x80, 0x01, 0x02, 0x03, 0x04, 0xe5, 0x0e, 0x61, 0x60, 0x66, 0x65,
	0x6a, 0x5e, 0x00, 0xa0, 0xa0, 0xa0, 0x29, 0x50, 0x30, 0x20, 0x25, 0x00,
	0xb0, 0x13, 0x32, 0x00, 0x00, 0x18, 0x19, 0x64, 0x00, 0x80, 0xa3, 0xa0,
	0x2c, 0x50, 0xb0, 0x10, 0x35, 0x10, 0xb0, 0x13, 0x32, 0x00, 0x00, 0x18,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xaf,
};

static void
test_real_monitor(void)
{
	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_base(real_base, &info));
	TEST_ASSERT_EQUAL_STRING("HJW", info.vendor);
	TEST_ASSERT_EQUAL_STRING("HD TO USB", info.name);
	TEST_ASSERT_EQUAL_HEX16(0x2130, info.product);
	TEST_ASSERT_EQUAL(3, info.revision);
	TEST_ASSERT_EQUAL(1, info.extensions);
	TEST_ASSERT_TRUE(info.has_range);
	TEST_ASSERT_EQUAL(24, info.min_v_hz);
	TEST_ASSERT_EQUAL(85, info.max_v_hz);
	TEST_ASSERT_EQUAL(300, info.max_pixel_mhz);
	/* Preferred: 1080p60. Then 640x480, 800x600, 1024x768 (bits)
	 * and 1280x720 (standard; 1920x1080 there is a duplicate). */
	TEST_ASSERT_EQUAL(1920, info.detailed[0].h_active);
	TEST_ASSERT_EQUAL(1080, info.detailed[0].v_active);
	TEST_ASSERT_EQUAL(5, info.mode_count);
	/* The 01 00 slots are not a 256x160 monitor. */
	TEST_ASSERT_FALSE(edid_lists_mode(&info, 256, 160, 60));

	TEST_ASSERT_EQUAL(EDID_OK, edid_parse_extension(real_cta, &info));
	TEST_ASSERT_TRUE(info.hdmi);
	TEST_ASSERT_EQUAL(300, info.max_tmds_mhz);
	TEST_ASSERT_EQUAL(3, info.detailed_count);
	TEST_ASSERT_EQUAL(241700, info.detailed[1].pixel_khz);
	TEST_ASSERT_EQUAL(2560, info.detailed[1].h_active);
	TEST_ASSERT_FALSE(info.detailed[1].h_sync_positive);
	TEST_ASSERT_EQUAL(50, edid_timing_refresh(&info.detailed[2]));
	/* 5 + 1080p50/30/25/24 + 720p50/30/25/24 + 1080i60/50 + 1440p60/50;
	 * VICs 95 and 100 (2160p) are outside our table. */
	TEST_ASSERT_EQUAL(17, info.mode_count);
	TEST_ASSERT_FALSE(info.truncated);
	/* Of the terminal's own modes: */
	TEST_ASSERT_TRUE(edid_lists_mode(&info, 640, 480, 60));
	TEST_ASSERT_TRUE(edid_lists_mode(&info, 1280, 720, 30));
	TEST_ASSERT_TRUE(edid_lists_mode(&info, 1280, 720, 24));
	TEST_ASSERT_FALSE(edid_lists_mode(&info, 640, 480, 72));
	TEST_ASSERT_FALSE(edid_lists_mode(&info, 720, 480, 60));
	TEST_ASSERT_FALSE(edid_lists_mode(&info, 1920, 1080, 60 + 1));
}

int
main(void)
{
	UNITY_BEGIN();
	RUN_TEST(test_identity);
	RUN_TEST(test_bad_header_and_checksum);
	RUN_TEST(test_detailed_timing);
	RUN_TEST(test_broken_detailed_timing);
	RUN_TEST(test_name_and_range);
	RUN_TEST(test_established_and_standard);
	RUN_TEST(test_cta_extension);
	RUN_TEST(test_extension_refused);
	RUN_TEST(test_extension_lies_about_lengths);
	RUN_TEST(test_lists_overflow);
	RUN_TEST(test_real_monitor);
	return UNITY_END();
}
