/*
 * video_hstx.c — DVI scanout on the RP2350's HSTX block (video.h).
 *
 * For boards whose TMDS pairs are on the HSTX pins, GPIO 12-19: the
 * RP2350 Pi Console (docs/plan-board-split.md, phase 3). HSTX is a
 * serialiser with a TMDS encoder in front of it, so unlike the PIO
 * driver (video.c) nothing here encodes: RGB565 pixels go into its FIFO
 * and three TMDS lanes come out.
 *
 *   core 0: scanline callback (the text renderer) -> RGB565 line, into
 *           a small ring of line buffers, from a doorbell IRQ. Exactly
 *           as in video.c, and so is everything the main loop sees:
 *           video_in_gap, the slice-and-yield safety valve, the stats.
 *   core 1: a DMA interrupt and nothing else. Once a scanline it takes
 *           the next line from the ring, copies it behind a short
 *           command header into one of three line buffers, and points a
 *           DMA channel at it.
 *   DMA:    three channels chained in a circle, each playing one whole
 *           scanline (commands, then pixels) into the HSTX FIFO.
 *
 * What a scanline is, to HSTX. The FIFO takes 32-bit words, and a word
 * is either a command or the data for the command before it:
 *
 *   RAW_REPEAT | n, symbols   send these 30 bits (one 10-bit TMDS
 *                             symbol a lane) n times: blanking, with
 *                             the sync state in the lane 0 symbol
 *   TMDS | n, pixels...       encode n pixels, taken from the words
 *                             that follow, two RGB565 pixels a word
 *
 * So a blank line is 6 words and a picture line is 7 plus width / 2.
 *
 * Why three channels and one buffer a line. pico-examples'
 * dvi_out_hstx_encoder uses two channels and plays the commands and the
 * pixels as separate transfers; the commands fit in the FIFO at once,
 * so the interrupt that reprograms the other channel has only as long
 * as the FIFO takes to make room, a few dozen cycles. Pimoroni's driver
 * (in Adafruit's DVI-HSTX library, MIT) plays a line as one transfer
 * and found that "using just 2 channels was insufficient to avoid
 * issues with the IRQ"; with three, the channel just reprogrammed isn't
 * needed for two more lines. That scheme is taken from there, the
 * register values from both (they agree), and the code is ours.
 *
 * Why copy, when DMA could read the ring. A line DMA is still reading
 * can't be handed back to the renderer, and with lines being dropped
 * (below) "which slots are in flight" stops being simple. The copy is
 * 320 words on a core with nothing else to do.
 *
 * Late lines. The PIO driver's core 1 waits for a line that isn't
 * ready, and libdvi fills in. An interrupt can't wait. So each ring
 * line carries its line number, and the interrupt takes the line it is
 * about to show or nothing: older lines are dropped, and if the ring
 * has nothing for this line the buffer keeps what it had (a line from
 * three lines up). The picture tears, `starved` counts it, and it never
 * shifts down the screen.
 *
 * Clocks. HSTX shifts two bits a clk_hstx cycle (it is DDR), and a TMDS
 * symbol is 10 bits, so clk_hstx is 5 x the pixel clock and the bit
 * clock is 2 x clk_hstx. We run sysclk at the bit clock, as the PIO
 * driver must, and clk_hstx at sysclk / 2: the modes, their clocks and
 * the per-line cycle budget (10 sysclk a pixel) are then the same on
 * both drivers. Nothing forces that here; it is the known-good choice
 * for a first driver, and a mode could run sysclk elsewhere later.
 *
 * Pins. Which HSTX output bit is which lane, and which leg of each pair
 * is positive, is the board's to say (machine.h): HSTX can put any lane
 * on any of its eight pins and invert any of them.
 *
 * Layering: hal. Compiled only where machine.h says VEETEE_VIDEO_HSTX.
 */
#include "video.h"

#include "machine.h"

#ifdef VEETEE_VIDEO_HSTX

#include <stdbool.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/resets.h"
#include "hardware/structs/busctrl.h"
#include "hardware/structs/hstx_ctrl.h"
#include "hardware/structs/hstx_fifo.h"
#include "hardware/structs/m33.h"
#include "hardware/structs/systick.h"
#include "hardware/structs/watchdog.h"
#include "hardware/sync.h"
#include "hardware/vreg.h"
#include "pico.h"
#include "pico/multicore.h"

#include "board.h"
#include "coldmem.h"
#include "video_modes.h"
#include "videomode.h"

static_assert(NUM_BANK0_GPIOS == 48, "RP2350B (48 GPIO) build required");

/* HSTX's pins are fixed in the silicon: output bit n is GPIO 12 + n. */
#define HSTX_FIRST_GPIO	12u
#define HSTX_PINS	8u
/* IO_BANK0 function select 0 on those pins (the SDK has no enum for it). */
#define HSTX_FUNCSEL	((gpio_function_t)IO_BANK0_GPIO12_CTRL_FUNCSEL_VALUE_HSTX_0)

/* Commands: the top four bits of a FIFO word's low 16; the count below. */
#define HSTX_CMD_RAW_REPEAT	(0x1u << 12)
#define HSTX_CMD_TMDS		(0x2u << 12)

/*
 * The four TMDS control symbols (DVI 1.0, 3.2.2). During blanking lane
 * 0 sends the one whose two bits are (vsync, hsync); lanes 1 and 2 send
 * 00. One FIFO word holds all three lanes' symbols, lane 0 lowest.
 */
#define TMDS_CTRL_00	0x354u
#define TMDS_CTRL_01	0x0abu
#define TMDS_CTRL_10	0x154u
#define TMDS_CTRL_11	0x2abu

#define RING_LINES	VIDEO_RING_LINES	/* power of two: index is a mask */
static_assert((RING_LINES & (RING_LINES - 1)) == 0);

/*
 * How far rendering runs ahead of the picture: the ring. The three line
 * buffers are filled from it only as each line comes due. So the next
 * frame's first LEAD_LINES are rendered at the end of this one, and the
 * render IRQ then waits out the vertical blanking interval: the "gap"
 * (video_in_gap).
 */
#define LEAD_LINES	RING_LINES
/* Set by the render IRQ after line LEAD_LINES - 1, cleared before line
 * LEAD_LINES; read by the main loop. Single writer, one byte. */
static volatile bool in_gap = true;

/* As in video.c: not doorbell 0, which the core's FIFO code may ring. */
#define VIDEO_DOORBELL	7

/*
 * A mode's timing: pixels and lines of front porch, sync and back porch
 * around the active picture, sync polarities (true: the pulse is high),
 * the TMDS bit clock (10 x the pixel clock), and the core voltage that
 * clock wants. Filled by video_init from lib/videomode's table, which
 * the PIO driver uses too: one resolution setting, one signal, on
 * either board.
 */
struct hstx_timing {
	uint16_t	 h_front, h_sync, h_back, h_active;
	uint16_t	 v_front, v_sync, v_back, v_active;
	bool		 h_positive, v_positive;
	uint32_t	 bit_clk_khz;
	enum vreg_voltage vreg;
};

/* The running mode; fixed after video_init. */
static unsigned active_width;
static unsigned active_height;
static unsigned line_budget;

static video_scanline_fn scanline_fn;
static void *scanline_ctx;

/*
 * Line ring. Producer: core 0 (IRQ). Consumer: core 1 (IRQ). ring_line
 * says which scanline each slot holds; written with the pixels, before
 * ring_head moves.
 */
static uint16_t ring[RING_LINES][VIDEO_MAX_WIDTH] __attribute__((aligned(4)));
static uint16_t ring_line[RING_LINES];
static volatile uint32_t ring_head;	/* lines produced, written by core 0 */
static volatile uint32_t ring_tail;	/* lines consumed, written by core 1 */
static unsigned produce_line;		/* core 0 only: next scanline index */

/*
 * Catching up. When core 1 finds no line for the row it is on, the
 * producer has lost its place: core 0 had interrupts masked for longer
 * than the ring lasts (a flash erase is ~45 ms, three frames). Left to
 * itself the producer would render every line it missed, in order, for
 * core 1 to throw each away; and that burst is long enough to trip the
 * slice valve below, which masks the render IRQ until the main loop
 * calls video_poll(). If the main loop is at that moment waiting for
 * the renderer to move (render_pause after a save in SET-UP), nothing
 * ever moves again. That hung every save-and-restart on this driver
 * until the watchdog bit (devlog 038).
 *
 * So core 1 says where it is instead, when the ring holds nothing it
 * can use now or soon (take_line): resync_row is a row a little ahead
 * of scanout, resync_wanted asks the producer to continue from there. Written by core 1, taken by core 0; the row is written before
 * the flag, and a stale row costs only another starved line and another
 * request.
 */
#define RESYNC_AHEAD	2		/* rows: time to render the first */
static volatile uint16_t resync_row;
static volatile bool resync_wanted;

/* Set by core 1 once it only waits for interrupts, all of it in SRAM
 * (tools/core1_audit.py checks that on every build). */
static volatile bool core1_in_ram_loop;

/* Per-frame statistics; each field has a single writer core. */
static volatile struct video_stats live_stats;
static uint32_t render_frame_total;	/* core 0 accumulators */
static uint32_t render_frame_max;

/* --- what DMA plays --------------------------------------------------- */

#define SCAN_CHANNELS	3u
#define BLANK_WORDS	6u	/* three (command, symbols) pairs */
#define HEADER_WORDS	7u	/* those, and the TMDS command */

/*
 * A blank line with vsync off, one with it on, and the three picture
 * lines: HEADER_WORDS of commands, then the pixels. All in SRAM (core 1
 * and DMA read them), filled in by video_init; core 1's IRQ rewrites
 * only the pixels of line_buf.
 */
static uint32_t blank_line[BLANK_WORDS];
static uint32_t vsync_line[BLANK_WORDS];
/*
 * Interlace (videomode.h, struct video_timing). The frame is two
 * fields; the second one's vertical sync starts and ends half way
 * along a line, and that is all a sink has to tell them apart. So two
 * more blank lines, with one more (command, symbols) pair each: the
 * line up to its middle in one sync state, the rest in the other.
 *
 *   field 1   v_blank lines of blanking (as a progressive frame's)
 *             active_height / 2 picture lines: rows 0, 2, 4...
 *   field 2   v_front blank lines
 *             half_in_line     sync begins at mid-line
 *             v_sync - 1 lines of sync
 *             half_out_line    sync ends at mid-line
 *             v_back blank lines
 *             active_height / 2 picture lines: rows 1, 3, 5...
 *
 * which is v_blank + 1 lines of blanking in field 2, and an odd number
 * of lines in the frame. field2_start is the frame line where field 2
 * begins; in a progressive mode it is v_total, never reached.
 */
#define HALF_WORDS	8u
static uint32_t half_in_line[HALF_WORDS];
static uint32_t half_out_line[HALF_WORDS];
static bool interlaced;
static unsigned field2_start;
static uint32_t line_buf[SCAN_CHANNELS][HEADER_WORDS + VIDEO_MAX_WIDTH / 2];

/* Core 1's IRQ only, after video_init: the frame's shape, where in it
 * the next line to be programmed is, and which channel gets it. */
static unsigned scan_channel[SCAN_CHANNELS];	/* DMA channel numbers */
static unsigned v_front, v_sync, v_blank, v_total;
static unsigned next_line;
static unsigned next_slot;
static unsigned picture_words;		/* HEADER_WORDS + width / 2 */

/* --- cycle counters ---------------------------------------------------
 * As in video.c: core 1 uses its SysTick (24-bit, counts down), core 0
 * the DWT cycle counter, since the Arduino core may own core 0's SysTick.
 */
static inline void
systick_counter_start(void)
{
	systick_hw->rvr = 0x00ffffff;
	systick_hw->cvr = 0;
	systick_hw->csr = 0x5;		/* CLKSOURCE = processor, ENABLE */
}

static inline uint32_t
systick_counter_now(void)
{
	return systick_hw->cvr;
}

static inline void
dwt_counter_start(void)
{
	m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
	m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
}

/* --- core 0: producer -------------------------------------------------
 * The same producer as video.c's, comment for comment, plus ring_line.
 * (Two copies until a second driver has shown what is really shared:
 * docs/plan-board-split.md, step 1c.)
 */

/*
 * Safety valve: one IRQ entry may spend at most SLICE_LINES line-times
 * rendering; past that it masks itself and returns, and video_poll() --
 * called from the main loop -- unmasks it. Overload then costs a torn
 * picture, never the board (video.c tells the story).
 */
#define SLICE_LINES	4
static uint32_t slice_cycles;		/* SLICE_LINES x the line period */
static unsigned bell_irq;
static volatile bool yielded;

/*
 * Render lines until the ring is full, or (`sliced`) the slice is used
 * up: returns false then. Called from the doorbell IRQ, and once
 * synchronously at init to prime the ring before scanout starts. Budget
 * a line: line_budget sysclk cycles, all of it this core's.
 */
static bool __not_in_flash_func(produce_lines)(bool sliced)
{
	uint32_t entry = m33_hw->dwt_cyccnt;

	while (ring_head - ring_tail < RING_LINES) {
		if (sliced && m33_hw->dwt_cyccnt - entry > slice_cycles)
			return false;
		if (resync_wanted) {
			/* Lost our place: go to where scanout is (above).
			 * The grid is being read wherever that is. */
			resync_wanted = false;
			__dmb();
			produce_line = resync_row;
			in_gap = false;
		}
		/* The grid is about to be read again: the gap is over. */
		if (produce_line == LEAD_LINES)
			in_gap = false;
		uint32_t start = m33_hw->dwt_cyccnt;
		unsigned slot = ring_head & (RING_LINES - 1);
#ifdef VEETEE_SERIAL_STATS
		/* Where the frame's longest pause between lines falls: the
		 * vertical blanking interval, seen from here. */
		static uint32_t last_start, longest_pause, longest_before;
		uint32_t pause = start - last_start;
		last_start = start;
		if (pause > longest_pause) {
			longest_pause = pause;
			longest_before = produce_line;
		}
		if (produce_line == active_height - 1) {
			live_stats.gap_line = longest_before;
			live_stats.gap_cycles = longest_pause;
			longest_pause = 0;
		}
#endif

		/*
		 * produce_line counts picture lines in the order they go
		 * out. Interlaced, that is not the order they are on the
		 * screen: the first half are the even rows, the second
		 * half the odd ones. Everything else here, and all of
		 * take_line, deals in the sending order and need not know.
		 */
		unsigned row = produce_line;

		if (interlaced) {
			unsigned half = active_height / 2;

			row = produce_line < half ? 2 * produce_line :
			    2 * (produce_line - half) + 1;
		}
		scanline_fn(ring[slot], row, scanline_ctx);
		ring_line[slot] = (uint16_t)produce_line;
		uint32_t spent = m33_hw->dwt_cyccnt - start;

		/* Pixels must be visible to core 1 before the index is. */
		__dmb();
		ring_head = ring_head + 1;

		render_frame_total += spent;
		if (spent > render_frame_max)
			render_frame_max = spent;
		/* The next frame's first LEAD_LINES are done: nothing reads
		 * the grid again until scanout reaches them, after the
		 * vertical blanking interval. */
		if (produce_line + 1 == LEAD_LINES)
			in_gap = true;
		if (++produce_line == active_height) {
			produce_line = 0;
			live_stats.avg_render_cycles = render_frame_total /
			    active_height;
			live_stats.max_render_cycles = render_frame_max;
			render_frame_total = 0;
			render_frame_max = 0;
		}
	}
	return true;
}

/*
 * Shared SIO_IRQ_BELL handler (all doorbells share one IRQ line); only
 * act on ours. Clear before producing, so a ring that arrives mid-loop
 * re-raises the IRQ instead of being lost.
 */
static void __not_in_flash_func(doorbell_irq)(void)
{
	if (!multicore_doorbell_is_set_current_core(VIDEO_DOORBELL))
		return;
	multicore_doorbell_clear_current_core(VIDEO_DOORBELL);
	/* Crash forensics (board.h): set while rendering, by alias store. */
	hw_set_bits(&watchdog_hw->scratch[4], BOARD_CRUMB_RENDER);
	if (!produce_lines(true)) {
		/* Mask (by register: the SDK call lives in flash). */
		m33_hw->nvic_icer[bell_irq / 32] = 1u << (bell_irq % 32);
		yielded = true;
		live_stats.yields = live_stats.yields + 1;
	}
	hw_clear_bits(&watchdog_hw->scratch[4], BOARD_CRUMB_RENDER);
}

void
video_set_priority(uint8_t priority)
{
	irq_set_priority(bell_irq, priority);
}

bool
video_in_gap(void)
{
	return in_gap;
}

/* Two stores the render IRQ must see together: masked for both. */
void
video_set_scanline(video_scanline_fn scanline, void *ctx)
{
	uint32_t saved = save_and_disable_interrupts();
	scanline_fn = scanline;
	scanline_ctx = ctx;
	restore_interrupts(saved);
}

void
video_poll(void)
{
	if (yielded) {
		yielded = false;
		/* A pending doorbell fires as soon as it's unmasked. */
		m33_hw->nvic_iser[bell_irq / 32] = 1u << (bell_irq % 32);
	}
}

/* --- core 1: consumer ------------------------------------------------- */

/*
 * Put scanline `row` into line buffer `slot`, if the ring has it.
 * Lines older than `row` are dropped (the file comment says why);
 * returns with the buffer untouched if nothing for `row` is there.
 * About 2 cycles a pixel for the copy.
 */
static inline void __attribute__((always_inline))
take_line(unsigned slot, unsigned row)
{
	uint32_t seq = ring_tail;
	uint32_t head = ring_head;

	__dmb();
	/*
	 * Skip what scanout has passed; stop at this row's line, or at a
	 * line still to come, which stays in the ring for its own row.
	 * "To come" is a short way ahead, counting round the end of the
	 * frame (lines 0.. wait in the ring through the last rows and the
	 * vertical blanking): the producer is never legitimately further
	 * ahead than the ring holds plus its resync lead.
	 *
	 * Dropping everything that wasn't `row`, future lines included,
	 * is what this did at first. That was harmless while the producer
	 * only ever counted up, and a livelock once it could jump: it
	 * jumped two rows ahead, the next row threw those lines away and
	 * asked for another jump, for ever (devlog 038's sequel: any save
	 * that didn't restart left a rolling, striped picture).
	 */
	bool found = false;
	while (seq != head) {
		unsigned line = ring_line[seq & (RING_LINES - 1)];
		unsigned ahead = line >= row ? line - row :
		    line + active_height - row;

		if (ahead == 0)
			found = true;
		if (ahead <= RING_LINES + RESYNC_AHEAD)
			break;
		seq++;
	}
	if (!found && seq != head) {
		/* Its line was never made, but later ones are waiting:
		 * the producer is in step again. Show this row stale. */
		live_stats.starved = live_stats.starved + 1;
	} else if (seq == head) {
		live_stats.starved = live_stats.starved + 1;
		/* Tell the producer where we are (resync_row, above). The
		 * frame's last rows aren't worth chasing: start the next. */
		resync_row = (uint16_t)(row + RESYNC_AHEAD < active_height ?
		    row + RESYNC_AHEAD : 0);
		__dmb();
		resync_wanted = true;
	} else {
		const uint32_t *from =
		    (const uint32_t *)ring[seq & (RING_LINES - 1)];
		uint32_t *to = &line_buf[slot][HEADER_WORDS];
		unsigned words = picture_words - HEADER_WORDS;

		for (unsigned i = 0; i < words; i++)
			to[i] = from[i];
		seq++;
	}
	/* Done reading the slots: hand them back, wake core 0. */
	__dmb();
	ring_tail = seq;
	multicore_doorbell_set_other_core(VIDEO_DOORBELL);
}

/*
 * Point line buffer/channel `slot` at the frame's next scanline. The
 * channel has just finished and won't be triggered again until the
 * other two have each played a line. Lines count from the start of the
 * vertical front porch: front porch, sync, back porch, picture.
 */
static inline void __attribute__((always_inline))
program_line(unsigned slot)
{
	dma_channel_hw_t *channel = &dma_hw->ch[scan_channel[slot]];
	unsigned line = next_line;
	/* Where we are in the field, how much of it is blanking, and the
	 * number (in sending order) of its first picture line. */
	bool second = line >= field2_start;
	unsigned in_field = second ? line - field2_start : line;
	unsigned blanking = second ? v_blank + 1 : v_blank;
	unsigned first = second ? active_height / 2 : 0;

	if (in_field < blanking) {
		const uint32_t *words = blank_line;
		unsigned count = BLANK_WORDS;

		if (in_field > v_front && in_field < v_front + v_sync) {
			words = vsync_line;
		} else if (in_field == v_front) {
			/* Field 2's sync begins half a line late. */
			words = second ? half_in_line : vsync_line;
			count = second ? HALF_WORDS : BLANK_WORDS;
		} else if (second && in_field == v_front + v_sync) {
			words = half_out_line;
			count = HALF_WORDS;
		}
		channel->read_addr = (uintptr_t)words;
		channel->transfer_count = count;
	} else {
		uint32_t start = systick_counter_now();

		take_line(slot, in_field - blanking + first);
		channel->read_addr = (uintptr_t)line_buf[slot];
		channel->transfer_count = picture_words;

		/* "Encode" in the stats: this driver's core 1 work a line. */
		static uint32_t frame_total, frame_max;
		uint32_t spent = (start - systick_counter_now()) & 0x00ffffff;
		frame_total += spent;
		if (spent > frame_max)
			frame_max = spent;
		if (line + 1 == v_total) {
			live_stats.max_encode_cycles = frame_max;
			live_stats.avg_encode_cycles = frame_total /
			    active_height;
			frame_total = 0;
			frame_max = 0;
			__dmb();
			live_stats.frames = live_stats.frames + 1;
		}
	}
	next_line = line + 1 == v_total ? 0 : line + 1;
}

/*
 * DMA_IRQ_1, core 1, the only interrupt enabled there: a channel has
 * played its line. They finish in order, so serve them in order; more
 * than one waiting means this interrupt was held off for a whole line,
 * which nothing on core 1 can do.
 */
static void __not_in_flash_func(scanout_irq)(void)
{
	for (;;) {
		uint32_t bit = 1u << scan_channel[next_slot];

		if ((dma_hw->ints1 & bit) == 0)
			break;
		dma_hw->ints1 = bit;
		program_line(next_slot);
		next_slot = next_slot + 1 == SCAN_CHANNELS ? 0 : next_slot + 1;
	}
}

/*
 * Core 1 entry: enable the interrupt here (NVIC enables are per core),
 * start the first channel, and sleep between interrupts for ever. Only
 * register writes: nothing here may call into flash.
 */
static void __not_in_flash_func(core1_scanout)(void)
{
	systick_counter_start();
	m33_hw->nvic_iser[DMA_IRQ_1 / 32] = 1u << (DMA_IRQ_1 % 32);
	dma_hw->multi_channel_trigger = 1u << scan_channel[0];
	core1_in_ram_loop = true;
	for (;;)
		__asm volatile ("wfi");
}

unsigned
video_width(void)
{
	return active_width;
}

unsigned
video_height(void)
{
	return active_height;
}

unsigned
video_line_budget(void)
{
	return line_budget;
}

/* --- setting up ------------------------------------------------------- */

/* The blanking symbols for a sync state, all three lanes in one word. */
static uint32_t
sync_word(const struct hstx_timing *timing, bool h_in_sync, bool v_in_sync)
{
	static const uint16_t control[4] = {
		TMDS_CTRL_00, TMDS_CTRL_01, TMDS_CTRL_10, TMDS_CTRL_11,
	};
	/* The wire level of each sync: the pulse's level while in it. */
	unsigned h_level = h_in_sync == timing->h_positive;
	unsigned v_level = v_in_sync == timing->v_positive;

	return control[v_level << 1 | h_level] | TMDS_CTRL_00 << 10 |
	    TMDS_CTRL_00 << 20;
}

/*
 * The commands of one scanline up to where the picture would start:
 * front porch, hsync, back porch. `tail_pixels` more of the back
 * porch's symbol follow it (the picture's width, on a blank line).
 */
static void
blanking_words(uint32_t *words, const struct hstx_timing *timing,
    bool v_in_sync, unsigned tail_pixels)
{
	words[0] = HSTX_CMD_RAW_REPEAT | timing->h_front;
	words[1] = sync_word(timing, false, v_in_sync);
	words[2] = HSTX_CMD_RAW_REPEAT | timing->h_sync;
	words[3] = sync_word(timing, true, v_in_sync);
	words[4] = HSTX_CMD_RAW_REPEAT | (timing->h_back + tail_pixels);
	words[5] = sync_word(timing, false, v_in_sync);
}

/*
 * HSTX itself. Values as in pico-examples' dvi_out_hstx_encoder and
 * Pimoroni's driver (which agree); the reasoning:
 *
 * CSR: shift the 30-bit output word right by 2 every clk_hstx cycle
 * (two bits a cycle, one on each clock edge), 5 times a word; the
 * clock outputs toggle every 5 cycles, so the TMDS clock is one period
 * a 10-bit symbol.
 *
 * EXPAND_SHIFT: a data word gives 2 pixels, 16 bits apart (RGB565, the
 * first pixel in the low half); a raw word is used whole, once.
 *
 * EXPAND_TMDS: where each lane's colour is in the pixel. HSTX rotates
 * the word right by ROT and encodes the top NBITS + 1 bits of the low
 * byte. Red is bits 15:11, 5 bits: right 8 puts bit 15 at bit 7. Green
 * is 10:5, 6 bits: right 3. Blue is 4:0, 5 bits: right 29 (that is,
 * left 3). Lane 0 is blue, as DVI has it.
 */
static void
hstx_configure(void)
{
	reset_block(RESETS_RESET_HSTX_BITS);
	unreset_block_wait(RESETS_RESET_HSTX_BITS);

	hstx_ctrl_hw->expand_tmds =
	    4u << HSTX_CTRL_EXPAND_TMDS_L2_NBITS_LSB |
	    8u << HSTX_CTRL_EXPAND_TMDS_L2_ROT_LSB |
	    5u << HSTX_CTRL_EXPAND_TMDS_L1_NBITS_LSB |
	    3u << HSTX_CTRL_EXPAND_TMDS_L1_ROT_LSB |
	    4u << HSTX_CTRL_EXPAND_TMDS_L0_NBITS_LSB |
	    29u << HSTX_CTRL_EXPAND_TMDS_L0_ROT_LSB;
	hstx_ctrl_hw->expand_shift =
	    2u << HSTX_CTRL_EXPAND_SHIFT_ENC_N_SHIFTS_LSB |
	    16u << HSTX_CTRL_EXPAND_SHIFT_ENC_SHIFT_LSB |
	    1u << HSTX_CTRL_EXPAND_SHIFT_RAW_N_SHIFTS_LSB |
	    0u << HSTX_CTRL_EXPAND_SHIFT_RAW_SHIFT_LSB;
	hstx_ctrl_hw->csr = 0;
	hstx_ctrl_hw->csr = HSTX_CTRL_CSR_EXPAND_EN_BITS |
	    5u << HSTX_CTRL_CSR_CLKDIV_LSB |
	    5u << HSTX_CTRL_CSR_N_SHIFTS_LSB |
	    2u << HSTX_CTRL_CSR_SHIFT_LSB |
	    HSTX_CTRL_CSR_EN_BITS;

	/*
	 * Pins. Each output bit picks which two bits of the shifting
	 * word it sends, one on each clock edge: lane n's symbol is bits
	 * 10n .. 10n + 9, and the word moves right by 2 a cycle, so bit
	 * 10n is the symbol's current bit on the first edge and 10n + 1
	 * on the second. The other leg of a pair is the same, inverted.
	 * A pair is two neighbouring bits, so the other leg is `bit ^ 1`
	 * whichever of them the board made positive.
	 */
	unsigned clock_bit = machine.hstx.clk_p_bit;
	hstx_ctrl_hw->bit[clock_bit] = HSTX_CTRL_BIT0_CLK_BITS;
	hstx_ctrl_hw->bit[clock_bit ^ 1u] = HSTX_CTRL_BIT0_CLK_BITS |
	    HSTX_CTRL_BIT0_INV_BITS;
	for (unsigned lane = 0; lane < 3; lane++) {
		unsigned bit = machine.hstx.lane_p_bit[lane];
		uint32_t select =
		    (lane * 10u) << HSTX_CTRL_BIT0_SEL_P_LSB |
		    (lane * 10u + 1u) << HSTX_CTRL_BIT0_SEL_N_LSB;

		hstx_ctrl_hw->bit[bit] = select;
		hstx_ctrl_hw->bit[bit ^ 1u] = select |
		    HSTX_CTRL_BIT0_INV_BITS;
	}
	for (unsigned pin = 0; pin < HSTX_PINS; pin++)
		gpio_set_function(HSTX_FIRST_GPIO + pin, HSTX_FUNCSEL);
}

/*
 * Three DMA channels in a circle, each ending by triggering the next,
 * all paced by the HSTX FIFO. Programmed with the frame's first three
 * lines; core 1 starts the first.
 */
static void
dma_configure(void)
{
	uint32_t interrupts = 0;

	for (unsigned slot = 0; slot < SCAN_CHANNELS; slot++)
		scan_channel[slot] = (unsigned)dma_claim_unused_channel(true);
	for (unsigned slot = 0; slot < SCAN_CHANNELS; slot++) {
		dma_channel_config config =
		    dma_channel_get_default_config(scan_channel[slot]);

		channel_config_set_transfer_data_size(&config, DMA_SIZE_32);
		channel_config_set_read_increment(&config, true);
		channel_config_set_write_increment(&config, false);
		channel_config_set_dreq(&config, DREQ_HSTX);
		channel_config_set_chain_to(&config,
		    scan_channel[(slot + 1) % SCAN_CHANNELS]);
		dma_channel_configure(scan_channel[slot], &config,
		    &hstx_fifo_hw->fifo, blank_line, BLANK_WORDS, false);
		interrupts |= 1u << scan_channel[slot];
	}
	next_line = 0;
	for (unsigned slot = 0; slot < SCAN_CHANNELS; slot++)
		program_line(slot);
	next_slot = 0;

	/*
	 * The handler goes in the vector table from here (the table is
	 * shared, and irq_set_exclusive_handler is in flash); only core 1
	 * enables the interrupt (core1_scanout).
	 */
	dma_hw->ints1 = interrupts;
	hw_set_bits(&dma_hw->inte1, interrupts);
	irq_set_exclusive_handler(DMA_IRQ_1, scanout_irq);
}

/*
 * Core voltage for a bit clock (= sysclk), after PicoDVI's notes: 1.20 V
 * to 300 MHz, 1.25 V to 330, 1.30 V above ("slower silicon may need the
 * full 1.3" at 372, so we take it). 1.30 V is the most the RP2350's
 * regulator gives without unlocking.
 */
static enum vreg_voltage
vreg_for(uint32_t bit_clk_khz)
{
	if (bit_clk_khz <= 300'000)
		return VREG_VOLTAGE_1_20;
	if (bit_clk_khz <= 330'000)
		return VREG_VOLTAGE_1_25;
	return VREG_VOLTAGE_1_30;
}

void
video_init(unsigned mode, video_scanline_fn scanline, void *ctx)
{
	/*
	 * The mode's timing (lib/videomode: the fixed table, or one made
	 * for the monitor), copied into RAM with its core voltage. An
	 * empty slot or a wild id has none: the mode every sink takes.
	 */
	static struct hstx_timing running;
	const struct video_timing *made = video_mode_timing(mode);

	if (made == nullptr)
		made = video_mode_timing(VIDEO_MODE_640x480);
	running = (struct hstx_timing){
		made->h_front, made->h_sync, made->h_back, made->h_active,
		made->v_front, made->v_sync, made->v_back, made->v_active,
		made->h_positive, made->v_positive, made->bit_clk_khz,
		vreg_for(made->bit_clk_khz),
	};
	const struct hstx_timing *timing = &running;

	scanline_fn = scanline;
	scanline_ctx = ctx;
	active_width = timing->h_active;
	active_height = timing->v_active;
	/* sysclk = TMDS bit clock: one line is 10 sysclk per pixel clock. */
	line_budget = 10u * (timing->h_front + timing->h_sync +
	    timing->h_back + timing->h_active);
	v_front = timing->v_front;
	v_sync = timing->v_sync;
	v_blank = timing->v_front + timing->v_sync + timing->v_back;
	v_total = v_blank + timing->v_active;
	interlaced = made->interlaced;
	field2_start = v_total;		/* progressive: there is no field 2 */
	if (interlaced) {
		field2_start = v_blank + timing->v_active / 2;
		v_total = video_timing_frame_lines(made);
	}
	picture_words = HEADER_WORDS + active_width / 2;

	/*
	 * Order matters when speeding up, exactly as in video.c: voltage
	 * first (and let it settle), then a flash timing that's valid at
	 * every clock the switch passes through (board.h), then the clock,
	 * then the final flash timing.
	 */
	uint32_t sys_hz = timing->bit_clk_khz * 1000u;
	vreg_set_voltage(timing->vreg);
	busy_wait_ms(10);
	board_flash_timing_transition(sys_hz > clock_get_hz(clk_sys) ?
	    sys_hz : clock_get_hz(clk_sys));
	if (clock_get_hz(clk_sys) != sys_hz &&
	    !set_sys_clock_khz(timing->bit_clk_khz, false))
		panic("video: cannot reach %lu kHz sysclk",
		    (unsigned long)timing->bit_clk_khz);
	board_flash_timing(sys_hz);	/* now exactly right for the new clock */
	coldmem_retime();		/* and the PSRAM's, if there is one */
	/* clk_hstx: half the bit clock, since HSTX sends on both edges. */
	if (!clock_configure(clk_hstx, 0,
	    CLOCKS_CLK_HSTX_CTRL_AUXSRC_VALUE_CLK_SYS, sys_hz, sys_hz / 2))
		panic("video: cannot set clk_hstx");

	blanking_words(blank_line, timing, false, active_width);
	blanking_words(vsync_line, timing, true, active_width);
	/*
	 * The half lines: the usual start of a line, then the back porch
	 * and picture width as two runs, split where the line is half
	 * over. (A line here starts at its front porch, and so does the
	 * sync of a whole vsync_line: the half is measured from there
	 * too, so the two fields' syncs are exactly half a line apart.)
	 */
	unsigned h_total = timing->h_front + timing->h_sync + timing->h_back +
	    timing->h_active;
	unsigned before = h_total / 2 - timing->h_front - timing->h_sync;

	blanking_words(half_in_line, timing, false, 0);
	half_in_line[4] = HSTX_CMD_RAW_REPEAT | before;
	half_in_line[6] = HSTX_CMD_RAW_REPEAT | (h_total - h_total / 2);
	half_in_line[7] = sync_word(timing, false, true);
	blanking_words(half_out_line, timing, true, 0);
	half_out_line[4] = HSTX_CMD_RAW_REPEAT | before;
	half_out_line[6] = HSTX_CMD_RAW_REPEAT | (h_total - h_total / 2);
	half_out_line[7] = sync_word(timing, false, false);
	for (unsigned slot = 0; slot < SCAN_CHANNELS; slot++) {
		blanking_words(line_buf[slot], timing, false, 0);
		line_buf[slot][HEADER_WORDS - 1] = HSTX_CMD_TMDS |
		    active_width;
	}

	/* Prime the ring, then let core 1's doorbells drive core 0. */
	dwt_counter_start();
	produce_lines(false);
	slice_cycles = SLICE_LINES * video_line_budget();
	multicore_doorbell_claim(VIDEO_DOORBELL, 0b11);
	bell_irq = multicore_doorbell_irq_num(VIDEO_DOORBELL);
	irq_add_shared_handler(bell_irq, doorbell_irq,
	    PICO_SHARED_IRQ_HANDLER_HIGHEST_ORDER_PRIORITY);
	irq_set_priority(bell_irq, PICO_HIGHEST_IRQ_PRIORITY);
	irq_set_enabled(bell_irq, true);

	hstx_configure();
	dma_configure();
	/*
	 * The scanout DMA must never wait behind a processor for the bus:
	 * an HSTX FIFO that runs dry is a glitch on the wire. (The PIO
	 * driver gives core 1 this priority instead; its DMA has slack.)
	 */
	hw_set_bits(&busctrl_hw->priority, BUSCTRL_BUS_PRIORITY_DMA_W_BITS |
	    BUSCTRL_BUS_PRIORITY_DMA_R_BITS);
	multicore_launch_core1(core1_scanout);
}

void
video_get_stats(struct video_stats *out)
{
	uint32_t frames;

	/* Re-read until a frame boundary didn't land mid-copy. */
	do {
		frames = live_stats.frames;
		__dmb();
		out->avg_encode_cycles = live_stats.avg_encode_cycles;
		out->max_encode_cycles = live_stats.max_encode_cycles;
		out->avg_render_cycles = live_stats.avg_render_cycles;
		out->max_render_cycles = live_stats.max_render_cycles;
		out->starved = live_stats.starved;
		out->yields = live_stats.yields;
		out->gap_line = live_stats.gap_line;
		out->gap_cycles = live_stats.gap_cycles;
		__dmb();
	} while (frames != live_stats.frames);
	out->frames = frames;
}

bool
video_flash_safe(void)
{
	return core1_in_ram_loop;
}

bool
video_can_interlace(void)
{
	return true;
}

#endif /* VEETEE_VIDEO_HSTX */
