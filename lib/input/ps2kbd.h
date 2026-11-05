/*
 * ps2kbd.h — PS/2 scan code set 2 to HID boot-protocol reports.
 *
 * Why this exists (devlog 033): cheap "combo" USB keyboards decide at
 * power-up whether they're on a USB host or a passive USB-to-PS/2
 * adapter, by how D+ and D- are pulled. A real host pulls both down with
 * 15 kOhm; this board only has the RP2350's weak internal pull-downs,
 * switched on late, so such a keyboard can come up speaking PS/2 down the
 * USB pins (D+ = clock, D- = data). lib/hal/usbhost.c notices, stops
 * PIO-USB, and reads the bytes with a PIO receiver (ps2port.h); this
 * turns them into the same 8-byte boot reports a USB keyboard sends, so
 * hidkbd.c -- layout, lock keys, auto-repeat -- handles both alike.
 *
 * Layering: pure module (host-testable), beside hidkbd.c.
 *
 * Set 2, as every PS/2 keyboard sends after power-up:
 *   - a make code per key; a release is F0 then the make code;
 *   - E0 prefixes the "grey" keys (arrows, Insert..PgDn, right Ctrl/Alt,
 *     GUI, Menu, keypad / and Enter): E0 xx, E0 F0 xx;
 *   - "fake shifts" E0 12 / E0 59 (and their releases) wrap Print Screen
 *     and the grey keys with Num Lock on; they're ignored, or Shift would
 *     stick;
 *   - Pause is E1 14 77 E1 F0 14 F0 77, make only, never a release: it's
 *     reported pressed on the E1 and released on the last byte;
 *   - AA (self-test passed), FA (ack), EE (echo), FE (resend), FC/FD
 *     (self-test failed), 00/FF (buffer overrun): not keys, ignored.
 * PS/2 keyboards repeat on their own (typematic): a make for a key that's
 * already down changes nothing, so it makes no report; hidkbd repeats.
 */
#ifndef PS2KBD_H
#define PS2KBD_H

#include <stdbool.h>
#include <stdint.h>

#define PS2KBD_REPORT	8	/* bytes: boot protocol */
#define PS2KBD_KEYS	6	/* usages in one report */

struct ps2kbd {
	uint8_t		 modifiers;		/* HID modifier bits */
	uint8_t		 held[PS2KBD_KEYS];	/* usages down, 0 = free */
	bool		 extended;		/* saw E0 */
	bool		 release;		/* saw F0 */
	uint8_t		 pause_left;		/* bytes of Pause still due */
};

void	ps2kbd_init(struct ps2kbd *kbd);

/*
 * One byte from the keyboard. True when the keys down changed; `report`
 * then holds the new boot report (modifiers, 0, six usages).
 */
bool	ps2kbd_byte(struct ps2kbd *kbd, uint8_t byte,
	    uint8_t report[PS2KBD_REPORT]);

/* The HID usage for a set-2 make code (0 if none); for the tests. */
uint8_t	ps2kbd_usage(uint8_t code, bool extended);

#endif /* PS2KBD_H */
