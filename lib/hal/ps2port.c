/*
 * ps2port.c — a PIO PS/2 receiver (see ps2port.h).
 *
 * A PS/2 device frames each byte in 11 bits -- start (0), eight data
 * bits LSB first, odd parity, stop (1) -- and drives the clock at
 * 10-16.7 kHz. The data line is valid while the clock is low, so a bit
 * is sampled at each falling edge. Software can't do that from a GPIO
 * interrupt here: the render and USB IRQs sit at the top priority and
 * can hold off anything else for over 100 us, longer than a clock's low
 * half. A state machine doesn't care. The program is three instructions,
 * built with the SDK's pio_encode_* (no pioasm step in this build):
 *
 *	0: wait 1 gpio CLOCK	; clock idle or mid-bit: wait for high
 *	1: wait 0 gpio CLOCK	; falling edge
 *	2: in   pins, 1		; sample data (in_base = DATA)
 *	   (wrap 0..2)
 *
 * Shifting right with autopush at 11 bits, a frame lands in the top 11
 * bits of each pushed word: start at bit 21, stop at bit 31.
 *
 * The state machine runs at ~2 MHz (1 us glitch filter, against edges
 * that are tens of microseconds apart). It only counts falling edges, so
 * if it ever starts mid-frame it stays misaligned; a bad frame therefore
 * stops it, waits for the clock to idle high for a whole bit-time pair,
 * and starts it clean on the next start bit.
 */
#include "ps2port.h"

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/pio_instructions.h"
#include "pico/time.h"

#include "machine.h"

#define FRAME_BITS	11
#define SM_HZ		2000000
#define IDLE_US		200	/* clock high this long: between frames */
#define RESYNC_MAX_US	3000	/* give up waiting, try anyway */

static uint16_t program_words[3];
static pio_program_t program = {
	.instructions = program_words,
	.length = 3,
	.origin = -1,
};

static PIO pio;
static int sm = -1;
static unsigned offset;
static unsigned clock_gpio;
static uint32_t errors;

static void
restart_sm(void)
{
	pio_sm_set_enabled(pio, (unsigned)sm, false);
	pio_sm_clear_fifos(pio, (unsigned)sm);
	pio_sm_restart(pio, (unsigned)sm);
	pio_sm_exec(pio, (unsigned)sm, pio_encode_jmp(offset));
	pio_sm_set_enabled(pio, (unsigned)sm, true);
}

bool
ps2port_start(unsigned clock_pin, unsigned data_pin)
{
	/*
	 * The two blocks PIO-USB has, paused: the only ones whose pin
	 * window is sure to cover its pins, which are ours now.
	 */
	const PIO candidates[] = {
		pio_get_instance(machine.usbh.pio_tx),
		pio_get_instance(machine.usbh.pio_rx),
	};

	/*
	 * "wait gpio" counts from the bottom of the block's pin window,
	 * not from GPIO 0: on a board whose port is on GPIO 32 and up,
	 * PIO-USB moved both blocks' windows to GPIO 16-47 (PATCHES.md,
	 * patch 7), and they stay moved while it is paused. Both blocks
	 * have the same window, so one encoding serves either. The pin
	 * setters further down take a GPIO number and do this themselves.
	 */
	unsigned clock_index = clock_pin - pio_get_gpio_base(candidates[0]);

	program_words[0] = (uint16_t)pio_encode_wait_gpio(true, clock_index);
	program_words[1] = (uint16_t)pio_encode_wait_gpio(false, clock_index);
	program_words[2] = (uint16_t)pio_encode_in(pio_pins, 1);
	clock_gpio = clock_pin;

	for (unsigned i = 0; i < sizeof(candidates) / sizeof(candidates[0]);
	    i++) {
		PIO candidate = candidates[i];
		if (!pio_can_add_program(candidate, &program))
			continue;
		int claimed = pio_claim_unused_sm(candidate, false);
		if (claimed < 0)
			continue;
		pio = candidate;
		sm = claimed;
		offset = pio_add_program(pio, &program);
		break;
	}
	if (sm < 0)
		return false;

	pio_sm_config config = pio_get_default_sm_config();
	sm_config_set_wrap(&config, offset, offset + 2);
	sm_config_set_in_pins(&config, data_pin);
	sm_config_set_in_shift(&config, true, true, FRAME_BITS);
	sm_config_set_fifo_join(&config, PIO_FIFO_JOIN_RX);
	sm_config_set_clkdiv(&config,
	    (float)clock_get_hz(clk_sys) / (float)SM_HZ);
	/* Inputs only: the pins stay as PIO-USB left them (its function,
	 * outputs off), and nothing here ever drives them. */
	pio_sm_init(pio, (unsigned)sm, offset, &config);
	pio_sm_set_enabled(pio, (unsigned)sm, true);
	return true;
}

void
ps2port_stop(void)
{
	if (sm < 0)
		return;
	pio_sm_set_enabled(pio, (unsigned)sm, false);
	pio_remove_program(pio, &program, offset);
	pio_sm_unclaim(pio, (unsigned)sm);
	sm = -1;
}

/*
 * Bad frame: wait (bounded) until the clock has idled high for IDLE_US,
 * i.e. we're between bytes, then start over. Bounded so a stuck-low
 * clock (unplugged with the pull-downs winning) can't hang the main loop.
 */
static void
resync(void)
{
	absolute_time_t give_up = make_timeout_time_us(RESYNC_MAX_US);
	absolute_time_t high_since = get_absolute_time();

	while (!time_reached(give_up)) {
		if (!gpio_get(clock_gpio))
			high_since = get_absolute_time();
		else if (absolute_time_diff_us(high_since,
		    get_absolute_time()) >= IDLE_US)
			break;
	}
	restart_sm();
}

bool
ps2port_read(uint8_t *byte)
{
	if (sm < 0 || pio_sm_is_rx_fifo_empty(pio, (unsigned)sm))
		return false;

	uint32_t frame = pio_sm_get(pio, (unsigned)sm) >> (32 - FRAME_BITS);
	uint32_t data = (frame >> 1) & 0xff;
	bool start = frame & 1;
	bool parity = (frame >> 9) & 1;
	bool stop = (frame >> 10) & 1;

	/* Odd parity: data bits plus the parity bit hold an odd count. */
	if (start || !stop ||
	    ((__builtin_popcount(data) + parity) & 1) == 0) {
		errors++;
		resync();
		return false;
	}
	*byte = (uint8_t)data;
	return true;
}

void
ps2port_restart(void)
{
	if (sm >= 0)
		restart_sm();
}

uint32_t
ps2port_errors(void)
{
	return errors;
}
