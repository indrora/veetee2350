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
 * Receive only: no LED or typematic commands go back to the keyboard,
 * so its lock lights stay dark (hidkbd keeps the lock states). Nothing
 * here ever drives a pin, which is also what keeps it electrically
 * simple: the keyboard's lines are pulled up to 5 V, and RP2350 GPIOs
 * are 5 V tolerant as inputs except the ADC pins, which on the RP2350B
 * are GPIO 40-47.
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
	uint16_t	 program[3];	/* this port's copy: it names the clock */
	uint32_t	 errors;	/* bad frames since ps2port_init */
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
 * this does set up, as inputs. False if the board has none, or its PIO
 * block had no room.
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
 * Throw away any half-read frame and wait for the next start bit. For
 * after something has disturbed the pins' inputs (usbhost.c's erratum E9
 * check turns them off for a moment, which reads as a clock edge).
 */
void	ps2port_restart(struct ps2port *port);

/*
 * What the port is and sees, for a debug line: its block and state
 * machine, the block's pin window, the state machine's place in the
 * program (0-2), words waiting, the two lines' levels right now (idle
 * is both high) and the bad-frame count. Returns `text`.
 */
const char *ps2port_describe(const struct ps2port *port, unsigned data_pin,
	    char *text, unsigned size);

#endif /* HAL_PS2PORT_H */
