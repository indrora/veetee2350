/*
 * ps2link.c — PS/2 keyboard presence by Echo (see ps2link.h).
 *
 * Times are milliseconds on a 32-bit counter that wraps; every
 * comparison is a difference, `now - then`, which is right across the
 * wrap as long as the two are less than 2^31 ms (24 days) apart.
 */
#include "ps2link.h"

void
ps2link_init(struct ps2link *link, uint32_t now_ms)
{
	*link = (struct ps2link){ .quiet_since = now_ms };
}

enum ps2link_event
ps2link_byte(struct ps2link *link, uint8_t byte, uint32_t now_ms)
{
	/* The answer we asked for; EE unasked proves nothing about Echo. */
	if (link->awaiting && byte == PS2LINK_ECHO)
		link->answers = true;
	link->awaiting = false;
	link->misses = 0;
	link->quiet_since = now_ms;

	if (byte == PS2LINK_SELF_TEST_OK) {
		/* Fresh from power-up: what the last one did is no guide. */
		link->answers = false;
		link->present = true;
		return PS2LINK_ATTACHED;
	}
	if (!link->present) {
		link->present = true;
		return PS2LINK_ATTACHED;
	}
	return PS2LINK_NOTHING;
}

enum ps2link_event
ps2link_tick(struct ps2link *link, uint32_t now_ms, bool *send_echo)
{
	*send_echo = false;

	if (link->awaiting) {
		if (now_ms - link->asked_at < PS2LINK_REPLY_MS)
			return PS2LINK_NOTHING;
		link->awaiting = false;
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

	/*
	 * Hurry only while a keyboard that does answer has just missed:
	 * that is the unplug being confirmed. An empty socket is asked
	 * at the slow rate for ever.
	 */
	uint32_t interval = link->present && link->answers &&
	    link->misses > 0 ? PS2LINK_RETRY_MS : PS2LINK_ECHO_MS;
	if (now_ms - link->quiet_since >= interval) {
		link->awaiting = true;
		link->asked_at = now_ms;
		*send_echo = true;
	}
	return PS2LINK_NOTHING;
}
