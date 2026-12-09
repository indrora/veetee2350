/*
 * test_ps2link — PS/2 keyboard presence by Echo (lib/input/ps2link.c).
 */
#include <unity.h>

#include "ps2link.h"

static struct ps2link link;
static uint32_t now;

void
setUp(void)
{
	now = 5000;
	ps2link_init(&link, now);
}

void
tearDown(void)
{
}

/* Tick at `now`; did it ask for an Echo? The event goes to *event. */
static bool
tick(enum ps2link_event *event)
{
	bool send_echo;

	*event = ps2link_tick(&link, now, &send_echo);
	return send_echo;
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
	return UNITY_END();
}
