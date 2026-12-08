#pragma once

/*
 * pins_arduino.h — arduino-pico variant for the RP2350 Pi Console rev A
 * ("hw2"; docs/plan-board-split.md).
 *
 * The core wants one of these per board: it says which chip package this
 * is and where Arduino's Serial1/Serial2/SPI/Wire objects land if a
 * sketch uses them. VeeTee uses almost none of that (its drivers take
 * their pins from lib/hal/machine.h), but the objects exist, so their
 * defaults must at least be pins that are wired to the right thing.
 * Pin numbers: lib/hal/boards/rp2350_pi_console.h.
 *
 * Modelled on the core's variants/waveshare_rp2350_pizero. That one ends
 * with #include "../generic/common.h", which only resolves inside the
 * core's own variants directory; platformio.ini puts that directory on
 * the include path for this board instead.
 *
 * RP2350_PSRAM_CS makes the core probe, size and map the PSRAM before
 * main (cores/rp2040/psram.cpp) and gives it a heap of its own
 * (pmalloc); malloc stays in SRAM. The board had to boot without it
 * first (plan, phase 2 step 6), and did. The firmware's side is
 * lib/hal/coldmem.h.
 */

// APS6404L, 8 MB, chip select XIP_CS1n on GPIO 0 (boards/rp2350_pi_console.json
// gives the linker its length).
#define RP2350_PSRAM_CS (0u)

#define PICO_RP2350A 0 // RP2350B (QFN-80, GPIO 0-47)

// Serial1 = UART0: RS-232 on the RJ45, through the SP3232
#define PIN_SERIAL1_TX (28u)
#define PIN_SERIAL1_RX (29u)
#define PIN_SERIAL1_CTS (30u)
#define PIN_SERIAL1_RTS (31u)

// Serial2 = UART1: 3-pin JST-SH, 3V3 logic
#define PIN_SERIAL2_TX (20u)
#define PIN_SERIAL2_RX (21u)

// SPI0: nothing on the board uses it; the expansion header J8 can
// (GPIO 36-39 are SPI0 RX, CSn, SCK, TX on the RP2350B)
#define PIN_SPI0_MISO (36u)
#define PIN_SPI0_MOSI (39u)
#define PIN_SPI0_SCK (38u)
#define PIN_SPI0_SS (37u)

// SPI1: the microSD slot in SPI mode
#define PIN_SPI1_MISO (40u)
#define PIN_SPI1_MOSI (47u)
#define PIN_SPI1_SCK (46u)
#define PIN_SPI1_SS (43u)

// Wire = I2C0: HDMI DDC, the only I2C bus that goes anywhere
#define PIN_WIRE0_SDA (8u)
#define PIN_WIRE0_SCL (9u)

// Wire1 = I2C1: nothing; on two of the unconnected GPIOs (2 and 3)
#define PIN_WIRE1_SDA (2u)
#define PIN_WIRE1_SCL (3u)

#define SERIAL_HOWMANY (3u)
#define SPI_HOWMANY (2u)
#define WIRE_HOWMANY (2u)

// ACT LED, white, active high
#define PIN_LED (25u)

#include <generic/common.h>
