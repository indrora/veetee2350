/*
 * board.h — odds and ends of the Waveshare RP2350-PiZero.
 */
#ifndef HAL_BOARD_H
#define HAL_BOARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * State of the BOOTSEL button (tap: SET-UP; hold: factory reset). Disables
 * interrupts and XIP for ~10 us: only call when video_flash_safe().
 * Implemented in src/main.cpp (Arduino's BOOTSEL object is C++).
 */
bool	board_bootsel_pressed(void);

/*
 * Crash guard. The watchdog (8 s, fed from the main loop) resets a hung or
 * crashed chip. board_boot_begin() starts it and returns how many boots in
 * a row ended that way: watchdog scratch registers survive the reset, and
 * a watchdog *timeout* can be told from a deliberate watchdog_reboot,
 * power-on or upload (those reset the count; how, and why not the SDK's
 * way, is at the scratch map in board.c). board_boot_ok() clears the
 * count once the system has run healthily for a while. A boot that died
 * while trying something (board_reboot_trying, below) is not counted.
 */
unsigned board_boot_begin(void);

/*
 * If the previous boot ended in a HardFault, the faulting PC/LR (saved by
 * our isr_hardfault into watchdog scratch registers); else false.
 */
bool	board_last_fault(uint32_t *pc, uint32_t *lr);
void	board_boot_ok(void);

/*
 * Crash forensics: where the previous boot was when it died.
 *
 * A HardFault records its PC (above), but a *hang* -- something that
 * never returns, so the watchdog bites -- used to leave nothing. Two
 * things now cover it, both kept in watchdog scratch registers, which
 * survive the reset:
 *
 * - Breadcrumbs (scratch[4]). The main loop writes which stage it's in
 *   (board_stage; the numbers are the caller's, app.c names them). The
 *   top-priority interrupts set a bit on entry and clear it on exit:
 *   BOARD_CRUMB_RENDER (video.c's doorbell) and BOARD_CRUMB_USB
 *   (Pico-PIO-USB's SOF timer, PATCHES.md patch 4). A bit still set after
 *   the reset means that IRQ never came back. Each is one store: always
 *   on, release builds too.
 *
 * - A hang catcher (board_hang_catcher_start, debug builds). A spare
 *   timer alarm is routed to the NMI, which nothing can mask, so it gets
 *   in even while a top-priority IRQ spins with interrupts off. Four
 *   times a second it checks whether the watchdog has been fed; once it
 *   hasn't for HANG_MS, it records the PC and LR it interrupted, again
 *   and again until the watchdog bites -- so the last sample is from
 *   inside the hang.
 *
 * board_last_crash reports both: a fault's or hang's PC/LR, and the
 * crumbs as the reset left them.
 */
#define BOARD_CRUMB_STAGE	0x000000ffu	/* main loop's stage */
#define BOARD_CRUMB_RENDER	0x00000100u	/* in the render doorbell IRQ */
#define BOARD_CRUMB_USB		0x00000200u	/* in PIO-USB's SOF IRQ */

enum board_crash_kind {
	BOARD_CRASH_NONE,	/* a clean boot, or no record */
	BOARD_CRASH_FAULT,	/* HardFault: pc/lr where it faulted */
	BOARD_CRASH_HANG,	/* watchdog: pc/lr sampled inside the hang */
	BOARD_CRASH_WATCHDOG,	/* watchdog, no sample (catcher off) */
};

struct board_crash {
	enum board_crash_kind	 kind;
	uint32_t		 pc;
	uint32_t		 lr;
	uint32_t		 crumbs;	/* BOARD_CRUMB_* at the reset */
};

/* Fills `out`; false (kind NONE) when the last boot didn't crash. */
bool	board_last_crash(struct board_crash *out);
void	board_stage(uint8_t stage);
void	board_hang_catcher_start(void);


enum board_reset_kind {
	BOARD_RESET_NONE,			// placeholder value so that 0 represents no reset
	BOARD_RESET_UNKNOWN,
	BOARD_RESET_POWER_ON,
	BOARD_RESET_BROWN_OUT,
	BOARD_RESET_RUN_PIN,
	BOARD_RESET_WATCHDOG,
	BOARD_RESET_DEBUGGER,
	BOARD_RESET_GLITCH_DETECTOR,
	BOARD_RESET_SOFTWARE
};

const char *board_reset_kind_to_string(enum board_reset_kind kind);


/*
 * Why the chip last reset, from the RP2350's latched flags (POWMAN
 * CHIP_RESET): "power-on", "brown-out", "RUN pin", "watchdog",
 * "debugger", "glitch detector", "software" or "unknown". A brown-out is
 * worth saying out loud: this board's USB host port takes its 5 V
 * straight from the supply, and a keyboard plugged in while running can
 * pull it down far enough (devlog 027).
 */
enum board_reset_kind board_reset_reason(void);

/*
 * Bytes malloc can still hand out: the heap's span (end of .bss up to
 * core 0's stack limit) minus what's allocated, as arduino-pico's
 * rp2040.getFreeHeap() computes it. Fragmentation can make the largest
 * single block smaller.
 */
size_t	board_free_heap(void);
void	board_watchdog_feed(void);

/*
 * High alert, for a boot that is trying something the chip may not be
 * able to do (an overclocked video mode on trial, app.c): the watchdog
 * bites after BOARD_ALERT_MS without a feed rather than its usual 8 s,
 * so a chip that locks up is back in its old state before anybody has
 * wondered what happened. false: the usual time again. Whoever turns it
 * on must be sure the main loop comes round well inside that time.
 */
#define BOARD_ALERT_MS	3000
void	board_watchdog_alert(bool on);

/*
 * Is the chip still computing straight? Three checks that a core
 * clocked too fast or fed too little voltage tends to get wrong before
 * it falls over altogether:
 *
 *   arithmetic  a loop of multiplies, shifts and divides with a known
 *               answer (the longest paths in the core);
 *   RAM         a pattern written to a block and read back;
 *   flash       16 KiB of the image read over the QSPI bus, around the
 *               XIP cache, against the sum board_boot_begin took of it
 *               at the boot clock (the flash interface is retimed for
 *               every sysclk, and is the first thing to go).
 *
 * A few milliseconds. True: all three held. It can't prove a chip
 * sound; it can catch one that is plainly not, and the watchdog and the
 * HardFault handler catch the ones that go wild instead of wrong.
 */
bool	board_selftest(void);

/*
 * Set the QSPI flash clock divider and sample delay for a given sysclk
 * (flash is rated to 133 MHz; at 372 MHz the boot divider of 2 would run
 * it at 186 MHz). Runs from RAM with interrupts off. Must be called before
 * raising sysclk, and again after anything that re-enters XIP with boot
 * defaults -- flash_range_erase/program do (see flashcfg.c).
 */
void	board_flash_timing(uint32_t sys_hz);

/*
 * Flash timing that is safe at every clock a sysclk change passes through
 * on its way to `max_hz`: set_sys_clock_khz (which runs from flash!)
 * briefly parks clk_sys on the 48 MHz USB PLL. The normal timing for
 * 372 MHz (clkdiv 3, rxdelay 4) samples too late at 48 MHz and the next
 * instruction fetch is garbage -- 960x540 hard-faulted inside
 * clock_configure on boot. One divider step slower with rxdelay 3 is
 * inside the read window at 48 MHz and at 252..372 MHz.
 */
void	board_flash_timing_transition(uint32_t max_hz);

#ifdef VEETEE_FLASH_PROBE
/*
 * Debug builds only: find which flash RX delays read correctly at a clock.
 * board_flash_probe_reference() checksums the firmware image (call at the
 * safe boot clock); board_flash_probe() then re-reads it uncached at every
 * RXDELAY 0..7 for divider d and d+1 (d from board_flash_timing's formula)
 * and records pass bitmasks; afterwards the normal timing is restored.
 */
struct board_flash_probe {
	uint32_t	sys_hz;
	uint8_t		divider;
	uint8_t		pass[2];	/* bit n set: RXDELAY n read OK */
	uint32_t	probe_us;	/* how long the sweep took */
	uint32_t	boot_timing;	/* QMI M0 TIMING as booted */
};
void	board_flash_probe_reference(void);
void	board_flash_probe(uint32_t sys_hz, struct board_flash_probe *out);
#endif

/*
 * The board's activity light, if it has one (machine.h): on or off.
 * The first call claims the pin. Core 0, thread code.
 */
void	board_led(bool on);
/*
 * The light as an activity light: board_activity() switches it on at
 * once and keeps it on for a moment after the last call, so a burst of
 * card reads is one glow and a single short one can still be seen;
 * board_led_poll(), from the main loop, switches it off when that
 * moment has passed. "At once" because the things that call it (a card
 * read or write) hold the main loop while they run. Core 0, thread
 * code. A light put on with board_led(true) is also put out by the
 * next board_led_poll(): don't poll while it should stay lit (boot).
 */
void	board_activity(void);
void	board_led_poll(void);

/* Restart the chip (e.g. to apply a new video mode). Does not return. */
[[noreturn]] void board_reboot(void);

/*
 * Restart, handing the next boot one small number (0-31) that it gets
 * from board_boot_trial() and the boot after it does not: for trying
 * something that may not work (a video mode the monitor never said it
 * takes) without writing it anywhere that lasts. Kept in a watchdog
 * scratch register, so it is gone after a power cycle, and
 * board_boot_trial() refuses it after a watchdog time-out. -1: this
 * boot wasn't asked to try anything. Valid after board_boot_begin().
 */
[[noreturn]] void board_reboot_trying(unsigned value);
int	board_boot_trial(void);

/*
 * How a trial ended, when it didn't end well. The boot that got a value
 * from board_boot_trial() is "trying" until it calls board_trial_over()
 * (it worked, and was kept) or restarts. A plain board_reboot() there
 * means nobody wanted it, which is nothing to report. Anything else is
 * a failed trial, and the *next* boot gets the value and the reason
 * from board_boot_trial_failed() (-1: nothing failed):
 *
 *   CRASHED   the watchdog bit or the chip faulted; board_last_crash
 *             has the details
 *   SELFTEST  the boot said so itself: board_trial_fail(), after
 *             board_selftest() came back false
 *   UNSAVED   likewise, after it couldn't write the setting down
 *
 * A failed trial is not counted by board_boot_begin() as a bad boot.
 */
enum board_trial_end {
	BOARD_TRIAL_FINE,
	BOARD_TRIAL_CRASHED,
	BOARD_TRIAL_SELFTEST,
	BOARD_TRIAL_UNSAVED,
};

int	board_boot_trial_failed(enum board_trial_end *why);
void	board_trial_over(void);
[[noreturn]] void board_trial_fail(enum board_trial_end why);

#endif /* HAL_BOARD_H */
