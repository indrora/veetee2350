/*
 * machine.h — what the board this firmware was built for is made of.
 *
 * VeeTee builds for more than one board (docs/plan-board-split.md), and
 * they differ in three ways, each with one home:
 *
 *   a number that differs     which GPIO, which PIO block: a field here
 *   a thing one board lacks   the field is -1 (pins) or nullptr there,
 *                             and the driver tests it; never an #ifdef
 *   a different driver        a struct of function pointers, pointed at
 *                             from here (line ports, video: to come)
 *
 * So no driver holds a pin number of its own. A stale one is not always
 * just a wrong picture: on the RP2350 Pi Console, GPIO 44 held low
 * switches the board off, and on the Waveshare board GPIO 44 is a DDC
 * line.
 *
 * Which board: the build says so with one -DVEETEE_BOARD_... flag
 * (platformio.ini), and exactly one lib/hal/machine_<board>.c defines
 * `machine` for it. Compile time, not a probe at boot: finding out by
 * wiggling pins would mean wiggling that GPIO 44.
 *
 * The fields are plain integers, not uart_inst_t or PIO pointers, so
 * this header needs nothing from the pico-sdk and the C++ shims in src/
 * can read it. Drivers turn a number into an instance themselves
 * (pio_get_instance(), UART_INSTANCE()). `machine` is const and set
 * before main: any core, any context may read it.
 *
 * A field is added in the change that adds its first reader. What is
 * here is not the whole board; the board's own file says what else
 * there is.
 *
 * Layering: hal. Chip-level services that every RP2350 board shares
 * (watchdog, crash records, flash timing) are in board.h, not here.
 */
#ifndef HAL_MACHINE_H
#define HAL_MACHINE_H

#include <stdint.h>

/*
 * The one difference a struct can't carry is which video driver's file
 * is compiled at all; each board names it here, and the driver's file
 * is wrapped in #ifdef VEETEE_VIDEO_... (video.c, video_hstx.c,
 * video_none.c).
 */
#if defined(VEETEE_BOARD_PIZERO)
/* Waveshare RP2350-PiZero: machine_pizero.c */
#define VEETEE_VIDEO_PIO	1	/* libdvi on PIO: video.c */
#elif defined(VEETEE_BOARD_CONSOLE)
/* RP2350 Pi Console rev A, "hw2": machine_console.c */
#ifdef VEETEE_HEADLESS
#define VEETEE_VIDEO_NONE	1	/* no picture: video_none.c */
#else
#define VEETEE_VIDEO_HSTX	1	/* the chip's HSTX: video_hstx.c */
#endif
#else
#error "no board chosen: build with one -DVEETEE_BOARD_... (platformio.ini)"
#endif

struct machine {
	const char	*name;		/* for people: the boot banner */

	/* A light the firmware may blink, active high; -1: none. */
	int8_t		 led;

	/*
	 * The hardware UARTs a line can run on (serial.c), in the order
	 * of SET-UP's Port choices after USB: serial[0] is "UART" in the
	 * stored settings (LINE_UART), serial[1] is LINE_UART2. That
	 * order is therefore part of what a saved setting means on a
	 * board: don't reshuffle it. One is open at a time. `label` is
	 * what SET-UP shows for the choice; nullptr: this board has no
	 * such port, and the other fields mean nothing.
	 *
	 * Still a list of numbers, not drivers: all of these are PL011s.
	 * It becomes `struct line_driver` when a port that isn't one
	 * turns up (docs/plan-board-split.md, step 1b).
	 */
#define MACHINE_SERIAL_PORTS	2
	struct machine_serial {
		const char *label;
		uint8_t	 uart;		/* instance number: 0 or 1 */
		uint8_t	 tx;
		uint8_t	 rx;
		int8_t	 cts;		/* -1: flow control isn't wired, */
		int8_t	 rts;		/* and asking for it does nothing */
	} serial[MACHINE_SERIAL_PORTS];

	/*
	 * The USB host port, run by Pico-PIO-USB (usbhost.c). Also where
	 * a combo keyboard talks PS/2 on the same two pins (ps2port.c).
	 */
	struct {
		uint8_t	 dp;		/* D+ GPIO. D- is always dp + 1 */
		/*
		 * PIO block numbers for transmit and for receive. Two
		 * different blocks: lib/pico_pio_usb/PATCHES.md, patch 3.
		 */
		uint8_t	 pio_tx;
		uint8_t	 pio_rx;
		/*
		 * Enable of the port's VBUS switch, active high; -1: the
		 * port is powered whenever the board is.
		 */
		int8_t	 vbus_en;
	} usbh;

	/*
	 * The board's own PS/2 keyboard socket (ps2port_start_own), not
	 * the USB port's fallback above. Open-collector lines the board
	 * pulls up: read, pulled low to send, never driven high. clk
	 * must be data + 1 (ps2port.c's sender reaches both with one
	 * `set`). clk -1: the board has no socket, and the other fields
	 * mean nothing. `pio` is the block
	 * the receiver's one state machine goes in; if the pins are
	 * outside its window the block must be otherwise empty, so that
	 * the window can be moved (ps2port.c).
	 */
	struct {
		int8_t	 clk;
		int8_t	 data;
		uint8_t	 pio;
	} ps2;

	/*
	 * The microSD slot in SPI mode. Always SPI1: on the RP2350B the
	 * slot's pins can reach no other SPI block on either board.
	 */
	struct {
		uint8_t	 sck;
		uint8_t	 mosi;
		uint8_t	 miso;
		uint8_t	 cs;		/* a plain GPIO, driven by SdFat */
	} sd;

	/*
	 * DDC: the I2C lines of the DVI/HDMI socket, where the monitor's
	 * EDID is read (ddc.c).
	 */
	struct {
		int8_t	 i2c;		/* instance number; -1: not wired */
		uint8_t	 sda;
		uint8_t	 scl;
	} ddc;

	/*
	 * DVI on HSTX (video_hstx.c; nobody else reads this, and it is
	 * all zeroes on a board whose DVI isn't there). HSTX's eight
	 * outputs are fixed to GPIO 12-19, output bit n on GPIO 12 + n,
	 * but which pair carries what, and which leg of a pair is
	 * positive, is wiring: these are the output bits of the positive
	 * legs. The negative leg is always the pair's other bit, bit ^ 1.
	 */
	struct {
		uint8_t	 clk_p_bit;
		uint8_t	 lane_p_bit[3];	/* D0 (blue), D1 (green), D2 (red) */
	} hstx;
};

extern const struct machine machine;

#endif /* HAL_MACHINE_H */
