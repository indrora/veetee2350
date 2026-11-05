/*
 * test_ps2kbd — PS/2 set 2 bytes to HID boot reports (lib/input/ps2kbd.c).
 */
#include <string.h>

#include <unity.h>

#include "ps2kbd.h"

static struct ps2kbd kbd;
static uint8_t report[PS2KBD_REPORT];
static unsigned reports;

void
setUp(void)
{
	ps2kbd_init(&kbd);
	memset(report, 0, sizeof(report));
	reports = 0;
}

void
tearDown(void)
{
}

/* Feed bytes; count the reports, keep the last. */
static void
feed(const uint8_t *bytes, size_t len)
{
	for (size_t i = 0; i < len; i++)
		reports += ps2kbd_byte(&kbd, bytes[i], report);
}

#define FEED(...) do {							\
	static const uint8_t bytes_[] = {__VA_ARGS__};			\
	feed(bytes_, sizeof(bytes_));					\
} while (0)

static void
test_letter_press_and_release(void)
{
	FEED(0x1c);			/* A */
	TEST_ASSERT_EQUAL_UINT(1, reports);
	TEST_ASSERT_EQUAL_HEX8(0x04, report[2]);
	FEED(0xf0, 0x1c);
	TEST_ASSERT_EQUAL_UINT(2, reports);
	TEST_ASSERT_EQUAL_HEX8(0x00, report[2]);
}

static void
test_shift_is_a_modifier(void)
{
	FEED(0x12, 0x1c);		/* left Shift, A */
	TEST_ASSERT_EQUAL_HEX8(0x02, report[0]);
	TEST_ASSERT_EQUAL_HEX8(0x04, report[2]);
	FEED(0xf0, 0x12);
	TEST_ASSERT_EQUAL_HEX8(0x00, report[0]);
	TEST_ASSERT_EQUAL_HEX8(0x04, report[2]);	/* A still down */
}

static void
test_typematic_repeat_makes_no_report(void)
{
	FEED(0x1c, 0x1c, 0x1c);
	TEST_ASSERT_EQUAL_UINT(1, reports);
}

static void
test_extended_arrow_and_right_ctrl(void)
{
	FEED(0xe0, 0x75);		/* Up */
	TEST_ASSERT_EQUAL_HEX8(0x52, report[2]);
	FEED(0xe0, 0x14);		/* right Ctrl */
	TEST_ASSERT_EQUAL_HEX8(0x10, report[0]);
	FEED(0xe0, 0xf0, 0x75, 0xe0, 0xf0, 0x14);
	TEST_ASSERT_EQUAL_HEX8(0x00, report[0]);
	TEST_ASSERT_EQUAL_HEX8(0x00, report[2]);
}

/* Print Screen: E0 12 E0 7C ... E0 F0 7C E0 F0 12. No Shift. */
static void
test_fake_shift_ignored(void)
{
	FEED(0xe0, 0x12, 0xe0, 0x7c);
	TEST_ASSERT_EQUAL_HEX8(0x00, report[0]);
	TEST_ASSERT_EQUAL_HEX8(0x46, report[2]);
	FEED(0xe0, 0xf0, 0x7c, 0xe0, 0xf0, 0x12);
	TEST_ASSERT_EQUAL_HEX8(0x00, report[0]);
	TEST_ASSERT_EQUAL_HEX8(0x00, report[2]);
}

/* Pause: pressed on E1, released by the end of its 8 bytes. */
static void
test_pause_press_then_release(void)
{
	FEED(0xe1);
	TEST_ASSERT_EQUAL_HEX8(0x48, report[2]);
	FEED(0x14, 0x77, 0xe1, 0xf0, 0x14, 0xf0, 0x77);
	TEST_ASSERT_EQUAL_UINT(2, reports);
	TEST_ASSERT_EQUAL_HEX8(0x00, report[2]);
	TEST_ASSERT_EQUAL_HEX8(0x00, report[0]);	/* no Ctrl from 14 */
}

static void
test_f7_above_0x7f(void)
{
	FEED(0x83);
	TEST_ASSERT_EQUAL_HEX8(0x40, report[2]);
}

static void
test_status_bytes_ignored(void)
{
	FEED(0xaa, 0xfa, 0xee, 0x00);
	TEST_ASSERT_EQUAL_UINT(0, reports);
	/* An overrun mid-sequence drops the half-read prefix. */
	FEED(0xf0, 0x00, 0x1c);
	TEST_ASSERT_EQUAL_HEX8(0x04, report[2]);	/* a press, not a release */
}

/* Releasing an earlier key keeps the rest in order, oldest first. */
static void
test_rollover_order(void)
{
	FEED(0x1c, 0x32, 0x21);		/* A B C */
	FEED(0xf0, 0x32);		/* let go of B */
	TEST_ASSERT_EQUAL_HEX8(0x04, report[2]);
	TEST_ASSERT_EQUAL_HEX8(0x06, report[3]);
	TEST_ASSERT_EQUAL_HEX8(0x00, report[4]);
}

static void
test_seventh_key_dropped(void)
{
	FEED(0x1c, 0x32, 0x21, 0x23, 0x24, 0x2b);	/* A B C D E F */
	unsigned before = reports;
	FEED(0x34);					/* G */
	TEST_ASSERT_EQUAL_UINT(before, reports);
	FEED(0xf0, 0x34);				/* its release: nothing */
	TEST_ASSERT_EQUAL_UINT(before, reports);
}

/* Spot checks against Microsoft's scan code spec, appendix C. */
static void
test_table_spot_checks(void)
{
	TEST_ASSERT_EQUAL_HEX8(0x29, ps2kbd_usage(0x76, false));	/* Esc */
	TEST_ASSERT_EQUAL_HEX8(0x2a, ps2kbd_usage(0x66, false));	/* BkSp */
	TEST_ASSERT_EQUAL_HEX8(0x28, ps2kbd_usage(0x5a, false));	/* Enter */
	TEST_ASSERT_EQUAL_HEX8(0x58, ps2kbd_usage(0x5a, true));	/* KP Enter */
	TEST_ASSERT_EQUAL_HEX8(0x3a, ps2kbd_usage(0x05, false));	/* F1 */
	TEST_ASSERT_EQUAL_HEX8(0x45, ps2kbd_usage(0x07, false));	/* F12 */
	TEST_ASSERT_EQUAL_HEX8(0x1d, ps2kbd_usage(0x1a, false));	/* Z */
	TEST_ASSERT_EQUAL_HEX8(0x27, ps2kbd_usage(0x45, false));	/* 0 */
	TEST_ASSERT_EQUAL_HEX8(0x00, ps2kbd_usage(0x12, true));	/* fake */
}

int
main(void)
{
	UNITY_BEGIN();
	RUN_TEST(test_letter_press_and_release);
	RUN_TEST(test_shift_is_a_modifier);
	RUN_TEST(test_typematic_repeat_makes_no_report);
	RUN_TEST(test_extended_arrow_and_right_ctrl);
	RUN_TEST(test_fake_shift_ignored);
	RUN_TEST(test_pause_press_then_release);
	RUN_TEST(test_f7_above_0x7f);
	RUN_TEST(test_status_bytes_ignored);
	RUN_TEST(test_rollover_order);
	RUN_TEST(test_seventh_key_dropped);
	RUN_TEST(test_table_spot_checks);
	return UNITY_END();
}
