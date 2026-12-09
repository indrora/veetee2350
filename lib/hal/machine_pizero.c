/*
 * machine_pizero.c — the Waveshare RP2350-PiZero (see machine.h).
 *
 * Pin numbers are from Waveshare's schematic (docs/RP2350-PiZero.pdf),
 * as worked through in docs/hardware.md; each was in the driver that
 * used it until the board split (docs/plan-board-split.md), and all of
 * them have run on the board.
 *
 * What this board has that struct machine doesn't describe yet: DVI on
 * GPIO 32-39 (video.c). The PS/2 port docs/hat.md designs for a HAT
 * (GPIO 16/17) is "none" here until there is a HAT to prove it on:
 * with nothing on the header those two pins float, and a floating
 * clock is a stream of bad frames.
 *
 * Layering: hal. Only compiled into builds for this board.
 */
#include "machine.h"

#ifdef VEETEE_BOARD_PIZERO

const struct machine machine = {
	.name = "Waveshare RP2350-PiZero",
	.led = -1,	/* only a power LED, not on a GPIO */
	.serial = {{
		/*
		 * On the 40-pin header, where a HAT finds them: TX pin 8,
		 * RX pin 10, CTS pin 31, RTS pin 26 (docs/hat.md). The
		 * only one: serial[1] stays empty.
		 */
		.label = "UART  (pins 8 TX, 10 RX, 31 CTS, 26 RTS)",
		.uart = 1,
		.tx = 4,
		.rx = 5,
		.cts = 6,
		.rts = 7,
	}},
	.usbh = {
		/* The "PIO-USB" USB-C socket: D+ GPIO 28, D- GPIO 29. */
		.dp = 28,
		/*
		 * Not PIO 0: that is the DVI output, rebased to GPIO 16-47
		 * (video.c). PIO 1 and 2 keep their default window, GPIO
		 * 0-31, which covers 28 and 29.
		 */
		.pio_tx = 1,
		.pio_rx = 2,
		.vbus_en = -1,
	},
	.ps2 = {
		/* No socket without a HAT (above); docs/hat.md has the plan. */
		.clk = -1,
		.data = -1,
	},
	.sd = {
		/*
		 * The TF slot is wired for SDIO; in SPI mode its CLK, CMD,
		 * D0 and D3 nets are SCK, MOSI, MISO and CS, and those four
		 * GPIOs reach SPI1 (docs/plan-sd-card.md).
		 */
		.sck = 30,
		.mosi = 31,
		.miso = 40,
		.cs = 43,
	},
	.ddc = {
		/*
		 * From the schematic, and those pins do reach I2C0. Never
		 * run: whether the board has pull-ups on them is unknown,
		 * and without any a read just times out (ddc.c).
		 */
		.i2c = 0,
		.sda = 44,
		.scl = 45,
	},
};

#endif /* VEETEE_BOARD_PIZERO */
