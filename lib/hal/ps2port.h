/*
 * ps2port.h — a PS/2 receiver: one PIO state machine per port.
 *
 * Two places a PS/2 keyboard can turn up, and so two users of this:
 *
 *   the board's own PS/2 socket   machine.ps2, when the board has one
 *                                 (ps2port_start_own; devlog 050). The
 *                                 app polls it.
 *   the USB host port's pins      a combo keyboard that came up in PS/2
 *                                 mode (lib/input/ps2kbd.h says why)
 *                                 clocks bytes out on D+ (the clock) and
 *                                 D- (the data). usbhost.c pauses PIO-USB
 *                                 and borrows a state machine from one of
 *                                 its two blocks (devlog 033).
 *
 * Each is a `struct ps2port` its user owns; nothing here is shared
 * between them, so both can run at once.
 *
 * The board's own socket can also send a byte to the keyboard
 * (ps2port_send; devlog 051), which is how the app asks whether one is
 * there (lib/input/ps2link.h). The USB pins' fallback stays receive
 * only, so a combo keyboard there keeps its lock lights dark (hidkbd
 * keeps the lock states); the socket's keyboard gets its lights the
 * same way (devlog 052).
 *
 * Electrically: the keyboard's lines are open-collector, pulled up to
 * 5 V. RP2350 GPIOs are 5 V tolerant except the ADC pins, which on the
 * RP2350B are GPIO 40-47. A line is only ever pulled low or let go:
 * the pins' output value is 0 for good and sending switches their
 * output enables. Nothing here can drive a line high.
 *
 * Core 0, from the main loop: poll as often as convenient (the FIFO
 * holds 8 bytes, about 8 ms of fast typing).
 */
#ifndef HAL_PS2PORT_H
#define HAL_PS2PORT_H

#include <stdbool.h>
#include <stdint.h>

/*
 * One receiver. Plain numbers, not PIO pointers, so that app.c can hold
 * one without the pico-sdk's headers. Zero-initialised is not "stopped":
 * call ps2port_init first.
 */
struct ps2port {
	int8_t		 pio_block;	/* PIO block number; -1: stopped */
	int8_t		 sm;		/* state machine in that block */
	uint8_t		 offset;	/* where the program was loaded */
	uint8_t		 clock_pin;	/* GPIO, for the resync wait */
	uint8_t		 data_pin;	/* GPIO */
	uint8_t		 program_length;	/* words of `program` in use */
	uint8_t		 receive_entry;	/* program word where receiving starts */
	bool		 can_send;	/* loaded with the sending half */
	bool		 sending;	/* a byte is on its way out */
	uint32_t	 send_started;	/* ms since boot, while `sending` */
	uint16_t	 program[14];	/* this port's copy: it names the clock */
	uint32_t	 errors;	/* bad frames since ps2port_init */
	uint32_t	 sent;		/* bytes the keyboard clocked in */
	uint32_t	 send_timeouts;	/* ... and ones nobody clocked */
};

void	ps2port_init(struct ps2port *port);

/*
 * Claim a state machine in the first of `pio_blocks` (block numbers)
 * that has room and can see both pins, and start receiving. The pins
 * are left exactly as found: the caller has made them inputs. False if
 * no block would do.
 */
[[nodiscard]] bool ps2port_start(struct ps2port *port, unsigned clock_pin,
	    unsigned data_pin, const uint8_t *pio_blocks, unsigned block_count);

/*
 * The same for the board's own PS/2 socket (machine.ps2), whose pins
 * this does set up: given to the PIO block, released. This one can
 * send. False if the board has none, or its PIO block had no room.
 */
[[nodiscard]] bool ps2port_start_own(struct ps2port *port);

void	ps2port_stop(struct ps2port *port);
bool	ps2port_running(const struct ps2port *port);

/*
 * The next byte, if one arrived with good framing (start 0, odd parity,
 * stop 1). A bad frame resynchronises the receiver and counts in
 * port->errors.
 */
bool	ps2port_read(struct ps2port *port, uint8_t *byte);

/*
 * Start sending one byte to the keyboard (a command: PS/2 host to
 * device). False, and nothing happens, if this port can't send, is
 * already sending, or a line is low (the keyboard is talking). True
 * means it has begun, not that it arrived: the state machine does the
 * whole exchange and goes back to receiving by itself, so the answer is
 * simply the next byte ps2port_read returns. If no keyboard clocks the
 * byte in within 25 ms it is given up (port->send_timeouts) the next
 * time ps2port_read is called; call that every loop.
 *
 * Send only when the keyboard has been quiet for a while: a byte it
 * was in the middle of sending is cut off (it sends it again).
 */
[[nodiscard]] bool ps2port_send(struct ps2port *port, uint8_t byte);

/*
 * Throw away any half-read frame and wait for the next start bit. For
 * after something has disturbed the pins' inputs (usbhost.c's erratum E9
 * check turns them off for a moment, which reads as a clock edge).
 */
void	ps2port_restart(struct ps2port *port);

/*
 * What the port is and sees, for a debug line: its block and state
 * machine, the block's pin window, the state machine's place in the
 * program, words waiting, the two lines' levels right now (idle is both
 * high), the bad-frame count and the sends. Returns `text`.
 */
const char *ps2port_describe(const struct ps2port *port, char *text,
	    unsigned size);

#endif /* HAL_PS2PORT_H */
