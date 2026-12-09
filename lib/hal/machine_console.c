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
 * Not driven yet: the power button and HDMI hot-plug.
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
	.serial = {{
		/*
		 * UART1 on the 3-pin JST-SH (3V3 logic, the Raspberry Pi
		 * debug-connector pinout): the one a USB-TTL adapter plugs
		 * straight into. No flow control lines on that connector.
		 * First, because it was the only one for a while and
		 * settings saved then say "UART" and mean this.
		 */
		.label = "TTL  (3-pin header, 3.3 V, no RTS/CTS)",
		.uart = 1,
		.tx = RP2350_PI_CONSOLE_UART1_TX_PIN,
		.rx = RP2350_PI_CONSOLE_UART1_RX_PIN,
		.cts = -1,
		.rts = -1,
	}, {
		/*
		 * UART0 through the SP3232, on the RJ45 in the Cisco
		 * console pinout: real RS-232 levels, with RTS and CTS.
		 */
		.label = "RS-232  (RJ45, Cisco pinout, RTS/CTS)",
		.uart = 0,
		.tx = RP2350_PI_CONSOLE_UART0_TX_PIN,
		.rx = RP2350_PI_CONSOLE_UART0_RX_PIN,
		.cts = RP2350_PI_CONSOLE_UART0_CTS_PIN,
		.rts = RP2350_PI_CONSOLE_UART0_RTS_PIN,
	}},
	.usbh = {
		/*
		 * The USB-A socket. GPIO 32/33 are outside a PIO block's
		 * default window (GPIO 0-31): Pico-PIO-USB moves both of
		 * its blocks' windows to GPIO 16-47 for it
		 * (lib/pico_pio_usb/PATCHES.md, patch 7).
		 * PIO 1 and 2 as on the Waveshare board, leaving PIO 0 for
		 * the PS/2 port.
		 */
		.dp = RP2350_PI_CONSOLE_USBH_DP_PIN,
		.pio_tx = 1,
		.pio_rx = 2,
		/*
		 * SY6280 switch, ~0.68 A limit. Pulled up on the board, so
		 * the port has power from reset; usbhost.c drives it anyway.
		 */
		.vbus_en = RP2350_PI_CONSOLE_USBH_VBUS_EN_PIN,
	},
	.ps2 = {
		/*
		 * The mini-DIN: 4.7k pull-ups to 5 V on the board, straight
		 * to the pins (5 V tolerant as inputs: they are not ADC
		 * pins). GPIO 34/35 are outside a PIO block's default
		 * window; PIO 0 has nothing else in it on this board (HSTX
		 * makes the picture), so ps2port.c moves its window to GPIO
		 * 16-47.
		 */
		.clk = RP2350_PI_CONSOLE_PS2_CLK_PIN,
		.data = RP2350_PI_CONSOLE_PS2_DATA_PIN,
		.pio = 0,
	},
	.sd = {
		/* The slot's CLK, CMD, D0 and D3: all four reach SPI1. */
		.sck = RP2350_PI_CONSOLE_SD_SPI_SCK_PIN,
		.mosi = RP2350_PI_CONSOLE_SD_SPI_MOSI_PIN,
		.miso = RP2350_PI_CONSOLE_SD_SPI_MISO_PIN,
		.cs = RP2350_PI_CONSOLE_SD_SPI_CS_PIN,
	},
	.ddc = {
		/* 2.2k pull-ups to the socket's switched 5 V, on the board. */
		.i2c = 0,
		.sda = RP2350_PI_CONSOLE_HDMI_SDA_PIN,
		.scl = RP2350_PI_CONSOLE_HDMI_SCL_PIN,
	},
	.hstx = {
		/*
		 * Pairs in the order CK, D0, D1, D2 from GPIO 12 up, and
		 * the even GPIO is the negative leg of every one: so the
		 * positive legs are the odd output bits, 1, 3, 5 and 7.
		 * (The Pico DVI Sock that pico-examples drives has it the
		 * other way round, and its pairs in another order.)
		 */
		.clk_p_bit = RP2350_PI_CONSOLE_HSTX_CK_P_BIT,
		.lane_p_bit = {
			RP2350_PI_CONSOLE_HSTX_D0_P_BIT,
			RP2350_PI_CONSOLE_HSTX_D1_P_BIT,
			RP2350_PI_CONSOLE_HSTX_D2_P_BIT,
		},
	},
};

#endif /* VEETEE_BOARD_CONSOLE */
