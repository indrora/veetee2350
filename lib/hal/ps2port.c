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
 *	0: wait 1 pin CLOCK	; clock idle or mid-bit: wait for high
 *	1: wait 0 pin CLOCK	; falling edge (CLOCK counted from DATA)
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
 *
 * All state is in the caller's struct ps2port (ps2port.h): the board's
 * own socket and the USB port's fallback each have one. The program is
 * per port too, because its two waits name the clock pin, as
 * a distance from the data pin.
 */
#include "ps2port.h"

#include <stdio.h>

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/pio_instructions.h"
#include "pico/time.h"

#include "machine.h"

#define FRAME_BITS	11
#define PROGRAM_WORDS	3
#define SM_HZ		2000000
#define IDLE_US		200	/* clock high this long: between frames */
#define RESYNC_MAX_US	3000	/* give up waiting, try anyway */
#define PIO_WINDOW	32	/* GPIOs a PIO block sees from its base */

static_assert(sizeof(((struct ps2port *)nullptr)->program) ==
    PROGRAM_WORDS * sizeof(uint16_t));

/*
 * The SDK's view of a port's program, rebuilt whenever it is wanted:
 * pio_add_program and pio_remove_program only read it.
 */
static pio_program_t
program_of(const struct ps2port *port)
{
	return (pio_program_t){
		.instructions = port->program,
		.length = PROGRAM_WORDS,
		.origin = -1,
	};
}

static PIO
block_of(const struct ps2port *port)
{
	return pio_get_instance((unsigned)port->pio_block);
}

static void
restart_sm(struct ps2port *port)
{
	PIO pio = block_of(port);
	unsigned sm = (unsigned)port->sm;

	pio_sm_set_enabled(pio, sm, false);
	pio_sm_clear_fifos(pio, sm);
	pio_sm_restart(pio, sm);
	pio_sm_exec(pio, sm, pio_encode_jmp(port->offset));
	pio_sm_set_enabled(pio, sm, true);
}

void
ps2port_init(struct ps2port *port)
{
	*port = (struct ps2port){ .pio_block = -1, .sm = -1 };
}

bool
ps2port_running(const struct ps2port *port)
{
	return port->pio_block >= 0;
}

/*
 * Can `pio` see both pins? A block sees 32 GPIOs from its base, 0 or
 * 16. If these two are outside that, the base is moved -- which the SDK
 * only allows while the block holds no program, so a block someone else
 * is using (DVI on PIO 0 of the Waveshare board, PIO-USB's two) is
 * never moved under them: the call fails and the block is passed over.
 */
static bool
window_covers(PIO pio, unsigned clock_pin, unsigned data_pin)
{
	unsigned low = clock_pin < data_pin ? clock_pin : data_pin;
	unsigned high = clock_pin < data_pin ? data_pin : clock_pin;
	unsigned base = pio_get_gpio_base(pio);

	if (low >= base && high < base + PIO_WINDOW)
		return true;
	base = high >= PIO_WINDOW ? 16 : 0;
	if (low < base)
		return false;	/* 16 apart or more: no window has both */
	return pio_set_gpio_base(pio, base) == PICO_OK;
}

bool
ps2port_start(struct ps2port *port, unsigned clock_pin, unsigned data_pin,
    const uint8_t *pio_blocks, unsigned block_count)
{
	if (ps2port_running(port))
		return true;

	for (unsigned i = 0; i < block_count; i++) {
		PIO candidate = pio_get_instance(pio_blocks[i]);

		if (!window_covers(candidate, clock_pin, data_pin))
			continue;
		/*
		 * The clock is named relative to the data pin ("wait pin":
		 * an index into the state machine's input mapping, whose
		 * base is the data pin, wrapping within the block's 32-pin
		 * window), not as "wait gpio N". Both pins then go through
		 * the one mapping the SDK sets up from GPIO numbers, window
		 * and all. "wait gpio" with the window at GPIO 16-47 did not
		 * find GPIO 35 on hw2: it ran free (devlog 050).
		 */
		unsigned clock_index = (clock_pin - data_pin) & (PIO_WINDOW - 1);
		port->program[0] =
		    (uint16_t)pio_encode_wait_pin(true, clock_index);
		port->program[1] =
		    (uint16_t)pio_encode_wait_pin(false, clock_index);
		port->program[2] = (uint16_t)pio_encode_in(pio_pins, 1);

		pio_program_t program = program_of(port);
		if (!pio_can_add_program(candidate, &program))
			continue;
		int claimed = pio_claim_unused_sm(candidate, false);
		if (claimed < 0)
			continue;
		port->pio_block = (int8_t)pio_blocks[i];
		port->sm = (int8_t)claimed;
		port->offset = (uint8_t)pio_add_program(candidate, &program);
		break;
	}
	if (!ps2port_running(port))
		return false;
	port->clock_pin = (uint8_t)clock_pin;

	PIO pio = block_of(port);
	unsigned sm = (unsigned)port->sm;
	pio_sm_config config = pio_get_default_sm_config();
	sm_config_set_wrap(&config, port->offset,
	    port->offset + PROGRAM_WORDS - 1);
	sm_config_set_in_pins(&config, data_pin);
	sm_config_set_in_shift(&config, true, true, FRAME_BITS);
	sm_config_set_fifo_join(&config, PIO_FIFO_JOIN_RX);
	sm_config_set_clkdiv(&config,
	    (float)clock_get_hz(clk_sys) / (float)SM_HZ);
	/* Inputs only: the pins stay as the caller left them, and nothing
	 * here ever drives them. */
	pio_sm_init(pio, sm, port->offset, &config);
	pio_sm_set_enabled(pio, sm, true);
	return true;
}

/*
 * The board's own socket. Its pins have been nobody's until now, so
 * they are made inputs here: gpio_init gives them to SIO with the
 * output off (and, on the RP2350, takes the pad out of isolation and
 * turns its input on -- a PIO reads the pad whatever the function, but
 * only once that is done). They are never made outputs: the lines are
 * open-collector with pull-ups to 5 V on the board, so driving one high
 * would fight the keyboard. Internal pulls off: the board's are the
 * real ones, and an internal pull-down is erratum E9's way in.
 */
bool
ps2port_start_own(struct ps2port *port)
{
	if (machine.ps2.clk < 0 || machine.ps2.data < 0)
		return false;

	const unsigned pins[] = {
		(unsigned)machine.ps2.clk,
		(unsigned)machine.ps2.data,
	};
	for (unsigned i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
		gpio_init(pins[i]);
		gpio_disable_pulls(pins[i]);
	}
	return ps2port_start(port, pins[0], pins[1], &machine.ps2.pio, 1);
}

void
ps2port_stop(struct ps2port *port)
{
	if (!ps2port_running(port))
		return;

	PIO pio = block_of(port);
	pio_program_t program = program_of(port);

	pio_sm_set_enabled(pio, (unsigned)port->sm, false);
	pio_remove_program(pio, &program, port->offset);
	pio_sm_unclaim(pio, (unsigned)port->sm);
	port->pio_block = -1;
	port->sm = -1;
}

/*
 * Bad frame: wait (bounded) until the clock has idled high for IDLE_US,
 * i.e. we're between bytes, then start over. Bounded so a stuck-low
 * clock (unplugged with the pull-downs winning) can't hang the main loop.
 */
static void
resync(struct ps2port *port)
{
	absolute_time_t give_up = make_timeout_time_us(RESYNC_MAX_US);
	absolute_time_t high_since = get_absolute_time();

	while (!time_reached(give_up)) {
		if (!gpio_get(port->clock_pin))
			high_since = get_absolute_time();
		else if (absolute_time_diff_us(high_since,
		    get_absolute_time()) >= IDLE_US)
			break;
	}
	restart_sm(port);
}

bool
ps2port_read(struct ps2port *port, uint8_t *byte)
{
	if (!ps2port_running(port) ||
	    pio_sm_is_rx_fifo_empty(block_of(port), (unsigned)port->sm))
		return false;

	uint32_t frame = pio_sm_get(block_of(port), (unsigned)port->sm) >>
	    (32 - FRAME_BITS);
	uint32_t data = (frame >> 1) & 0xff;
	bool start = frame & 1;
	bool parity = (frame >> 9) & 1;
	bool stop = (frame >> 10) & 1;

	/* Odd parity: data bits plus the parity bit hold an odd count. */
	if (start || !stop ||
	    ((__builtin_popcount(data) + parity) & 1) == 0) {
		port->errors++;
		resync(port);
		return false;
	}
	*byte = (uint8_t)data;
	return true;
}

void
ps2port_restart(struct ps2port *port)
{
	if (ps2port_running(port))
		restart_sm(port);
}

const char *
ps2port_describe(const struct ps2port *port, unsigned data_pin, char *text,
    unsigned size)
{
	if (!ps2port_running(port)) {
		snprintf(text, size, "off");
		return text;
	}

	PIO pio = block_of(port);
	unsigned sm = (unsigned)port->sm;

	snprintf(text, size, "pio%d sm%u base %u pc %u fifo %u clk=%d "
	    "data=%d bad=%lu", port->pio_block, sm, pio_get_gpio_base(pio),
	    (unsigned)pio_sm_get_pc(pio, sm) - port->offset,
	    pio_sm_get_rx_fifo_level(pio, sm), gpio_get(port->clock_pin),
	    gpio_get(data_pin), (unsigned long)port->errors);
	return text;
}
