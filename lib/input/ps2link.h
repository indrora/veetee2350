/*
 * ps2link.h — is there a keyboard in the PS/2 socket?
 *
 * The socket's lines are pulled up on the board, so an empty socket and
 * a keyboard nobody is typing on look the same from a receiver. The
 * only way to tell is to ask: the host sends Echo (EE) and a keyboard
 * answers EE. This module decides when to ask and what the answers, or
 * their absence, mean (devlog 051). It sends nothing itself: the caller
 * owns the port (lib/hal/ps2port.h) and the clock.
 *
 * Layering: pure module (host-testable), beside ps2kbd.c.
 *
 * The rules:
 *   - Any byte from the keyboard proves it is there. Echo is only sent
 *     after PS2LINK_ECHO_MS of silence, so typing is never interrupted
 *     by it, and a held key's typematic bytes keep it away entirely.
 *   - AA is a keyboard's "self-test passed", sent once at power-up: a
 *     keyboard was just plugged in, whatever we thought before. Always
 *     an ATTACHED, so that the caller forgets the old one's held keys
 *     (a swap faster than the echo would notice).
 *   - An Echo unanswered after PS2LINK_REPLY_MS is a miss; the next one
 *     goes sooner (PS2LINK_RETRY_MS). PS2LINK_MISSES in a row: REMOVED.
 *   - Only a keyboard that has answered an Echo since it attached can
 *     be REMOVED. One that never answers (some adapters and KVMs eat
 *     commands) would otherwise be "removed" a second after every key.
 *   - With nothing there, the asking goes on: that is how a keyboard
 *     whose AA was missed (plugged in before the port was up: every
 *     cold boot) is found.
 */
#ifndef PS2LINK_H
#define PS2LINK_H

#include <stdbool.h>
#include <stdint.h>

#define PS2LINK_ECHO		0xee	/* the command, and its answer */
#define PS2LINK_SELF_TEST_OK	0xaa	/* BAT completion code */

#define PS2LINK_ECHO_MS		1000	/* silence before asking */
#define PS2LINK_RETRY_MS	200	/* ... after a miss */
/*
 * How long an answer may take. A keyboard must start clocking the
 * command in within 15 ms and has it in 2 ms later; its answer is one
 * more byte, about 1 ms. 100 ms is generous, and still short beside a
 * person pulling a plug.
 */
#define PS2LINK_REPLY_MS	100
#define PS2LINK_MISSES		2

enum ps2link_event {
	PS2LINK_NOTHING,
	PS2LINK_ATTACHED,	/* a keyboard appeared: no key is down */
	PS2LINK_REMOVED,	/* it stopped answering: no key is down */
};

struct ps2link {
	bool		 present;	/* believed plugged in */
	bool		 answers;	/* has answered an Echo since attaching */
	bool		 awaiting;	/* an Echo is out, asked_at is valid */
	uint8_t		 misses;	/* Echoes unanswered in a row */
	uint32_t	 quiet_since;	/* last byte or last miss, ms */
	uint32_t	 asked_at;	/* ms */
};

/* Nothing known: not present, and the first Echo goes ECHO_MS from now. */
void	ps2link_init(struct ps2link *link, uint32_t now_ms);

/* A good byte arrived from the socket (before it goes to ps2kbd). */
enum ps2link_event ps2link_byte(struct ps2link *link, uint8_t byte,
	    uint32_t now_ms);

/*
 * Main loop, after the port's bytes have been read (so that an answer
 * waiting to be read is never taken for a miss). Sets *send_echo when
 * the caller should send PS2LINK_ECHO now; whether that send worked is
 * not reported back, because a failed one is just an Echo with no
 * answer.
 */
enum ps2link_event ps2link_tick(struct ps2link *link, uint32_t now_ms,
	    bool *send_echo);

#endif /* PS2LINK_H */
