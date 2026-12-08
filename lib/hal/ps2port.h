/*
 * ps2port.h — a PS/2 receiver on the USB host port's pins (devlog 033).
 *
 * A combo keyboard that came up in PS/2 mode (lib/input/ps2kbd.h says
 * why) clocks bytes out on D+ (the clock) and D- (the data); which
 * GPIOs those are is the board's to say (machine.h). This reads them
 * with a PIO state machine borrowed from whichever of PIO-USB's two
 * blocks has room, PIO-USB having been paused by usbhost.c first. Receive only: no LED or typematic commands go back to the
 * keyboard, so its lock lights stay dark (hidkbd keeps the lock states).
 *
 * Electrically fine: the keyboard pulls its lines to 5 V, and RP2350
 * GPIOs are 5 V tolerant except the ADC pins, which on the RP2350B are
 * GPIO 40-47.
 *
 * Core 0, from the main loop: start/stop from usbhost.c, poll as often
 * as convenient (the FIFO holds 8 bytes, about 8 ms of fast typing).
 */
#ifndef HAL_PS2PORT_H
#define HAL_PS2PORT_H

#include <stdbool.h>
#include <stdint.h>

/* Claim a state machine and start receiving. False if no PIO had room. */
bool	ps2port_start(unsigned clock_pin, unsigned data_pin);
void	ps2port_stop(void);

/*
 * The next byte, if one arrived with good framing (start 0, odd parity,
 * stop 1). A bad frame resynchronises the receiver and counts in
 * ps2port_errors.
 */
bool	ps2port_read(uint8_t *byte);
uint32_t ps2port_errors(void);

/*
 * Throw away any half-read frame and wait for the next start bit. For
 * after something has disturbed the pins' inputs (usbhost.c's erratum E9
 * check turns them off for a moment, which reads as a clock edge).
 */
void	ps2port_restart(void);

#endif /* HAL_PS2PORT_H */
