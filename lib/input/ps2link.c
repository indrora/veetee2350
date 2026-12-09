/*
 * ps2link.c — PS/2 keyboard presence by Echo, and its lock lights (see
 * ps2link.h).
 *
 * One exchange at a time: `exchange` says what is on the wire. A tick
 * with nothing out picks the next thing to say, lights before Echo.
 *
 * Times are milliseconds on a 32-bit counter that wraps; every
 * comparison is a difference, `now - then`, which is right across the
 * wrap as long as the two are less than 2^31 ms (24 days) apart.
 */
#include "ps2link.h"

#include "hidkbd.h"

void
ps2link_init(struct ps2link *link, uint32_t now_ms)
{
	*link = (struct ps2link){
		.quiet_since = now_ms,
		.leds_shown = PS2LINK_LEDS_UNKNOWN,
	};
}

void
ps2link_set_leds(struct ps2link *link, uint8_t hid_leds)
{
	uint8_t leds = 0;

	if (hid_leds & HIDKBD_LED_NUM)
		leds |= PS2LINK_LED_NUM;
	if (hid_leds & HIDKBD_LED_CAPS)
		leds |= PS2LINK_LED_CAPS;
	if (hid_leds & HIDKBD_LED_SCROLL)
		leds |= PS2LINK_LED_SCROLL;
	if (leds == link->leds_wanted)
		return;
	link->leds_wanted = leds;
	link->led_tries = 0;	/* a new wish gets its own tries */
}

/* A keyboard has just appeared; `lights_off`: it said so itself (AA). */
static enum ps2link_event
attach(struct ps2link *link, bool lights_off)
{
	link->present = true;
	link->leds_shown = lights_off ? 0 : PS2LINK_LEDS_UNKNOWN;
	link->led_tries = 0;
	return PS2LINK_ATTACHED;
}

enum ps2link_event
ps2link_byte(struct ps2link *link, uint8_t byte, uint32_t now_ms)
{
	link->misses = 0;
	link->quiet_since = now_ms;

	switch (link->exchange) {
	case PS2LINK_ECHO_OUT:
		/* The answer we asked for; EE unasked proves nothing. */
		if (byte == PS2LINK_ECHO)
			link->answers = true;
		/* Any byte is the proof of life the Echo was after. */
		link->exchange = PS2LINK_IDLE;
		break;
	case PS2LINK_LED_COMMAND_OUT:
		/*
		 * Only its own answers end a light exchange: a scan code
		 * the keyboard had ready can come ahead of the FA.
		 */
		if (byte == PS2LINK_ACK)
			link->exchange = PS2LINK_LED_BITS_DUE;
		else if (byte == PS2LINK_RESEND)
			link->exchange = PS2LINK_IDLE;	/* tick starts over */
		break;
	case PS2LINK_LED_BITS_OUT:
		if (byte == PS2LINK_ACK) {
			link->leds_shown = link->leds_out;
			link->exchange = PS2LINK_IDLE;
		} else if (byte == PS2LINK_RESEND) {
			link->exchange = PS2LINK_IDLE;
		}
		break;
	default:
		break;
	}

	if (byte == PS2LINK_SELF_TEST_OK) {
		/*
		 * Fresh from power-up: what the last one did is no guide,
		 * and whatever was on the wire went to nobody.
		 */
		link->answers = false;
		link->exchange = PS2LINK_IDLE;
		return attach(link, true);
	}
	if (!link->present)
		return attach(link, false);
	return PS2LINK_NOTHING;
}

/* A command went unanswered for PS2LINK_REPLY_MS. */
static enum ps2link_event
miss(struct ps2link *link, uint32_t now_ms)
{
	link->exchange = PS2LINK_IDLE;
	link->quiet_since = now_ms;
	if (link->misses < UINT8_MAX)
		link->misses++;
	if (link->present && link->answers &&
	    link->misses >= PS2LINK_MISSES) {
		link->present = false;
		link->answers = false;
		return PS2LINK_REMOVED;
	}
	return PS2LINK_NOTHING;
}

static void
say(struct ps2link *link, enum ps2link_exchange exchange, uint8_t command,
    uint32_t now_ms, bool *send, uint8_t *byte)
{
	link->exchange = (uint8_t)exchange;
	link->asked_at = now_ms;
	*send = true;
	*byte = command;
}

enum ps2link_event
ps2link_tick(struct ps2link *link, uint32_t now_ms, bool *send,
    uint8_t *byte)
{
	*send = false;

	switch (link->exchange) {
	case PS2LINK_ECHO_OUT:
	case PS2LINK_LED_COMMAND_OUT:
	case PS2LINK_LED_BITS_OUT:
		if (now_ms - link->asked_at < PS2LINK_REPLY_MS)
			return PS2LINK_NOTHING;
		return miss(link, now_ms);
	case PS2LINK_LED_BITS_DUE:
		/* At once: the keyboard isn't scanning until it has them. */
		say(link, PS2LINK_LED_BITS_OUT, link->leds_out, now_ms, send,
		    byte);
		return PS2LINK_NOTHING;
	default:
		break;
	}

	/*
	 * Lights first. The bits are fixed here, when the exchange
	 * begins, so that a lock key pressed in the middle of it changes
	 * the next exchange and not half of this one.
	 */
	if (link->present && link->leds_shown != link->leds_wanted &&
	    link->led_tries < PS2LINK_LED_TRIES) {
		link->led_tries++;
		link->leds_out = link->leds_wanted;
		say(link, PS2LINK_LED_COMMAND_OUT, PS2LINK_SET_LEDS, now_ms,
		    send, byte);
		return PS2LINK_NOTHING;
	}

	/*
	 * Hurry only while a keyboard that does answer has just missed:
	 * that is the unplug being confirmed. An empty socket is asked
	 * at the slow rate for ever.
	 */
	uint32_t interval = link->present && link->answers &&
	    link->misses > 0 ? PS2LINK_RETRY_MS : PS2LINK_ECHO_MS;
	if (now_ms - link->quiet_since >= interval)
		say(link, PS2LINK_ECHO_OUT, PS2LINK_ECHO, now_ms, send, byte);
	return PS2LINK_NOTHING;
}

/*
 * The send the last tick asked for never started. Back to where that
 * tick found things, so the next one asks again: an Echo or a light
 * command from idle (the try isn't counted), the bits from "due".
 */
void
ps2link_unsent(struct ps2link *link)
{
	switch (link->exchange) {
	case PS2LINK_LED_BITS_OUT:
		link->exchange = PS2LINK_LED_BITS_DUE;
		break;
	case PS2LINK_LED_COMMAND_OUT:
		if (link->led_tries > 0)
			link->led_tries--;
		link->exchange = PS2LINK_IDLE;
		break;
	case PS2LINK_ECHO_OUT:
		link->exchange = PS2LINK_IDLE;
		break;
	default:
		break;
	}
}
