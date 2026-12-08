/*
 * machine_console.c — the RP2350 Pi Console rev A, "hw2" (see machine.h).
 *
 * The user's own board: the Waveshare RP2350-PiZero's core with the
 * things a terminal wants soldered on (docs/plan-board-split.md). Pin
 * names come from boards/rp2350_pi_console.h, written with the
 * schematic and checked against a netlist exported from it; that header
 * also lists everything on the board, most of which nothing here uses
 * yet.
 *
 * GPIO 44 (PWR_HOLD) is the one to know about. Pulled up on the board,
 * it keeps the power on; driven low, the board switches off. Nothing
 * may configure it but a power driver that means to. It is not in
 * struct machine yet precisely so that nothing can.
 *
 * Layering: hal. Only compiled into builds for this board. This file
 * includes nothing from the pico-sdk, so the board header's SDK-style
 * defaults (PICO_DEFAULT_...) are seen by nobody but us.
 */
#include "machine.h"

#ifdef VEETEE_BOARD_CONSOLE

#include "boards/rp2350_pi_console.h"

const struct machine machine = {
	.name = "RP2350 Pi Console rev A",
	.led = PICO_DEFAULT_LED_PIN,	/* ACT, white */
	.serial = {
		/*
		 * UART1 on the 3-pin JST-SH (3V3 logic, the Raspberry Pi
		 * debug-connector pinout), not the RS-232 port on UART0:
		 * serial.c drives one UART for now, and this is the one a
		 * USB-TTL adapter plugs straight into during bring-up. No
		 * flow control lines on that connector.
		 */
		.uart = 1,
		.tx = RP2350_PI_CONSOLE_UART1_TX_PIN,
		.rx = RP2350_PI_CONSOLE_UART1_RX_PIN,
		.cts = -1,
		.rts = -1,
	},
	.usbh = {
		/*
		 * The USB-A socket. GPIO 32/33 are outside a PIO block's
		 * default window (GPIO 0-31): the blocks need their GPIO
		 * base at 16, which our Pico-PIO-USB can't do yet, so this
		 * board's builds leave the host port off (platformio.ini).
		 * PIO 1 and 2 as on the Waveshare board, leaving PIO 0 for
		 * the PS/2 port.
		 */
		.dp = RP2350_PI_CONSOLE_USBH_DP_PIN,
		.pio_tx = 1,
		.pio_rx = 2,
	},
	.sd = {
		/* The slot's CLK, CMD, D0 and D3: all four reach SPI1. */
		.sck = RP2350_PI_CONSOLE_SD_SPI_SCK_PIN,
		.mosi = RP2350_PI_CONSOLE_SD_SPI_MOSI_PIN,
		.miso = RP2350_PI_CONSOLE_SD_SPI_MISO_PIN,
		.cs = RP2350_PI_CONSOLE_SD_SPI_CS_PIN,
	},
};

#endif /* VEETEE_BOARD_CONSOLE */
