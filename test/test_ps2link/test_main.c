/*
 * test_ps2link — PS/2 keyboard presence by Echo, and its lock lights
 * (lib/input/ps2link.c).
 */
#include <unity.h>

#include "hidkbd.h"
#include "ps2link.h"

static struct ps2link link;
static uint32_t now;
/*
 * The keyboard on the other end of the light commands, for the tests
 * that are about something else: it acknowledges them at once. Off: it
 * says nothing, and `sent` is the only trace.
 */
static bool acks_lights;
static uint8_t sent[32];
static unsigned sent_count;

void
setUp(void)
{
	now = 5000;
	ps2link_init(&link, now);
	acks_lights = true;
	sent_count = 0;
}

void
tearDown(void)
{
}

/*
 * Tick at `now`; did it ask for an Echo? The event goes to *event.
 * Anything else it sends is a light command: logged in `sent` and, with
 * acks_lights, acknowledged.
 */
static bool
tick(enum ps2link_event *event)
{
	bool send;
	uint8_t byte;

	*event = ps2link_tick(&link, now, &send, &byte);
	if (!send)
		return false;
	if (byte == PS2LINK_ECHO && link.exchange == PS2LINK_ECHO_OUT)
		return true;
	if (sent_count < sizeof(sent))
		sent[sent_count++] = byte;
	if (acks_lights)
		TEST_ASSERT_EQUAL(PS2LINK_NOTHING,
		    ps2link_byte(&link, PS2LINK_ACK, now));
	return false;
}

/* Let time pass until an Echo is asked for; fails after 10 s. */
static void
run_until_echo(void)
{
	enum ps2link_event event;

	for (int i = 0; i < 10000; i++) {
		now++;
		if (tick(&event))
			return;
		TEST_ASSERT_EQUAL(PS2LINK_NOTHING, event);
	}
	TEST_FAIL_MESSAGE("no Echo asked for in 10 s");
}

/* An Echo goes out and is answered 3 ms later. */
static enum ps2link_event
echo_answered(void)
{
	run_until_echo();
	now += 3;
	return ps2link_byte(&link, PS2LINK_ECHO, now);
}

/* An Echo goes out and nothing comes back; the event at the deadline. */
static enum ps2link_event
echo_missed(void)
{
	enum ps2link_event event;

	run_until_echo();
	now += PS2LINK_REPLY_MS;
	TEST_ASSERT_FALSE(tick(&event));
	return event;
}

static void
test_waits_a_second_before_first_echo(void)
{
	enum ps2link_event event;

	now += PS2LINK_ECHO_MS - 1;
	TEST_ASSERT_FALSE(tick(&event));
	now += 1;
	TEST_ASSERT_TRUE(tick(&event));
	/* One Echo at a time. */
	now += 1;
	TEST_ASSERT_FALSE(tick(&event));
}

static void
test_echo_answer_attaches_once(void)
{
	TEST_ASSERT_EQUAL(PS2LINK_ATTACHED, echo_answered());
	TEST_ASSERT_EQUAL(PS2LINK_NOTHING, echo_answered());
	TEST_ASSERT_TRUE(link.present);
}

static void
test_first_key_attaches(void)
{
	TEST_ASSERT_EQUAL(PS2LINK_ATTACHED, ps2link_byte(&link, 0x1c, now));
	TEST_ASSERT_EQUAL(PS2LINK_NOTHING, ps2link_byte(&link, 0xf0, now));
}

static void
test_typing_holds_the_echo_off(void)
{
	enum ps2link_event event;

	(void)ps2link_byte(&link, 0x1c, now);
	for (int i = 0; i < 50; i++) {
		now += 100;	/* typematic: about ten a second */
		TEST_ASSERT_FALSE(tick(&event));
		(void)ps2link_byte(&link, 0x1c, now);
	}
}

static void
test_two_misses_remove(void)
{
	TEST_ASSERT_EQUAL(PS2LINK_ATTACHED, echo_answered());
	TEST_ASSERT_EQUAL(PS2LINK_NOTHING, echo_missed());

	/* The second try comes sooner than a routine Echo. */
	uint32_t missed_at = now;
	run_until_echo();
	TEST_ASSERT_EQUAL_UINT32(PS2LINK_RETRY_MS, now - missed_at);
	now += PS2LINK_REPLY_MS;
	enum ps2link_event event;
	TEST_ASSERT_FALSE(tick(&event));
	TEST_ASSERT_EQUAL(PS2LINK_REMOVED, event);
	TEST_ASSERT_FALSE(link.present);
}

static void
test_one_miss_is_forgiven(void)
{
	TEST_ASSERT_EQUAL(PS2LINK_ATTACHED, echo_answered());
	TEST_ASSERT_EQUAL(PS2LINK_NOTHING, echo_missed());
	TEST_ASSERT_EQUAL(PS2LINK_NOTHING, echo_answered());
	TEST_ASSERT_EQUAL(PS2LINK_NOTHING, echo_missed());
	TEST_ASSERT_TRUE(link.present);
}

static void
test_a_late_answer_still_counts_as_alive(void)
{
	TEST_ASSERT_EQUAL(PS2LINK_ATTACHED, echo_answered());
	TEST_ASSERT_EQUAL(PS2LINK_NOTHING, echo_missed());
	now += 5;
	TEST_ASSERT_EQUAL(PS2LINK_NOTHING,
	    ps2link_byte(&link, PS2LINK_ECHO, now));
	TEST_ASSERT_EQUAL_UINT8(0, link.misses);
}

static void
test_keyboard_that_never_answers_is_never_removed(void)
{
	acks_lights = false;
	TEST_ASSERT_EQUAL(PS2LINK_ATTACHED, ps2link_byte(&link, 0x1c, now));
	for (int i = 0; i < 10; i++)
		TEST_ASSERT_EQUAL(PS2LINK_NOTHING, echo_missed());
	TEST_ASSERT_TRUE(link.present);
}

static void
test_empty_socket_is_asked_slowly_and_quietly(void)
{
	for (int i = 0; i < 5; i++) {
		uint32_t before = now;
		TEST_ASSERT_EQUAL(PS2LINK_NOTHING, echo_missed());
		TEST_ASSERT_EQUAL_UINT32(PS2LINK_ECHO_MS + PS2LINK_REPLY_MS,
		    now - before);
	}
	TEST_ASSERT_FALSE(link.present);
}

static void
test_replug_after_removal(void)
{
	TEST_ASSERT_EQUAL(PS2LINK_ATTACHED, echo_answered());
	TEST_ASSERT_EQUAL(PS2LINK_NOTHING, echo_missed());
	TEST_ASSERT_EQUAL(PS2LINK_REMOVED, echo_missed());
	TEST_ASSERT_EQUAL(PS2LINK_ATTACHED,
	    ps2link_byte(&link, PS2LINK_SELF_TEST_OK, now));
	/* The new one has to prove it answers before it can be removed. */
	TEST_ASSERT_EQUAL(PS2LINK_NOTHING, echo_missed());
	TEST_ASSERT_EQUAL(PS2LINK_NOTHING, echo_missed());
	TEST_ASSERT_TRUE(link.present);
}

static void
test_self_test_while_present_is_a_swap(void)
{
	TEST_ASSERT_EQUAL(PS2LINK_ATTACHED, echo_answered());
	TEST_ASSERT_EQUAL(PS2LINK_ATTACHED,
	    ps2link_byte(&link, PS2LINK_SELF_TEST_OK, now));
	TEST_ASSERT_TRUE(link.present);
}

static void
test_unasked_echo_byte_proves_no_answering(void)
{
	TEST_ASSERT_EQUAL(PS2LINK_ATTACHED,
	    ps2link_byte(&link, PS2LINK_ECHO, now));
	TEST_ASSERT_FALSE(link.answers);
}

static void
test_clock_wrap(void)
{
	now = UINT32_MAX - 300;
	ps2link_init(&link, now);
	TEST_ASSERT_EQUAL(PS2LINK_ATTACHED, echo_answered());
	TEST_ASSERT_EQUAL(PS2LINK_NOTHING, echo_missed());
	TEST_ASSERT_EQUAL(PS2LINK_REMOVED, echo_missed());
}

/* --- lock lights ------------------------------------------------------ */

/* Tick once; the byte it sends, or -1. No auto-acknowledge. */
static int
tick_sends(void)
{
	bool send;
	uint8_t byte;

	TEST_ASSERT_EQUAL(PS2LINK_NOTHING,
	    ps2link_tick(&link, now, &send, &byte));
	return send ? byte : -1;
}

static void
test_lights_sent_to_a_keyboard_found_by_typing(void)
{
	ps2link_set_leds(&link, HIDKBD_LED_NUM);
	TEST_ASSERT_EQUAL(-1, tick_sends());	/* nobody there yet */
	(void)ps2link_byte(&link, 0x1c, now);

	TEST_ASSERT_EQUAL(PS2LINK_SET_LEDS, tick_sends());
	TEST_ASSERT_EQUAL(-1, tick_sends());	/* waiting for FA */
	(void)ps2link_byte(&link, PS2LINK_ACK, ++now);
	TEST_ASSERT_EQUAL(PS2LINK_LED_NUM, tick_sends());
	(void)ps2link_byte(&link, PS2LINK_ACK, ++now);
	TEST_ASSERT_EQUAL_HEX8(PS2LINK_LED_NUM, link.leds_shown);
	TEST_ASSERT_EQUAL(-1, tick_sends());	/* and that's that */
}

static void
test_hid_bits_become_ps2_bits(void)
{
	ps2link_set_leds(&link, HIDKBD_LED_CAPS);
	TEST_ASSERT_EQUAL_HEX8(PS2LINK_LED_CAPS, link.leds_wanted);
	ps2link_set_leds(&link, HIDKBD_LED_SCROLL | HIDKBD_LED_NUM);
	TEST_ASSERT_EQUAL_HEX8(PS2LINK_LED_SCROLL | PS2LINK_LED_NUM,
	    link.leds_wanted);
}

static void
test_power_up_keyboard_with_no_lights_wanted_gets_nothing(void)
{
	(void)ps2link_byte(&link, PS2LINK_SELF_TEST_OK, now);
	TEST_ASSERT_EQUAL(-1, tick_sends());
}

static void
test_power_up_keyboard_gets_the_lights_wanted(void)
{
	ps2link_set_leds(&link, HIDKBD_LED_NUM);
	(void)ps2link_byte(&link, PS2LINK_SELF_TEST_OK, now);
	TEST_ASSERT_EQUAL(PS2LINK_SET_LEDS, tick_sends());
}

static void
test_scan_code_ahead_of_the_ack_changes_nothing(void)
{
	ps2link_set_leds(&link, HIDKBD_LED_CAPS);
	(void)ps2link_byte(&link, 0x58, now);	/* Caps Lock, make */
	TEST_ASSERT_EQUAL(PS2LINK_SET_LEDS, tick_sends());
	(void)ps2link_byte(&link, 0xf0, ++now);	/* its break, first */
	(void)ps2link_byte(&link, 0x58, ++now);
	TEST_ASSERT_EQUAL(-1, tick_sends());
	(void)ps2link_byte(&link, PS2LINK_ACK, ++now);
	TEST_ASSERT_EQUAL(PS2LINK_LED_CAPS, tick_sends());
}

static void
test_resend_starts_the_exchange_over(void)
{
	ps2link_set_leds(&link, HIDKBD_LED_CAPS);
	(void)ps2link_byte(&link, 0x1c, now);
	TEST_ASSERT_EQUAL(PS2LINK_SET_LEDS, tick_sends());
	(void)ps2link_byte(&link, PS2LINK_ACK, ++now);
	TEST_ASSERT_EQUAL(PS2LINK_LED_CAPS, tick_sends());
	(void)ps2link_byte(&link, PS2LINK_RESEND, ++now);
	TEST_ASSERT_EQUAL(PS2LINK_SET_LEDS, tick_sends());
}

static void
test_three_tries_then_left_alone_until_the_wish_changes(void)
{
	acks_lights = false;
	ps2link_set_leds(&link, HIDKBD_LED_NUM);
	(void)ps2link_byte(&link, 0x1c, now);
	/* Ten seconds of a keyboard that eats commands. */
	for (int i = 0; i < 100; i++) {
		enum ps2link_event event;

		now += 100;
		(void)tick(&event);
		TEST_ASSERT_EQUAL(PS2LINK_NOTHING, event);
	}
	TEST_ASSERT_EQUAL_UINT(PS2LINK_LED_TRIES, sent_count);
	TEST_ASSERT_TRUE(link.present);

	ps2link_set_leds(&link, HIDKBD_LED_NUM | HIDKBD_LED_CAPS);
	TEST_ASSERT_EQUAL(PS2LINK_SET_LEDS, tick_sends());
}

static void
test_bits_are_fixed_when_the_exchange_begins(void)
{
	ps2link_set_leds(&link, HIDKBD_LED_CAPS);
	(void)ps2link_byte(&link, 0x1c, now);
	TEST_ASSERT_EQUAL(PS2LINK_SET_LEDS, tick_sends());
	ps2link_set_leds(&link, 0);		/* Caps Lock again, quickly */
	(void)ps2link_byte(&link, PS2LINK_ACK, ++now);
	TEST_ASSERT_EQUAL(PS2LINK_LED_CAPS, tick_sends());
	(void)ps2link_byte(&link, PS2LINK_ACK, ++now);
	/* ... and then the exchange for what is wanted now. */
	TEST_ASSERT_EQUAL(PS2LINK_SET_LEDS, tick_sends());
	(void)ps2link_byte(&link, PS2LINK_ACK, ++now);
	TEST_ASSERT_EQUAL(0, tick_sends());
}

static void
test_unsent_is_asked_again_and_costs_no_try(void)
{
	ps2link_set_leds(&link, HIDKBD_LED_CAPS);
	(void)ps2link_byte(&link, 0x1c, now);
	for (int i = 0; i < 10; i++) {
		TEST_ASSERT_EQUAL(PS2LINK_SET_LEDS, tick_sends());
		ps2link_unsent(&link);
	}
	TEST_ASSERT_EQUAL(PS2LINK_SET_LEDS, tick_sends());
	(void)ps2link_byte(&link, PS2LINK_ACK, ++now);
	TEST_ASSERT_EQUAL(PS2LINK_LED_CAPS, tick_sends());
	ps2link_unsent(&link);
	TEST_ASSERT_EQUAL(PS2LINK_LED_CAPS, tick_sends());
}

static void
test_unplug_during_lights_is_still_noticed(void)
{
	enum ps2link_event event = PS2LINK_NOTHING;

	TEST_ASSERT_EQUAL(PS2LINK_ATTACHED, echo_answered());
	acks_lights = false;
	ps2link_set_leds(&link, HIDKBD_LED_CAPS);
	for (int i = 0; i < 1000 && event != PS2LINK_REMOVED; i++) {
		now++;
		(void)tick(&event);
	}
	TEST_ASSERT_EQUAL(PS2LINK_REMOVED, event);
}

int
main(void)
{
	UNITY_BEGIN();
	RUN_TEST(test_waits_a_second_before_first_echo);
	RUN_TEST(test_echo_answer_attaches_once);
	RUN_TEST(test_first_key_attaches);
	RUN_TEST(test_typing_holds_the_echo_off);
	RUN_TEST(test_two_misses_remove);
	RUN_TEST(test_one_miss_is_forgiven);
	RUN_TEST(test_a_late_answer_still_counts_as_alive);
	RUN_TEST(test_keyboard_that_never_answers_is_never_removed);
	RUN_TEST(test_empty_socket_is_asked_slowly_and_quietly);
	RUN_TEST(test_replug_after_removal);
	RUN_TEST(test_self_test_while_present_is_a_swap);
	RUN_TEST(test_unasked_echo_byte_proves_no_answering);
	RUN_TEST(test_clock_wrap);
	RUN_TEST(test_lights_sent_to_a_keyboard_found_by_typing);
	RUN_TEST(test_hid_bits_become_ps2_bits);
	RUN_TEST(test_power_up_keyboard_with_no_lights_wanted_gets_nothing);
	RUN_TEST(test_power_up_keyboard_gets_the_lights_wanted);
	RUN_TEST(test_scan_code_ahead_of_the_ack_changes_nothing);
	RUN_TEST(test_resend_starts_the_exchange_over);
	RUN_TEST(test_three_tries_then_left_alone_until_the_wish_changes);
	RUN_TEST(test_bits_are_fixed_when_the_exchange_begins);
	RUN_TEST(test_unsent_is_asked_again_and_costs_no_try);
	RUN_TEST(test_unplug_during_lights_is_still_noticed);
	return UNITY_END();
}
