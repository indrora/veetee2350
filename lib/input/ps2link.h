/*
 * ps2link.h — is there a keyboard in the PS/2 socket, and its lights.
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
 *
 * The lock lights go through here too (devlog 052), because they are
 * the other thing the host says and only one exchange can be on the
 * wire at a time. Setting them is two bytes, each acknowledged: ED, FA,
 * the LED bits, FA. The keyboard stops scanning between the two, so the
 * second follows the first FA at the very next tick. The rules:
 *   - Lights are sent whenever what the keyboard shows differs from
 *     what is wanted (ps2link_set_leds) and it is present; they don't
 *     wait for silence, being the answer to a Caps Lock just pressed.
 *   - A keyboard that said AA has its lights off: known. One found any
 *     other way (a cold boot, or our reset with its lights still on)
 *     is unknown and gets them sent.
 *   - FE ("resend") or no answer starts the exchange over, at most
 *     PS2LINK_LED_TRIES times; then it is left alone until the lights
 *     wanted change or a keyboard attaches. An adapter that eats
 *     commands costs three tries, not one a second for ever.
 *   - An unanswered light command is a miss like an unanswered Echo.
 */
#ifndef PS2LINK_H
#define PS2LINK_H

#include <stdbool.h>
#include <stdint.h>

#define PS2LINK_ECHO		0xee	/* the command, and its answer */
#define PS2LINK_SELF_TEST_OK	0xaa	/* BAT completion code */
#define PS2LINK_SET_LEDS	0xed	/* command; then one byte of bits */
#define PS2LINK_ACK		0xfa
#define PS2LINK_RESEND		0xfe

/* The byte after PS2LINK_SET_LEDS. Not HID's order (hidkbd.h). */
#define PS2LINK_LED_SCROLL	0x01
#define PS2LINK_LED_NUM		0x02
#define PS2LINK_LED_CAPS	0x04
#define PS2LINK_LEDS_UNKNOWN	0xff	/* not a value the bits can make */
#define PS2LINK_LED_TRIES	3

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

/* What is on the wire, waiting for the keyboard's answer. */
enum ps2link_exchange {
	PS2LINK_IDLE,
	PS2LINK_ECHO_OUT,	/* EE sent: EE due */
	PS2LINK_LED_COMMAND_OUT,	/* ED sent: FA due */
	PS2LINK_LED_BITS_DUE,	/* FA came: the bits go at the next tick */
	PS2LINK_LED_BITS_OUT,	/* bits sent: FA due */
};

struct ps2link {
	bool		 present;	/* believed plugged in */
	bool		 answers;	/* has answered an Echo since attaching */
	uint8_t		 exchange;	/* enum ps2link_exchange */
	uint8_t		 misses;	/* commands unanswered in a row */
	uint8_t		 leds_wanted;	/* PS2LINK_LED_* */
	uint8_t		 leds_shown;	/* what it has, or LEDS_UNKNOWN */
	uint8_t		 leds_out;	/* the bits of the exchange under way */
	uint8_t		 led_tries;	/* exchanges begun for leds_wanted */
	uint32_t	 quiet_since;	/* last byte or last miss, ms */
	uint32_t	 asked_at;	/* ms; valid while something is out */
};

/* Nothing known: not present, and the first Echo goes ECHO_MS from now. */
void	ps2link_init(struct ps2link *link, uint32_t now_ms);

/* A good byte arrived from the socket (before it goes to ps2kbd). */
enum ps2link_event ps2link_byte(struct ps2link *link, uint8_t byte,
	    uint32_t now_ms);

/*
 * The lock lights wanted, as HID has them (HIDKBD_LED_*, what
 * hidkbd_leds returns). Cheap to call every loop: nothing happens
 * unless they changed.
 */
void	ps2link_set_leds(struct ps2link *link, uint8_t hid_leds);

/*
 * Main loop, after the port's bytes have been read (so that an answer
 * waiting to be read is never taken for a miss). Sets *send when the
 * caller should send *byte to the keyboard now. If that send could not
 * even start (the keyboard was talking), say so with ps2link_unsent
 * and the next tick tries again.
 */
enum ps2link_event ps2link_tick(struct ps2link *link, uint32_t now_ms,
	    bool *send, uint8_t *byte);
void	ps2link_unsent(struct ps2link *link);

#endif /* PS2LINK_H */
