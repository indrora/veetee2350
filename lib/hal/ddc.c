/*
 * ddc.c — EDID over DDC with the pico-sdk's I2C (see ddc.h).
 */
#include "ddc.h"

#include "hardware/gpio.h"
#include "hardware/i2c.h"

#include "machine.h"

#define DDC_ADDRESS	0x50	/* the EDID ROM, on every monitor */
#define DDC_HZ		100'000	/* DDC2B's ceiling; ROMs are slow */

/*
 * Time-outs. A byte is 9 clocks, 90 us; 128 of them 11.5 ms. Monitors
 * may stretch the clock, and some wake their ROM lazily, so each is
 * several times what a prompt one takes.
 */
#define OFFSET_TIMEOUT_US	20'000
#define BLOCK_TIMEOUT_US	50'000

static bool started;

static i2c_inst_t *
bus(void)
{
	return I2C_INSTANCE(machine.ddc.i2c);
}

/*
 * First use: claim the pins. No internal pull-ups: DDC's are on the
 * board, to the socket's 5 V (the pads take that while IOVDD is up),
 * and a 3.3 V pull-up fighting them helps nobody.
 */
static void
start(void)
{
	i2c_init(bus(), DDC_HZ);
	gpio_set_function(machine.ddc.sda, GPIO_FUNC_I2C);
	gpio_set_function(machine.ddc.scl, GPIO_FUNC_I2C);
	gpio_disable_pulls(machine.ddc.sda);
	gpio_disable_pulls(machine.ddc.scl);
	started = true;
}

bool
ddc_read_block(unsigned index, uint8_t out[DDC_BLOCK_SIZE])
{
	if (machine.ddc.i2c < 0 || index > 1)
		return false;
	if (!started)
		start();

	/* Offset, repeated start, then the block: one transaction. */
	uint8_t offset = (uint8_t)(index * DDC_BLOCK_SIZE);
	if (i2c_write_timeout_us(bus(), DDC_ADDRESS, &offset, 1, true,
	    OFFSET_TIMEOUT_US) != 1)
		return false;
	return i2c_read_timeout_us(bus(), DDC_ADDRESS, out, DDC_BLOCK_SIZE,
	    false, BLOCK_TIMEOUT_US) == DDC_BLOCK_SIZE;
}
