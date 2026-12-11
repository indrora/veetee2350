/*
 * board.c — board-level helpers implemented in C (see board.h).
 */
#include "board.h"

#include <malloc.h>

#include "hardware/structs/powman.h"
#include "hardware/structs/qmi.h"
#include "hardware/structs/timer.h"
#include "hardware/sync.h"
#include "hardware/timer.h"
#include "hardware/watchdog.h"
#include "hardware/exception.h"
#include "hardware/gpio.h"
#include "build.h"
#include "machine.h"
#include "pico.h"

/*
 * Formula from arduino-pico's PSRAM setup, applied to flash: the divider
 * keeps the flash clock at or under 133 MHz, and the sample point
 * (RXDELAY, in half-sysclk cycles) moves one later above 100 MHz. At
 * 252 MHz it gives the values PicoDVI's RP2350 demos use (clkdiv 2,
 * rxdelay 3); at 372 MHz, clkdiv 3 (124 MHz) and rxdelay 4.
 *
 * Interrupts are masked inside so it's safe to call with them on, but
 * callers that already masked them (flashcfg_write) can call it too.
 */
void __no_inline_not_in_flash_func(board_flash_timing)(uint32_t sys_hz)
{
	const uint32_t max_flash_hz = 133000000;
	uint32_t divider = (sys_hz + max_flash_hz - 1) / max_flash_hz;
	if (divider < 2)
		divider = 2;
	uint32_t rxdelay = divider + (sys_hz / divider > 100000000 ? 1 : 0);

	uint32_t saved = save_and_disable_interrupts();
	hw_write_masked(&qmi_hw->m[0].timing,
	    divider << QMI_M0_TIMING_CLKDIV_LSB |
	    rxdelay << QMI_M0_TIMING_RXDELAY_LSB,
	    QMI_M0_TIMING_CLKDIV_BITS | QMI_M0_TIMING_RXDELAY_BITS);
	restore_interrupts(saved);
}

#include "hardware/structs/watchdog.h"

/*
 * Watchdog scratch registers, which survive a watchdog reset:
 *
 *   [0]  BOOT_MAGIC: the rest is ours, not left over from power-on
 *   [1]  crashes in a row (CRASH_COUNT), FAULT_VALID, HANG_VALID, and
 *        a value handed across one deliberate restart (TRIAL_VALID,
 *        TRIAL_VALUE: board_reboot_trying). The boot that gets the
 *        value keeps it there with TRIAL_RUNNING, so that the boot
 *        after a trial that died can say what was being tried;
 *        TRIAL_WHY is how it ended when it ended on purpose
 *        (board_trial_fail)
 *   [2]  PC of the HardFault, or sampled inside the hang
 *   [3]  LR, likewise
 *   [4]  breadcrumbs (board.h, BOARD_CRUMB_*)
 *   [5..7] HardFault debug aid: r0, r2, r5
 *
 * The SDK's watchdog_reboot uses [4..7] only to reboot into a given PC,
 * which we never do (board_reboot passes 0, and it zeroes [4]). The
 * bootrom acts on [4] only if it holds 0xb007c0d3; a crumb never does.
 *
 * Telling a time-out from a restart somebody asked for. The SDK does it
 * with [4]: watchdog_enable puts a magic word there (0x6ab73121), every
 * deliberate restart overwrites it (the SDK's with 0, the bootrom's
 * with its own), and watchdog_enable_caused_reboot() wants the word
 * back whole. We can't use that: the crumbs live in [4]'s low bits, so
 * since they went in (devlog 033) the word never came back whole, no
 * time-out was ever seen as one and the crash count never left zero
 * (found in devlog 046). So we keep the SDK's idea and only its top
 * half: [4] is CRUMB_MARK in the high 16 bits and crumbs in the low
 * ones. The mark is the top half of the SDK's own word, so its
 * watchdog_enable leaves it right; a deliberate restart still wipes it.
 */
#define CRUMB_MARK	0x6ab70000u
#define CRUMB_MARK_MASK	0xffff0000u
#define BOOT_MAGIC	0x56544254u	/* "VTBT" */
#define WATCHDOG_MS	8000
#define FAULT_VALID	0x80000000u
#define HANG_VALID	0x40000000u
#define TRIAL_VALID	0x20000000u
#define TRIAL_VALUE	0x1f000000u
#define TRIAL_SHIFT	24
#define TRIAL_RUNNING	0x00800000u
#define TRIAL_WHY	0x00300000u	/* enum board_trial_end */
#define TRIAL_WHY_SHIFT	20
#define CRASH_COUNT	0x0000ffffu

static int boot_trial = -1;	/* board_boot_trial() */
static int failed_trial = -1;	/* board_boot_trial_failed() */
static enum board_trial_end failed_why = BOARD_TRIAL_FINE;

/*
 * HardFault: record where it happened, then spin until the watchdog resets
 * us. Overrides the SDK's weak isr_hardfault. The exception frame is on
 * whichever stack was active (EXC_RETURN bit 2 says which).
 */
void __attribute__((used)) __not_in_flash_func(hardfault_record)(
    const uint32_t *frame, uint32_t r5)
{
	watchdog_hw->scratch[2] = frame[6];	/* stacked PC */
	watchdog_hw->scratch[3] = frame[5];	/* stacked LR */
	watchdog_hw->scratch[5] = frame[0];
	watchdog_hw->scratch[6] = frame[2];
	watchdog_hw->scratch[7] = r5;
	watchdog_hw->scratch[1] = (watchdog_hw->scratch[1] & ~HANG_VALID) |
	    FAULT_VALID;
	for (;;)
		;
}

void __attribute__((naked)) __not_in_flash_func(isr_hardfault)(void)
{
	__asm volatile(
	    "tst lr, #4\n"
	    "ite eq\n"
	    "mrseq r0, msp\n"
	    "mrsne r0, psp\n"
	    "mov r1, r5\n"
	    "b hardfault_record\n");
}

/* What board_boot_begin found from the previous boot. */
static struct board_crash last_crash;

bool
board_last_fault(uint32_t *pc, uint32_t *lr)
{
	*pc = last_crash.pc;
	*lr = last_crash.lr;
	return last_crash.kind == BOARD_CRASH_FAULT;
}

bool
board_last_crash(struct board_crash *out)
{
	*out = last_crash;
	return last_crash.kind != BOARD_CRASH_NONE;
}

/*
 * The self-test (board.h). The arithmetic's answer was worked out on
 * another machine (the same loop, compiled for the host): it is not
 * something this chip told us about itself. The seed is volatile so
 * the compiler can't do the sum for us.
 */
#define SELFTEST_ROUNDS		50000u
#define SELFTEST_ANSWER		0x7d0310fbu
#define SELFTEST_RAM_WORDS	256u
#define SELFTEST_FLASH_WORDS	4096u	/* 16 KiB: the image is far bigger */

static uint32_t selftest_flash_reference;

/* Through the uncached alias: every word comes over the QSPI bus. */
static uint32_t
selftest_flash_sum(void)
{
	const volatile uint32_t *word =
	    (const volatile uint32_t *)XIP_NOCACHE_NOALLOC_BASE;
	uint32_t hash = 0x811c9dc5u;

	for (uint32_t i = 0; i < SELFTEST_FLASH_WORDS; i++)
		hash = ((hash << 5) | (hash >> 27)) ^ word[i];
	return hash;
}

bool
board_selftest(void)
{
	static volatile uint32_t seed = 0x12345678u;
	static volatile uint32_t ram[SELFTEST_RAM_WORDS];
	uint32_t value = seed;

	for (uint32_t i = 0; i < SELFTEST_ROUNDS; i++) {
		value = value * 1664525u + 1013904223u;
		value ^= value >> 13;
		value += value / ((i & 7u) + 3u);
	}
	if (value != SELFTEST_ANSWER)
		return false;
	for (uint32_t i = 0; i < SELFTEST_RAM_WORDS; i++)
		ram[i] = (i * 0x9e3779b9u) ^ value;
	for (uint32_t i = 0; i < SELFTEST_RAM_WORDS; i++)
		if (ram[i] != ((i * 0x9e3779b9u) ^ value))
			return false;
	return selftest_flash_sum() == selftest_flash_reference;
}

void
board_watchdog_alert(bool on)
{
	/*
	 * Enabling again reloads the counter with the new time. It also
	 * writes the SDK's word over the crumbs (above): put them back.
	 * An interrupt in between sets its bit and clears it again before
	 * we resume, so what was true before the call is true after.
	 */
	uint32_t crumbs = watchdog_hw->scratch[4];

	watchdog_enable(on ? BOARD_ALERT_MS : WATCHDOG_MS, true);
	watchdog_hw->scratch[4] = crumbs;
}

unsigned
board_boot_begin(void)
{
	bool ours = watchdog_hw->scratch[0] == BOOT_MAGIC;
	/* A watchdog reset, and nobody wiped the mark: nobody asked. */
	bool timed_out = watchdog_hw->reason != 0 &&
	    (watchdog_hw->scratch[4] & CRUMB_MARK_MASK) == CRUMB_MARK;
	uint32_t flags = watchdog_hw->scratch[1];
	unsigned crashes = 0;

	if (ours && (flags & FAULT_VALID))
		last_crash.kind = BOARD_CRASH_FAULT;
	else if (ours && timed_out && (flags & HANG_VALID))
		last_crash.kind = BOARD_CRASH_HANG;
	else if (ours && timed_out)
		last_crash.kind = BOARD_CRASH_WATCHDOG;
	if (last_crash.kind != BOARD_CRASH_NONE) {
		last_crash.crumbs = watchdog_hw->scratch[4] & ~CRUMB_MARK_MASK;
		if (last_crash.kind != BOARD_CRASH_WATCHDOG) {
			last_crash.pc = watchdog_hw->scratch[2];
			last_crash.lr = watchdog_hw->scratch[3];
		}
	}

	if (timed_out && ours)
		crashes = (flags & CRASH_COUNT) + 1;
	/*
	 * The last boot was trying something and didn't get to say it was
	 * done (board_trial_over): it hung, faulted, or gave up on purpose
	 * (board_trial_fail; a plain board_reboot is "no thanks" and leaves
	 * TRIAL_WHY at 0). That is what a trial is for, so it is reported
	 * as a failed trial and not held against the board: two modes this
	 * chip can't do, tried one after the other, must not look like two
	 * bad boots and put the session on factory defaults.
	 */
	if (ours && (flags & TRIAL_RUNNING)) {
		enum board_trial_end why = (enum board_trial_end)
		    ((flags & TRIAL_WHY) >> TRIAL_WHY_SHIFT);

		if (why == BOARD_TRIAL_FINE &&
		    (timed_out || (flags & FAULT_VALID)))
			why = BOARD_TRIAL_CRASHED;
		if (why != BOARD_TRIAL_FINE) {
			failed_trial = (int)((flags & TRIAL_VALUE) >>
			    TRIAL_SHIFT);
			failed_why = why;
			crashes = flags & CRASH_COUNT;
		}
	}
	/*
	 * Only from a restart we asked for. After a watchdog time-out the
	 * value is stale at best, and at worst it is the very thing that
	 * hung us. Rewriting [1] below forgets it either way: one boot.
	 */
	if (ours && !timed_out && (flags & TRIAL_VALID))
		boot_trial = (int)((flags & TRIAL_VALUE) >> TRIAL_SHIFT);
	watchdog_hw->scratch[0] = BOOT_MAGIC;
	watchdog_hw->scratch[1] = crashes;
	if (boot_trial >= 0)
		watchdog_hw->scratch[1] |= TRIAL_RUNNING |
		    ((uint32_t)boot_trial << TRIAL_SHIFT);
	watchdog_enable(WATCHDOG_MS, true);
	watchdog_hw->scratch[4] = CRUMB_MARK;	/* no crumbs yet */
	/* While the clock is still the one the chip booted on. */
	selftest_flash_reference = selftest_flash_sum();
	return crashes;
}

int
board_boot_trial(void)
{
	return boot_trial;
}

int
board_boot_trial_failed(enum board_trial_end *why)
{
	if (why != nullptr)
		*why = failed_why;
	return failed_trial;
}

void
board_trial_over(void)
{
	hw_clear_bits(&watchdog_hw->scratch[1], TRIAL_RUNNING | TRIAL_WHY);
}

void
board_trial_fail(enum board_trial_end why)
{
	hw_write_masked(&watchdog_hw->scratch[1],
	    (uint32_t)why << TRIAL_WHY_SHIFT, TRIAL_WHY);
	board_reboot();
}

void
board_boot_ok(void)
{
	/* The count only: a hang sample being taken right now must stay. */
	hw_clear_bits(&watchdog_hw->scratch[1], CRASH_COUNT);
}

/*
 * Fed: the watchdog, and the hang catcher's count of feeds (it only
 * needs to see the number move).
 */
static volatile uint32_t feeds;

void
board_watchdog_feed(void)
{
	watchdog_update();
	feeds = feeds + 1;
}

/*
 * Main loop's stage, into the crumb's low byte. A read-modify-write,
 * but a safe one: the IRQ bits it could race with are set *and* cleared
 * inside one IRQ, which runs to completion before this code resumes, so
 * what it writes back is what's true.
 */
void
board_stage(uint8_t stage)
{
	uint32_t crumbs = watchdog_hw->scratch[4];
	watchdog_hw->scratch[4] = (crumbs & ~BOARD_CRUMB_STAGE) | stage;
	/* (The mark in the top half rides along: see the scratch map.) */
}

/*
 * The hang catcher (board.h). A TIMER0 alarm, claimed from the SDK so
 * nothing else takes it, but never given an SDK callback: its interrupt
 * is NOT enabled in the NVIC, only routed to the NMI through the M33
 * EPPB's NMI mask (RP2350 datasheet, "NMI"). The alarm fires every
 * CATCHER_TICK_US; the NMI handler acknowledges it, re-arms it, and
 * checks `feeds`.
 *
 * The NMI preempts everything, interrupts-off sections included, so it
 * must touch nothing a preempted context could be halfway through: it
 * reads `feeds` and writes timer and watchdog registers, nothing else.
 * And it runs from RAM, because it can land while flash is being written
 * (flashcfg_write), when XIP is off.
 */
#if VEETEE_DEBUG_BUILD
#include "hardware/structs/m33_eppb.h"
#include "hardware/timer.h"

#define CATCHER_TICK_US	250000
#define HANG_MS		5000	/* well before WATCHDOG_MS */

static int catcher_alarm = -1;

void __attribute__((used)) __not_in_flash_func(hang_sample)(
    const uint32_t *frame)
{
	static uint32_t seen_feeds, stalled_ticks;

	timer_hw->intr = 1u << catcher_alarm;	/* acknowledge */
	timer_hw->alarm[catcher_alarm] = timer_hw->timerawl + CATCHER_TICK_US;
	if (feeds != seen_feeds) {
		seen_feeds = feeds;
		stalled_ticks = 0;
		return;
	}
	if (++stalled_ticks < HANG_MS * 1000u / CATCHER_TICK_US)
		return;
	/* A HardFault already recorded where it happened, and is now
	 * spinning for the watchdog: sampling that spin loop would
	 * overwrite the real PC (it did, devlog 033). */
	if (watchdog_hw->scratch[1] & FAULT_VALID)
		return;
	/* Hung: keep sampling, so the last one before the bite is kept. */
	watchdog_hw->scratch[2] = frame[6];	/* stacked PC */
	watchdog_hw->scratch[3] = frame[5];	/* stacked LR */
	hw_set_bits(&watchdog_hw->scratch[1], HANG_VALID);
}

static void __attribute__((naked)) __not_in_flash_func(isr_hang_nmi)(void)
{
	__asm volatile(
	    "tst lr, #4\n"
	    "ite eq\n"
	    "mrseq r0, msp\n"
	    "mrsne r0, psp\n"
	    "b hang_sample\n");
}

void
board_hang_catcher_start(void)
{
	catcher_alarm = hardware_alarm_claim_unused(true);
	unsigned irq = TIMER0_IRQ_0 + (unsigned)catcher_alarm;

	exception_set_exclusive_handler(NMI_EXCEPTION, isr_hang_nmi);
	timer_hw->alarm[catcher_alarm] = timer_hw->timerawl + CATCHER_TICK_US;
	hw_set_bits(&timer_hw->inte, 1u << catcher_alarm);
	hw_set_bits(&eppb_hw->nmi_mask[irq / 32], 1u << (irq % 32));
}
#else
void
board_hang_catcher_start(void)
{
}
#endif

void
board_reboot(void)
{
	/* Let the watchdog reset the chip shortly; USB re-enumerates. */
	watchdog_reboot(0, 0, 50);
	for (;;)
		;
}

void
board_reboot_trying(unsigned value)
{
	hw_write_masked(&watchdog_hw->scratch[1], TRIAL_VALID |
	    (value << TRIAL_SHIFT & TRIAL_VALUE), TRIAL_VALID | TRIAL_VALUE);
	board_reboot();
}

void __no_inline_not_in_flash_func(board_flash_timing_transition)(
    uint32_t max_hz)
{
	const uint32_t max_flash_hz = 133000000;
	uint32_t divider = (max_hz + max_flash_hz - 1) / max_flash_hz + 1;
	if (divider < 3)
		divider = 3;

	uint32_t saved = save_and_disable_interrupts();
	hw_write_masked(&qmi_hw->m[0].timing,
	    divider << QMI_M0_TIMING_CLKDIV_LSB |
	    3u << QMI_M0_TIMING_RXDELAY_LSB,
	    QMI_M0_TIMING_CLKDIV_BITS | QMI_M0_TIMING_RXDELAY_BITS);
	restore_interrupts(saved);
}

#ifdef VEETEE_FLASH_PROBE
extern uint8_t __flash_binary_end;	/* linker: end of the firmware image */

static uint32_t probe_reference;

/* Checksum the image through the uncached, non-allocating XIP alias, so
 * every word really comes over the QSPI bus with the current timing. */
static uint32_t __no_inline_not_in_flash_func(image_checksum)(void)
{
	const volatile uint32_t *word =
	    (const volatile uint32_t *)XIP_NOCACHE_NOALLOC_BASE;
	uint32_t words = ((uint32_t)&__flash_binary_end - XIP_BASE) / 4;
	uint32_t hash = 0x811c9dc5u;

	for (uint32_t i = 0; i < words; i++)
		hash = ((hash << 5) | (hash >> 27)) ^ word[i];
	return hash;
}

uint32_t board_boot_qmi_timing;

void __no_inline_not_in_flash_func(board_flash_probe_reference)(void)
{
	board_boot_qmi_timing = qmi_hw->m[0].timing;
	uint32_t saved = save_and_disable_interrupts();
	probe_reference = image_checksum();
	restore_interrupts(saved);
}

void __no_inline_not_in_flash_func(board_flash_probe)(uint32_t sys_hz,
    struct board_flash_probe *out)
{
	const uint32_t max_flash_hz = 133000000;
	uint32_t divider = (sys_hz + max_flash_hz - 1) / max_flash_hz;
	if (divider < 2)
		divider = 2;

	out->sys_hz = sys_hz;
	out->divider = (uint8_t)divider;
	uint32_t started = timer0_hw->timerawl;
	uint32_t saved = save_and_disable_interrupts();
	for (uint32_t variant = 0; variant < 2; variant++) {
		out->pass[variant] = 0;
		for (uint32_t rxdelay = 0; rxdelay < 8; rxdelay++) {
			hw_write_masked(&qmi_hw->m[0].timing,
			    (divider + variant) << QMI_M0_TIMING_CLKDIV_LSB |
			    rxdelay << QMI_M0_TIMING_RXDELAY_LSB,
			    QMI_M0_TIMING_CLKDIV_BITS |
			    QMI_M0_TIMING_RXDELAY_BITS);
			if (image_checksum() == probe_reference)
				out->pass[variant] |= (uint8_t)(1u << rxdelay);
		}
	}
	restore_interrupts(saved);
	board_flash_timing(sys_hz);
	out->probe_us = timer0_hw->timerawl - started;
}
#endif

size_t
board_free_heap(void)
{
	extern char __StackLimit, __bss_end__;
	struct mallinfo info = mallinfo();

	return (size_t)(&__StackLimit - &__bss_end__) - info.uordblks;
}

const char *board_reset_kind_strings[] = {
	"none",
	"unknown",
	"power-on",
	"brown-out",
	"RUN pin",
	"watchdog",
	"debugger",
	"glitch detector",
	"software"
};


inline const char *board_reset_kind_to_string(enum board_reset_kind kind) {
	if (kind < 0 || kind >= sizeof(board_reset_kind_strings) / sizeof(board_reset_kind_strings[0])) {
		return board_reset_kind_strings[BOARD_RESET_UNKNOWN];
	}
	return board_reset_kind_strings[kind];
}



enum board_reset_kind
board_reset_reason(void)
{
	/*
	 * Latched until the next reset of the chip. Power-on sets the
	 * brown-out flag too, so it's checked first; the watchdog has
	 * several flags (which domains it reset), any of them will do.
	 */
	uint32_t why = powman_hw->chip_reset;

	if (why & POWMAN_CHIP_RESET_HAD_POR_BITS)
		return BOARD_RESET_POWER_ON;
	if (why & POWMAN_CHIP_RESET_HAD_BOR_BITS)
		return BOARD_RESET_BROWN_OUT;
	if (why & POWMAN_CHIP_RESET_HAD_RUN_LOW_BITS)
		return BOARD_RESET_RUN_PIN;
	if (why & (POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_PSM_BITS |
	    POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_SWCORE_BITS |
	    POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_POWMAN_BITS |
	    POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_POWMAN_ASYNC_BITS))
		return BOARD_RESET_WATCHDOG;
	if (why & (POWMAN_CHIP_RESET_HAD_DP_RESET_REQ_BITS |
	    POWMAN_CHIP_RESET_HAD_RESCUE_BITS))
		return BOARD_RESET_DEBUGGER;
	if (why & POWMAN_CHIP_RESET_HAD_GLITCH_DETECT_BITS)
		return BOARD_RESET_GLITCH_DETECTOR;
	if (why & (POWMAN_CHIP_RESET_HAD_HZD_SYS_RESET_REQ_BITS |
	    POWMAN_CHIP_RESET_HAD_SWCORE_PD_BITS))
		return BOARD_RESET_SOFTWARE;
	return BOARD_RESET_UNKNOWN;
}

/* The activity light (board.h): lit now, and when it may go out. */
#define LED_LINGER_US	60'000u		/* long enough to see one read */
static bool led_lit;
static uint32_t led_off_at;

void
board_led(bool on)
{
	static bool claimed;

	if (machine.led < 0)
		return;
	if (!claimed) {
		gpio_init((unsigned)machine.led);
		gpio_set_dir((unsigned)machine.led, GPIO_OUT);
		claimed = true;
	}
	gpio_put((unsigned)machine.led, on);
	led_lit = on;
}

void
board_activity(void)
{
	led_off_at = time_us_32() + LED_LINGER_US;
	if (!led_lit)
		board_led(true);
}

void
board_led_poll(void)
{
	/* Signed difference: time_us_32 wraps every 71 minutes. */
	if (led_lit && (int32_t)(time_us_32() - led_off_at) >= 0)
		board_led(false);
}
