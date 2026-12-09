/*
 * ps2port.c — a PIO PS/2 port (see ps2port.h).
 *
 * Receiving. A PS/2 device frames each byte in 11 bits -- start (0),
 * eight data bits LSB first, odd parity, stop (1) -- and drives the
 * clock at 10-16.7 kHz. The data line is valid while the clock is low,
 * so a bit is sampled at each falling edge. Software can't do that from
 * a GPIO interrupt here: the render and USB IRQs sit at the top
 * priority and can hold off anything else for over 100 us, longer than
 * a clock's low half. A state machine doesn't care. The program is
 * three instructions, built with the SDK's pio_encode_* (no pioasm step
 * in this build):
 *
 *	R+0: wait 1 pin CLOCK	; clock idle or mid-bit: wait for high
 *	R+1: wait 0 pin CLOCK	; falling edge (CLOCK counted from DATA)
 *	R+2: in   pins, 1	; sample data (in_base = DATA)
 *	     (wrap R+0..R+2)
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
 * Sending (the board's own socket only; devlog 051). The host asks for
 * the bus by holding the clock low for at least 100 us, pulls data low
 * (the start bit) and lets the clock go. The device then makes the
 * clock, as always: the host puts a bit on the data line after each
 * falling edge and the device reads it on the rising one. Eight data
 * bits, odd parity, then the host lets data go (the stop bit) and the
 * device answers with one more clock pulse, data held low: its
 * acknowledge. The same timing argument applies, so the same state
 * machine does it, with eleven instructions ahead of the receiver that
 * fall through into it:
 *
 *	 0: set  pindirs, 0b10		; clock low: bus request
 *	 1: set  x, 9
 *	 2: jmp  x-- 2          [31]	; 10 x 32 cycles = 160 us
 *	 3: set  pindirs, 0b11		; data low as well: start bit
 *	 4: set  pindirs, 0b01  [31]	; clock let go; 16 us for it to rise
 *	 5: set  x, 9			; 8 data bits, parity, stop
 *	 6: wait 0 pin CLOCK		; the device's falling edge
 *	 7: out  pindirs, 1		; next bit
 *	 8: wait 1 pin CLOCK
 *	 9: jmp  x-- 6
 *	10: wait 0 pin CLOCK		; the acknowledge pulse: skipped,
 *	R = 11				; not sampled (see below)
 *
 * The lines are open-collector: "pindirs" is the only thing that ever
 * changes. The pins' output value is 0 and stays 0, so a 1 in pindirs
 * pulls a line low and a 0 lets the board's pull-up have it. That is
 * why the bits in the OSR are inverted (a 0 data bit is pindir 1), and
 * why the stop bit is simply a tenth "bit" of 1. `set` covers DATA and
 * the pin above it, so sending needs CLOCK = DATA + 1; both boards'
 * sockets are wired that way (machine.h).
 *
 * Falling into the receiver is the point of doing it in one program:
 * the device's answer starts within a millisecond or so of its
 * acknowledge, and the main loop can be away for 45 ms (a flash write).
 * With the CPU out of the hand-over the answer is never missed. The
 * acknowledge bit itself isn't read: the answer, or its absence, says
 * all that it would.
 *
 * The OSR is loaded without a TX FIFO, because the receiver wants both
 * FIFOs joined for itself (8 bytes of slack): the ten bits go in five
 * at a time through X and the ISR, with instructions executed directly
 * while the state machine is stopped (load_and_send).
 *
 * All state is in the caller's struct ps2port (ps2port.h): the board's
 * own socket and the USB port's fallback each have one. The program is
 * per port too, because its waits name the clock pin, as a distance
 * from the data pin.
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
#define RECEIVE_WORDS	3
#define SEND_WORDS	11
#define SEND_BITS	10	/* 8 data, parity, stop */
#define SM_HZ		2000000
#define IDLE_US		200	/* clock high this long: between frames */
#define RESYNC_MAX_US	3000	/* give up waiting, try anyway */
#define PIO_WINDOW	32	/* GPIOs a PIO block sees from its base */
/*
 * A device must start clocking a command in within 15 ms of the bus
 * request and be done 2 ms later. Past this, nobody is there, and the
 * data line we are holding low is let go.
 */
#define SEND_TIMEOUT_MS	25

/* `set pindirs` values: bit 0 is DATA, bit 1 is CLOCK; 1 pulls low. */
#define PULL_NEITHER	0b00u
#define PULL_DATA	0b01u
#define PULL_CLOCK	0b10u
#define PULL_BOTH	0b11u

static_assert(sizeof(((struct ps2port *)nullptr)->program) ==
    (SEND_WORDS + RECEIVE_WORDS) * sizeof(uint16_t));

/*
 * The SDK's view of a port's program, rebuilt whenever it is wanted:
 * pio_add_program and pio_remove_program only read it.
 */
static pio_program_t
program_of(const struct ps2port *port)
{
	return (pio_program_t){
		.instructions = port->program,
		.length = port->program_length,
		.origin = -1,
	};
}

static PIO
block_of(const struct ps2port *port)
{
	return pio_get_instance((unsigned)port->pio_block);
}

static uint32_t
ms_now(void)
{
	return to_ms_since_boot(get_absolute_time());
}

/*
 * Stop, forget any half-read frame (and anything waiting to be read),
 * and start again at the receiver, waiting for a start bit. On a port
 * that can send, both lines are let go first: this is also how a send
 * nobody answered is abandoned.
 */
static void
restart_sm(struct ps2port *port)
{
	PIO pio = block_of(port);
	unsigned sm = (unsigned)port->sm;

	pio_sm_set_enabled(pio, sm, false);
	pio_sm_clear_fifos(pio, sm);
	pio_sm_restart(pio, sm);
	if (port->can_send)
		pio_sm_exec(pio, sm, pio_encode_set(pio_pindirs, PULL_NEITHER));
	pio_sm_exec(pio, sm,
	    pio_encode_jmp(port->offset + port->receive_entry));
	pio_sm_set_enabled(pio, sm, true);
	port->sending = false;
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

/*
 * Write the port's program: the sender, if wanted, then the receiver
 * (the file's opening comment has the listing).
 *
 * The clock is named relative to the data pin ("wait pin": an index
 * into the state machine's input mapping, whose base is the data pin,
 * wrapping within the block's 32-pin window), not as "wait gpio N".
 * Both pins then go through the one mapping the SDK sets up from GPIO
 * numbers, window and all. "wait gpio" with the window at GPIO 16-47
 * did not find GPIO 35 on hw2: it ran free (devlog 050).
 */
static void
build_program(struct ps2port *port, unsigned clock_pin, unsigned data_pin,
    bool with_send)
{
	unsigned clock_index = (clock_pin - data_pin) & (PIO_WINDOW - 1);
	uint16_t wait_high = (uint16_t)pio_encode_wait_pin(true, clock_index);
	uint16_t wait_low = (uint16_t)pio_encode_wait_pin(false, clock_index);
	uint16_t *word = port->program;

	if (with_send) {
		*word++ = (uint16_t)pio_encode_set(pio_pindirs, PULL_CLOCK);
		*word++ = (uint16_t)pio_encode_set(pio_x, 9);
		*word++ = (uint16_t)(pio_encode_jmp_x_dec(2) |
		    pio_encode_delay(31));
		*word++ = (uint16_t)pio_encode_set(pio_pindirs, PULL_BOTH);
		*word++ = (uint16_t)(pio_encode_set(pio_pindirs, PULL_DATA) |
		    pio_encode_delay(31));
		*word++ = (uint16_t)pio_encode_set(pio_x, SEND_BITS - 1);
		*word++ = wait_low;
		*word++ = (uint16_t)pio_encode_out(pio_pindirs, 1);
		*word++ = wait_high;
		*word++ = (uint16_t)pio_encode_jmp_x_dec(6);
		*word++ = wait_low;
		static_assert(SEND_WORDS == 11);
	}
	port->receive_entry = (uint8_t)(word - port->program);
	*word++ = wait_high;
	*word++ = wait_low;
	*word++ = (uint16_t)pio_encode_in(pio_pins, 1);
	port->program_length = (uint8_t)(word - port->program);
	port->can_send = with_send;
}

/*
 * The two jumps inside the sender are absolute, and the SDK only
 * relocates them when it loads the program (pio_add_program adds the
 * offset to every JMP), so port->program keeps them program-relative:
 * good for pio_remove_program and for loading again.
 */
static bool
start(struct ps2port *port, unsigned clock_pin, unsigned data_pin,
    const uint8_t *pio_blocks, unsigned block_count, bool with_send)
{
	if (ps2port_running(port))
		return true;
	/* `set` reaches DATA and the pin above it (the opening comment). */
	if (with_send && clock_pin != data_pin + 1)
		return false;

	build_program(port, clock_pin, data_pin, with_send);
	pio_program_t program = program_of(port);

	for (unsigned i = 0; i < block_count; i++) {
		PIO candidate = pio_get_instance(pio_blocks[i]);

		if (!window_covers(candidate, clock_pin, data_pin))
			continue;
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
	port->data_pin = (uint8_t)data_pin;
	port->sending = false;

	PIO pio = block_of(port);
	unsigned sm = (unsigned)port->sm;
	unsigned receive = port->offset + port->receive_entry;
	pio_sm_config config = pio_get_default_sm_config();
	sm_config_set_wrap(&config, receive, receive + RECEIVE_WORDS - 1);
	sm_config_set_in_pins(&config, data_pin);
	sm_config_set_in_shift(&config, true, true, FRAME_BITS);
	sm_config_set_fifo_join(&config, PIO_FIFO_JOIN_RX);
	sm_config_set_clkdiv(&config,
	    (float)clock_get_hz(clk_sys) / (float)SM_HZ);
	if (with_send) {
		sm_config_set_set_pins(&config, data_pin, 2);
		sm_config_set_out_pins(&config, data_pin, 1);
		/* LSB first, no autopull: load_and_send fills the OSR. */
		sm_config_set_out_shift(&config, true, false, 32);
	}
	pio_sm_init(pio, sm, receive, &config);
	if (with_send) {
		/*
		 * Before the pins are the block's to drive: output value
		 * 0 and output enables off, said out loud rather than
		 * left to reset values. From here on only the enables
		 * move, so the worst this driver can do to a line is
		 * hold it low.
		 */
		pio_sm_exec(pio, sm, pio_encode_set(pio_pins, 0));
		pio_sm_exec(pio, sm, pio_encode_set(pio_pindirs, PULL_NEITHER));
		pio_gpio_init(pio, data_pin);
		pio_gpio_init(pio, clock_pin);
	}
	pio_sm_set_enabled(pio, sm, true);
	return true;
}

bool
ps2port_start(struct ps2port *port, unsigned clock_pin, unsigned data_pin,
    const uint8_t *pio_blocks, unsigned block_count)
{
	/* Receive only, and the pins stay as the caller left them. */
	return start(port, clock_pin, data_pin, pio_blocks, block_count,
	    false);
}

/*
 * The board's own socket. Its pins have been nobody's until now.
 * Internal pulls off: the board's pull-ups to 5 V are the real ones,
 * and an internal pull-down is erratum E9's way in. The pins then go to
 * the PIO block (start, above), which on the RP2350 also takes the pads
 * out of isolation and turns their inputs on.
 */
bool
ps2port_start_own(struct ps2port *port)
{
	if (machine.ps2.clk < 0 || machine.ps2.data < 0)
		return false;

	gpio_disable_pulls((unsigned)machine.ps2.clk);
	gpio_disable_pulls((unsigned)machine.ps2.data);
	return start(port, (unsigned)machine.ps2.clk,
	    (unsigned)machine.ps2.data, &machine.ps2.pio, 1, true);
}

void
ps2port_stop(struct ps2port *port)
{
	if (!ps2port_running(port))
		return;

	PIO pio = block_of(port);
	pio_program_t program = program_of(port);

	pio_sm_set_enabled(pio, (unsigned)port->sm, false);
	if (port->can_send)
		pio_sm_exec(pio, (unsigned)port->sm,
		    pio_encode_set(pio_pindirs, PULL_NEITHER));
	pio_remove_program(pio, &program, port->offset);
	pio_sm_unclaim(pio, (unsigned)port->sm);
	port->pio_block = -1;
	port->sm = -1;
	port->sending = false;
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

/*
 * Put the ten bits in the OSR and run the sender. The state machine is
 * stopped, and instructions written to it directly execute at once all
 * the same: X takes five bits at a time (all `set` can carry), the ISR
 * collects them from the top down (it shifts right), and from there
 * they go to the OSR, where 22 shifts bring them to the bottom, first
 * bit out at bit 0. The ISR is then emptied again for the receiver.
 * Two 5-bit `in`s stay under the 11-bit autopush, so nothing is pushed.
 */
static void
load_and_send(struct ps2port *port, uint32_t bits)
{
	PIO pio = block_of(port);
	unsigned sm = (unsigned)port->sm;

	pio_sm_set_enabled(pio, sm, false);
	pio_sm_restart(pio, sm);	/* a half-read frame is dropped */
	pio_sm_exec(pio, sm, pio_encode_set(pio_x, bits & 0x1f));
	pio_sm_exec(pio, sm, pio_encode_in(pio_x, 5));
	pio_sm_exec(pio, sm, pio_encode_set(pio_x, (bits >> 5) & 0x1f));
	pio_sm_exec(pio, sm, pio_encode_in(pio_x, 5));
	pio_sm_exec(pio, sm, pio_encode_mov(pio_osr, pio_isr));
	pio_sm_exec(pio, sm, pio_encode_out(pio_null, 32 - SEND_BITS));
	pio_sm_exec(pio, sm, pio_encode_mov(pio_isr, pio_null));
	pio_sm_exec(pio, sm, pio_encode_jmp(port->offset));
	pio_sm_set_enabled(pio, sm, true);
}

bool
ps2port_send(struct ps2port *port, uint8_t byte)
{
	if (!ps2port_running(port) || !port->can_send || port->sending)
		return false;
	/* A line low: the keyboard is mid-byte (or holding us off). */
	if (!gpio_get(port->clock_pin) || !gpio_get(port->data_pin))
		return false;

	/*
	 * As they go down the wire: data LSB first, the parity bit that
	 * makes the count of ones odd, a stop bit of 1. Inverted for
	 * pindirs, where 1 pulls the line low.
	 */
	uint32_t parity = (__builtin_popcount(byte) & 1) ? 0 : 1;
	uint32_t wire = byte | parity << 8 | 1u << 9;

	port->sending = true;
	port->send_started = ms_now();
	load_and_send(port, ~wire & ((1u << SEND_BITS) - 1));
	return true;
}

/*
 * Is the byte out? The state machine is past the sender once it has
 * seen the acknowledge pulse. True while it is still in there; a send
 * nobody clocked is abandoned here.
 */
static bool
still_sending(struct ps2port *port)
{
	unsigned pc = pio_sm_get_pc(block_of(port), (unsigned)port->sm);

	if (pc >= (unsigned)port->offset + port->receive_entry) {
		port->sending = false;
		port->sent++;
		return false;
	}
	if (ms_now() - port->send_started >= SEND_TIMEOUT_MS) {
		port->send_timeouts++;
		restart_sm(port);	/* lets the data line go */
		return false;
	}
	return true;
}

bool
ps2port_read(struct ps2port *port, uint8_t *byte)
{
	if (!ps2port_running(port))
		return false;
	if (port->sending && still_sending(port))
		return false;
	if (pio_sm_is_rx_fifo_empty(block_of(port), (unsigned)port->sm))
		return false;

	uint32_t frame = pio_sm_get(block_of(port), (unsigned)port->sm) >>
	    (32 - FRAME_BITS);
	uint32_t data = (frame >> 1) & 0xff;
	bool start_bit = frame & 1;
	bool parity = (frame >> 9) & 1;
	bool stop_bit = (frame >> 10) & 1;

	/* Odd parity: data bits plus the parity bit hold an odd count. */
	if (start_bit || !stop_bit ||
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
ps2port_describe(const struct ps2port *port, char *text, unsigned size)
{
	if (!ps2port_running(port)) {
		snprintf(text, size, "off");
		return text;
	}

	PIO pio = block_of(port);
	unsigned sm = (unsigned)port->sm;

	snprintf(text, size, "pio%d sm%u base %u pc %u fifo %u clk=%d "
	    "data=%d bad=%lu sent=%lu unclocked=%lu", port->pio_block, sm,
	    pio_get_gpio_base(pio),
	    (unsigned)pio_sm_get_pc(pio, sm) - port->offset,
	    pio_sm_get_rx_fifo_level(pio, sm), gpio_get(port->clock_pin),
	    gpio_get(port->data_pin), (unsigned long)port->errors,
	    (unsigned long)port->sent, (unsigned long)port->send_timeouts);
	return text;
}
