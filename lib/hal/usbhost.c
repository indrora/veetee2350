/*
 * usbhost.c — keyboards on the PIO-USB port (see usbhost.h).
 *
 * TinyUSB's host stack (Adafruit TinyUSB, already here for the CDC
 * device) with Pico-PIO-USB as its controller. Including pio_usb.h is
 * what switches that on: tusb_config_rp2040.h enables the PIO-USB host
 * when the header can be found.
 *
 * PIO and DMA: PIO-USB transmits on one PIO block and receives (with
 * its end-of-packet detector) on another, and which two, like the pins,
 * is the board's to say (machine.h; on the Waveshare board PIO 0 is the
 * DVI output, so they are 1 and 2). Not one block for both: the two programs each use PIO interrupt flag 1
 * for something different, and in one block they trip each other
 * (every SETUP failed; lib/pico_pio_usb/PATCHES.md, patch 3). The
 * transmit DMA channel is fixed in its config (channel 0 by default,
 * which libdvi may have claimed), so it gets one we know is free.
 */
#include "usbhost.h"

#include <stdio.h>
#include <string.h>

#if !__has_include("pio_usb.h")
/*
 * Built without Pico-PIO-USB (it's fetched by PlatformIO's lib_deps):
 * the port stays off and says so, and everything else still builds.
 */
static const char missing[] = "off: no Pico-PIO-USB in this build";

bool
usbhost_init(usbhost_report_fn report, usbhost_event_fn event, void *ctx)
{
	(void)report;
	(void)event;
	(void)ctx;
	return false;
}

void
usbhost_poll(void)
{
}

void
usbhost_set_leds(uint8_t leds)
{
	(void)leds;
}

bool
usbhost_settling(void)
{
	return false;
}

const char *
usbhost_describe(void)
{
	return missing;
}

const char *
usbhost_refresh(void)
{
	return missing;
}

#else /* Pico-PIO-USB is here */

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/structs/io_bank0.h"
#include "hardware/structs/pads_bank0.h"
#include "hardware/irq.h"
#include "hardware/timer.h"
#include "pico/time.h"
#include "build.h"
#include "pio_usb.h"
#include "pio_usb_ll.h"
#include "ps2kbd.h"
#include "ps2port.h"
#include "tusb.h"
#include "host/hcd.h"
#include "machine.h"
#include "usbio.h"

/*
 * The port's pins, from the board (machine.h). Not constants any more:
 * each use reads the machine, which costs a load nobody here will
 * notice (nothing in this file runs once a scanline).
 */
#define USBHOST_PIN_DP		((unsigned)machine.usbh.dp)
#define USBHOST_PIN_DM		((unsigned)machine.usbh.dp + 1u)
#define USBHOST_RHPORT		1	/* TinyUSB: PIO-USB is root port 1 */
#define USBHOST_KEYBOARDS	4

/*
 * What the port is doing (devlog 033). USB is normal. PS2: a combo
 * keyboard came up in PS/2 mode (ps2kbd.h says why); PIO-USB is held and
 * ps2port reads it. HELD: something keeps attaching and failing; PIO-USB
 * is held so its bus resets stop eating core 0 (they starved the video
 * to zero frames a second and, eventually, tripped the watchdog).
 *
 * Telling them apart, by the raw line state (sampled every poll):
 *   - both lines high (SE1) is never USB -- an idle USB device pulls up
 *     exactly one line -- but it's PS/2's idle: clock and data pulled
 *     up. Steady for PS2_DETECT_MS: PS/2.
 *   - but a keyboard powering up can show SE1 for a couple of seconds
 *     before it settles (seen: a plain USB keyboard, ~2 s, devlog 033).
 *     So PS/2 mode watches for the reverse: exactly one line high (a USB
 *     idle, J) steady for USB_IDLE_MS -- which PS/2 never holds beyond a
 *     bit-time -- and hands the port back to USB. And it says nothing
 *     about a PS/2 keyboard until a good byte has actually arrived, so a
 *     false start doesn't show.
 *   - FLAP_CONNECTS attaches in FLAP_WINDOW_MS with no transaction ever
 *     completing: HELD.
 *   - both lines low (SE0) for UNPLUG_MS: nothing's there; back to USB.
 *     HELD also retries after HELD_RETRY_MS, in case it was a one-off.
 */
#define PS2_DETECT_MS		1000
#define USB_IDLE_MS		200
#define FLAP_WINDOW_MS		5000
#define FLAP_CONNECTS		6
#define UNPLUG_MS		300
#define UNPLUG_CHECK_MS		250
#define HELD_RETRY_MS		30000
#define DRAIN_MS		250

enum port_mode { PORT_USB, PORT_PS2, PORT_HELD };
static enum port_mode port_mode;
static struct ps2kbd ps2;
/* The receiver on D+/D-; as ps2port_init leaves one: stopped. */
static struct ps2port ps2_port = { .pio_block = -1, .sm = -1 };
static bool ps2_heard;		/* a good byte since entering PS2 */

static usbhost_report_fn report_fn;
static usbhost_event_fn event_fn;
static void *callback_ctx;
static bool running;
static char state[112] = "off";

static struct {
	bool	 used;
	uint8_t	 dev;
	uint8_t	 instance;
} keyboards[USBHOST_KEYBOARDS];
static uint8_t leds;
/* Any device at all, and HID interfaces of any kind: for describe(). */
static unsigned devices, hid_interfaces;
static uint16_t last_vid, last_pid;
static uint8_t last_protocol = 0xff;

static unsigned
keyboard_count(void)
{
	unsigned count = 0;

	for (unsigned i = 0; i < USBHOST_KEYBOARDS; i++)
		count += keyboards[i].used;
	return count;
}

/*
 * Counted by keyboards mounted, not by devices: TinyUSB calls
 * tuh_mount_cb only once *every* interface on a device has been set up,
 * and a keyboard's own HID interface can be up and typing long before
 * that, or with it never happening. Seen on the board (devlog 028):
 * after warm restarts, with the keyboard powered throughout, keys
 * arrived while tuh_mount_cb never came, and this said "no keyboard".
 */
static void
describe(void)
{
	if (running && port_mode == PORT_PS2) {
		snprintf(state, sizeof(state), "on, PS/2 keyboard (a combo "
		    "keyboard in PS/2 mode), %lu bad frames",
		    (unsigned long)ps2_port.errors);
		return;
	}
	if (running && port_mode == PORT_HELD) {
		snprintf(state, sizeof(state), "held: the device there keeps "
		    "failing; unplug it");
		return;
	}
	if (running && keyboard_count() == 0 && !VEETEE_DEBUG_BUILD) {
		snprintf(state, sizeof(state), "on, no keyboard yet");
		return;
	}
	if (running && devices == 0 && hid_interfaces == 0) {
		/* Nothing enumerated: what the root port itself sees. */
		root_port_t *root = PIO_USB_ROOT_PORT(0);
		const pio_usb_veetee_stats_t *bus = &pio_usb_veetee_stats;
		snprintf(state, sizeof(state), "on, no device: %s%s;"
		    " conn %lu rst %lu ok %lu err %lu stall %lu nak %lu"
		    " noreply %lu",
		    root->connected ? "connected" : "nothing",
		    root->connected ? (root->is_fullspeed ? " FS" : " LS") :
		    "", (unsigned long)bus->connects,
		    (unsigned long)bus->resets, (unsigned long)bus->completes,
		    (unsigned long)bus->errors, (unsigned long)bus->stalls,
		    (unsigned long)bus->naks, (unsigned long)bus->no_reply);
		return;
	}
	if (running && !VEETEE_DEBUG_BUILD)
		snprintf(state, sizeof(state), "on, %u keyboard%s",
		    keyboard_count(), keyboard_count() == 1 ? "" : "s");
	else if (running)
		snprintf(state, sizeof(state), "on, %u keyboard%s; %u device%s"
		    "%s (last %04x:%04x), %u HID (last protocol %u)",
		    keyboard_count(), keyboard_count() == 1 ? "" : "s", devices,
		    devices == 1 ? "" : "s", devices == 0 ? " fully set up" : "",
		    last_vid, last_pid, hid_interfaces, last_protocol);
}

bool
usbhost_init(usbhost_report_fn report, usbhost_event_fn event, void *ctx)
{
	static pio_usb_configuration_t config = PIO_USB_DEFAULT_CONFIG;

	report_fn = report;
	event_fn = event;
	callback_ctx = ctx;
	/*
	 * No clock check. This used to refuse any sysclk that isn't a
	 * multiple of 12 MHz (Waveshare's demo says it should be), which
	 * left the keyboard dead in five of the seven video modes. But
	 * PIO-USB works its PIO dividers out from the real clock, fractions
	 * allowed (pio_usb_host.c, pio_usb_host_init): a multiple of 12 MHz
	 * only makes the *low-speed* dividers (sysclk / 6 and / 12 MHz)
	 * whole. Full speed was never whole even at 252 MHz (/ 48 MHz is
	 * 5.25, / 96 MHz is 2.625) and works there. A fractional divider
	 * moves an edge by at most one sysclk, ~3-4 ns, against bits of 83
	 * ns (full speed) and 667 ns (low speed). Checked on the board in
	 * every mode (devlog 028).
	 */
	config.pin_dp = (uint8_t)USBHOST_PIN_DP;
	config.pio_tx_num = machine.usbh.pio_tx;
	config.sm_tx = 0;
	/* Not the transmit block: see the PIO note at the top. */
	config.pio_rx_num = machine.usbh.pio_rx;
	config.sm_rx = 0;
	config.sm_eop = 1;
	/* A free channel: claimed to find it, released for PIO-USB to
	 * claim (it panics if it's taken). */
	int channel = dma_claim_unused_channel(true);
	dma_channel_unclaim((uint)channel);
	config.tx_ch = (uint8_t)channel;
	/* Its own hardware alarm, so we know the interrupt to raise. */
	alarm_pool_t *pool = alarm_pool_create_with_unused_hardware_alarm(2);
	config.alarm_pool = pool;

	tuh_configure(USBHOST_RHPORT, TUH_CFGID_RPI_PIO_USB_CONFIGURATION,
	    &config);
	if (!tuh_init(USBHOST_RHPORT)) {
		snprintf(state, sizeof(state), "off: host stack failed");
		return false;
	}
	/*
	 * Above the renderer's doorbell (video.c): a USB transaction must
	 * not be cut off mid-packet, and a few lines' wait is what the ring
	 * of rendered lines is for.
	 */
	irq_set_priority(hardware_alarm_get_irq_num(
	    alarm_pool_hardware_alarm_num(pool)), PICO_HIGHEST_IRQ_PRIORITY);
	/*
	 * Power to the port, where the board can switch it. After the
	 * host is up, so a device never sees VBUS with nobody listening.
	 * (Today the switch's pull-up has had it on since reset anyway:
	 * this only makes the pin's state ours. Turning it off and on, to
	 * reset a wedged device, is for later.)
	 */
	if (machine.usbh.vbus_en >= 0) {
		gpio_init((uint)machine.usbh.vbus_en);
		gpio_put((uint)machine.usbh.vbus_en, true);
		gpio_set_dir((uint)machine.usbh.vbus_en, GPIO_OUT);
	}
	running = true;
	describe();
	return true;
}

/* --- the port's mode (see enum port_mode) ------------------------- */

static uint32_t
ms_now(void)
{
	return to_ms_since_boot(get_absolute_time());
}

static void
announce_text(const char *text)
{
	describe();
	if (event_fn != nullptr)
		event_fn(text, callback_ctx);
}

/*
 * The pins' real levels. PIO-USB inverts both inputs (pio_usb.c,
 * GPIO_OVERRIDE_INVERT) and PS/2 mode puts them back to normal, so
 * gpio_get alone means different things in different modes.
 */
static bool
pin_high(unsigned pin)
{
	bool level = gpio_get(pin);
	return port_mode == PORT_PS2 ? level : !level;
}

/*
 * Is anything there at all? Both lines low says no -- but RP2350
 * erratum E9: a pad whose input buffer is on, pulled down internally,
 * can latch at ~2 V after something drove it high, reading high with
 * nothing attached. Turning the input buffer off lets the pull-down
 * drain it; turned back on, the pin reads what's really there. Done
 * only between checks (every UNPLUG_CHECK_MS), for ~50 us.
 */
static bool
lines_low(void)
{
	gpio_set_input_enabled(USBHOST_PIN_DP, false);
	gpio_set_input_enabled(USBHOST_PIN_DM, false);
	busy_wait_us_32(50);
	gpio_set_input_enabled(USBHOST_PIN_DP, true);
	gpio_set_input_enabled(USBHOST_PIN_DM, true);
	/* Inputs pass a 2-flop synchroniser on clk_sys: read at once and
	 * it can still hand back the input-off 0. A couple of us is ample. */
	busy_wait_us_32(2);
	return !pin_high(USBHOST_PIN_DP) && !pin_high(USBHOST_PIN_DM);
}

/*
 * Stop PIO-USB driving the bus (PATCHES.md, patch 5) and tell TinyUSB
 * the device is gone, so it drops whatever enumeration it was in the
 * middle of. sof_timer runs on this core, so it isn't mid-frame now.
 */
static void
hold_bus(void)
{
	root_port_t *root = PIO_USB_ROOT_PORT(0);
	bool was_connected = root->connected;

	pio_usb_veetee_hold = true;
	root->connected = false;
	root->suspended = true;
	root->ints = 0;
	if (was_connected)
		hcd_event_device_remove(USBHOST_RHPORT, false);
}

static void
release_bus(void)
{
	root_port_t *root = PIO_USB_ROOT_PORT(0);

	root->connected = false;
	root->ints = 0;
	pio_usb_veetee_hold = false;	/* sof_timer looks for a device again */
}

static uint32_t mode_since;		/* ms: when port_mode last changed */
static uint32_t se1_since, se0_since, j_since, next_unplug_check;
static bool se1_seen, se0_seen, j_seen;

static void
set_mode(enum port_mode mode)
{
	port_mode = mode;
	mode_since = ms_now();
	se1_seen = se0_seen = j_seen = false;
	next_unplug_check = mode_since + UNPLUG_CHECK_MS;
}

static void
enter_ps2(void)
{
	hold_bus();
	gpio_set_inover(USBHOST_PIN_DP, GPIO_OVERRIDE_NORMAL);
	gpio_set_inover(USBHOST_PIN_DM, GPIO_OVERRIDE_NORMAL);
	set_mode(PORT_PS2);
	ps2kbd_init(&ps2);
	ps2_heard = false;
	/*
	 * The two blocks PIO-USB has, paused: the only ones whose pin
	 * window is sure to cover its pins, which are ours now.
	 */
	const uint8_t blocks[] = { machine.usbh.pio_tx, machine.usbh.pio_rx };
	if (!ps2port_start(&ps2_port, USBHOST_PIN_DP, USBHOST_PIN_DM, blocks,
	    sizeof(blocks))) {
		gpio_set_inover(USBHOST_PIN_DP, GPIO_OVERRIDE_INVERT);
		gpio_set_inover(USBHOST_PIN_DM, GPIO_OVERRIDE_INVERT);
		set_mode(PORT_HELD);
		announce_text("PS/2 keyboard on the USB port: no PIO free");
		return;
	}
	describe();	/* announced at its first good byte (poll_ps2) */
}

static void
leave_ps2(void)
{
	static const uint8_t nothing_down[PS2KBD_REPORT];

	ps2port_stop(&ps2_port);
	/* Whatever was held when it went is let go. */
	if (report_fn != nullptr)
		report_fn(nothing_down, sizeof(nothing_down), callback_ctx);
	gpio_set_inover(USBHOST_PIN_DP, GPIO_OVERRIDE_INVERT);
	gpio_set_inover(USBHOST_PIN_DM, GPIO_OVERRIDE_INVERT);
	set_mode(PORT_USB);
	release_bus();
	if (ps2_heard)
		announce_text("PS/2 keyboard removed");
	else
		describe();	/* a false start: never said anything */
}

/* True once the condition has held, continuously, for `ms`. */
static bool
steady(bool now_true, bool *seen, uint32_t *since, uint32_t ms)
{
	if (!now_true) {
		*seen = false;
		return false;
	}
	if (!*seen) {
		*seen = true;
		*since = ms_now();
	}
	return ms_now() - *since >= ms;
}

/* Unplugged? Checked every UNPLUG_CHECK_MS, as lines_low costs 50 us. */
static bool
unplugged(void)
{
	if ((int32_t)(ms_now() - next_unplug_check) < 0)
		return se0_seen && ms_now() - se0_since >= UNPLUG_MS;
	next_unplug_check = ms_now() + UNPLUG_CHECK_MS;
	return steady(lines_low(), &se0_seen, &se0_since, UNPLUG_MS);
}

/*
 * Ghosts (devlog 033). Unplug a full-speed device and D+, which its
 * pull-up held high, can stay high: RP2350 erratum E9 latches a pad that
 * has only the weak internal pull-down at ~2 V, and every packet PIO-USB
 * sends ends driving the line to J (D+ high), latching it again. So
 * PIO-USB never sees the SE0 that means "gone": it keeps the root port
 * "connected" to nothing -- errors by the thousand, the last report
 * replayed (hidkbd.h has noted that since devlog 027) -- and, the port
 * looking taken, never notices the next keyboard plugged in. Draining
 * the pads (input buffers off) didn't free it on this board: measured,
 * the line still read high every time. A proper 15 kOhm pull-down on
 * the board would; the firmware can't count on one.
 *
 * So judge by traffic, not by the pins. A device that's there answers
 * every poll, with data (completes) or a NAK -- an idle keyboard NAKs its
 * interrupt endpoint every few ms. "Connected" with no answer of either
 * kind for GHOST_MS: drop it (hold_bus tells TinyUSB it's gone) and let
 * PIO-USB look again. A ghost then costs a re-attach every GHOST_MS or
 * so, invisible (nothing mounts); a real keyboard plugged in meanwhile is
 * enumerated at the next look.
 */
#define GHOST_MS		1500

static void
bust_ghost(void)
{
	static uint32_t last_activity, quiet_since;
	static bool quiet;
	const pio_usb_veetee_stats_t *bus = &pio_usb_veetee_stats;
	root_port_t *root = PIO_USB_ROOT_PORT(0);
	uint32_t activity = bus->completes + bus->naks;

	if (!root->connected || activity != last_activity) {
		last_activity = activity;
		quiet = false;
		return;
	}
	if (!quiet) {
		quiet = true;
		quiet_since = ms_now();
		return;
	}
	if (ms_now() - quiet_since < GHOST_MS)
		return;
	quiet = false;
	if (VEETEE_DEBUG_BUILD)
		usbio_printf("[ghost] no answer for %u ms: dropped\r\n",
		    GHOST_MS);
	hold_bus();
	release_bus();
	describe();
}

static void
watch_usb(void)
{
	static uint32_t window_start, window_connects, window_completes;
	const pio_usb_veetee_stats_t *bus = &pio_usb_veetee_stats;

	bust_ghost();

	if (steady(pin_high(USBHOST_PIN_DP) && pin_high(USBHOST_PIN_DM),
	    &se1_seen, &se1_since, PS2_DETECT_MS)) {
		enter_ps2();
		return;
	}
	if (ms_now() - window_start < FLAP_WINDOW_MS)
		return;
	bool flapping = bus->connects - window_connects >= FLAP_CONNECTS &&
	    bus->completes == window_completes;
	window_start = ms_now();
	window_connects = bus->connects;
	window_completes = bus->completes;
	if (flapping) {
		hold_bus();
		set_mode(PORT_HELD);
		announce_text("USB device keeps failing: ignored until "
		    "unplugged");
	}
}

/*
 * In PS/2 mode the unplug check (lines_low) disturbs the receiver: with
 * the input buffers off the clock reads low, an edge the state machine
 * counts. So it's done only once the keyboard has been quiet for
 * PS2_QUIET_MS -- between keystrokes, not inside a byte -- and the
 * receiver is restarted after it.
 */
#define PS2_QUIET_MS	100

static void
poll_ps2(void)
{
	static uint32_t last_byte_ms;
	uint8_t byte, report[PS2KBD_REPORT];

	while (ps2port_read(&ps2_port, &byte)) {
		last_byte_ms = ms_now();
		if (!ps2_heard) {
			ps2_heard = true;
			announce_text("PS/2 keyboard on the USB port");
		}
		if (ps2kbd_byte(&ps2, byte, report) && report_fn != nullptr)
			report_fn(report, sizeof(report), callback_ctx);
	}
	/* A USB device after all: one line up, the other down, steady. */
	if (steady(pin_high(USBHOST_PIN_DP) != pin_high(USBHOST_PIN_DM),
	    &j_seen, &j_since, USB_IDLE_MS)) {
		leave_ps2();
		return;
	}
	if (ms_now() - last_byte_ms < PS2_QUIET_MS)
		return;
	bool checked = (int32_t)(ms_now() - next_unplug_check) >= 0;
	bool gone = unplugged();
	if (gone)
		leave_ps2();
	else if (checked)
		ps2port_restart(&ps2_port);
}

static void
poll_held(void)
{
	/* A device that settles into PS/2 idle after all. */
	if (steady(pin_high(USBHOST_PIN_DP) && pin_high(USBHOST_PIN_DM),
	    &se1_seen, &se1_since, PS2_DETECT_MS)) {
		enter_ps2();
		return;
	}
	if (unplugged() || ms_now() - mode_since >= HELD_RETRY_MS) {
		set_mode(PORT_USB);
		release_bus();
		describe();
	}
}

void
usbhost_poll(void)
{
	if (!running)
		return;
	switch (port_mode) {
	case PORT_USB:
		watch_usb();
		break;
	case PORT_PS2:
		poll_ps2();
		break;
	case PORT_HELD:
		poll_held();
		break;
	}
	/* Always: it carries out the device-removed that hold_bus posts. */
	tuh_task();

#ifdef VEETEE_USB_TRACE
	{
		/* Once a second, over the debug HID: what the port is doing --
		 * pins, pads, PIO-USB's counters. Build with
		 * -DVEETEE_USB_TRACE (devlog 033 was debugged with it). */
		static uint32_t next_report;
		if ((int32_t)(ms_now() - next_report) >= 0) {
			const pio_usb_veetee_stats_t *bus = &pio_usb_veetee_stats;
			next_report = ms_now() + 1000;
			root_port_t *root = PIO_USB_ROOT_PORT(0);
			usbio_printf("[port] raw %d%d ie %d%d inv %d%d root c%d s%d "
			    "| ", gpio_get(USBHOST_PIN_DP),
			    gpio_get(USBHOST_PIN_DM),
			    (int)!!(pads_bank0_hw->io[USBHOST_PIN_DP] &
			    PADS_BANK0_GPIO0_IE_BITS),
			    (int)!!(pads_bank0_hw->io[USBHOST_PIN_DM] &
			    PADS_BANK0_GPIO0_IE_BITS),
			    (int)((io_bank0_hw->io[USBHOST_PIN_DP].ctrl &
			    IO_BANK0_GPIO0_CTRL_INOVER_BITS) >>
			    IO_BANK0_GPIO0_CTRL_INOVER_LSB),
			    (int)((io_bank0_hw->io[USBHOST_PIN_DM].ctrl &
			    IO_BANK0_GPIO0_CTRL_INOVER_BITS) >>
			    IO_BANK0_GPIO0_CTRL_INOVER_LSB),
			    root->connected, root->suspended);
			usbio_printf("[port] frame %lu nak %lu | ",
			    (unsigned long)pio_usb_host_get_frame_number(),
			    (unsigned long)bus->naks);
			usbio_printf("[port] oe %d%d out %d%d | ",
			    (int)!!(io_bank0_hw->io[USBHOST_PIN_DP].status &
			    IO_BANK0_GPIO0_STATUS_OETOPAD_BITS),
			    (int)!!(io_bank0_hw->io[USBHOST_PIN_DM].status &
			    IO_BANK0_GPIO0_STATUS_OETOPAD_BITS),
			    (int)!!(io_bank0_hw->io[USBHOST_PIN_DP].status &
			    IO_BANK0_GPIO0_STATUS_OUTTOPAD_BITS),
			    (int)!!(io_bank0_hw->io[USBHOST_PIN_DM].status &
			    IO_BANK0_GPIO0_STATUS_OUTTOPAD_BITS));
			usbio_printf("[port] mode %d hold %d dp %d dm %d conn %lu "
			    "rst %lu ok %lu err %lu noreply %lu kbd %u hid %u\r\n",
			    (int)port_mode, (int)pio_usb_veetee_hold,
			    pin_high(USBHOST_PIN_DP), pin_high(USBHOST_PIN_DM),
			    (unsigned long)bus->connects,
			    (unsigned long)bus->resets,
			    (unsigned long)bus->completes,
			    (unsigned long)bus->errors,
			    (unsigned long)bus->no_reply, keyboard_count(),
			    hid_interfaces);
		}
	}
#endif
}

void
usbhost_set_leds(uint8_t new_leds)
{
	static uint8_t report;	/* must outlive the control transfer */

	leds = new_leds;
	report = leds;
	for (unsigned i = 0; i < USBHOST_KEYBOARDS; i++)
		if (keyboards[i].used)
			(void)tuh_hid_set_report(keyboards[i].dev,
			    keyboards[i].instance, 0, HID_REPORT_TYPE_OUTPUT,
			    &report, sizeof(report));
}

bool
usbhost_settling(void)
{
	return running && port_mode == PORT_USB &&
	    PIO_USB_ROOT_PORT(0)->connected && keyboard_count() == 0;
}

const char *
usbhost_describe(void)
{
	return state;
}

const char *
usbhost_refresh(void)
{
	describe();
	return state;
}

/* --- TinyUSB host callbacks (from tuh_task, so in usbhost_poll) ------- */

static void
announce(uint8_t dev, const char *what)
{
	uint16_t vid = 0, pid = 0;
	char text[48];

	(void)tuh_vid_pid_get(dev, &vid, &pid);
	snprintf(text, sizeof(text), "USB keyboard %04x:%04x %s", vid, pid,
	    what);
	describe();
	if (event_fn != nullptr)
		event_fn(text, callback_ctx);
}

/* Any device: counted, so "no keyboard" can be told from "nothing". */
void
tuh_mount_cb(uint8_t dev)
{
	devices++;
	(void)tuh_vid_pid_get(dev, &last_vid, &last_pid);
	describe();
}

void
tuh_umount_cb(uint8_t dev)
{
	(void)dev;
	if (devices > 0)
		devices--;
	describe();
}

void
tuh_hid_mount_cb(uint8_t dev, uint8_t instance, uint8_t const *desc,
    uint16_t desc_len)
{
	(void)desc;
	(void)desc_len;
	hid_interfaces++;
	last_protocol = tuh_hid_interface_protocol(dev, instance);
	/* The device descriptor is in by now, even if tuh_mount_cb never
	 * comes (describe). */
	(void)tuh_vid_pid_get(dev, &last_vid, &last_pid);
	describe();
	if (last_protocol != HID_ITF_PROTOCOL_KEYBOARD) {
		/* Mice, media keys: not yet. Debug builds read them anyway
		 * and print what they send (tuh_hid_report_received_cb). */
		if (VEETEE_DEBUG_BUILD)
			(void)tuh_hid_receive_report(dev, instance);
		return;
	}
	for (unsigned i = 0; i < USBHOST_KEYBOARDS; i++) {
		if (keyboards[i].used)
			continue;
		keyboards[i].used = true;
		keyboards[i].dev = dev;
		keyboards[i].instance = instance;
		(void)tuh_hid_receive_report(dev, instance);
		announce(dev, "attached");
		if (leds != 0)
			usbhost_set_leds(leds);
		describe();	/* now with this keyboard counted */
		return;
	}
}

void
tuh_hid_umount_cb(uint8_t dev, uint8_t instance)
{
	for (unsigned i = 0; i < USBHOST_KEYBOARDS; i++) {
		if (keyboards[i].used && keyboards[i].dev == dev &&
		    keyboards[i].instance == instance) {
			keyboards[i].used = false;
			announce(dev, "removed");
		}
	}
	describe();
}

void
tuh_hid_report_received_cb(uint8_t dev, uint8_t instance,
    uint8_t const *report, uint16_t len)
{
	/*
	 * Ask for the next report before handling this one, so a handler
	 * that takes a while (a screenshot: a second of SD writes) doesn't
	 * leave the key-up unread meanwhile. The next transfer reuses the
	 * buffer `report` points into, so this one is copied first.
	 */
	uint8_t copy[64];
	if (len > sizeof(copy))
		len = sizeof(copy);
	memcpy(copy, report, len);
	(void)tuh_hid_receive_report(dev, instance);

	bool keyboard = false;
	for (unsigned i = 0; i < USBHOST_KEYBOARDS; i++)
		keyboard = keyboard || (keyboards[i].used &&
		    keyboards[i].dev == dev && keyboards[i].instance == instance);
	if (keyboard && report_fn != nullptr) {
		report_fn(copy, len, callback_ctx);
	} else if (VEETEE_DEBUG_BUILD) {
		usbio_printf("[hid] interface %u protocol %u:", instance,
		    tuh_hid_interface_protocol(dev, instance));
		for (uint16_t i = 0; i < len; i++)
			usbio_printf(" %02x", copy[i]);
		usbio_printf("\r\n");
	}
}

#endif /* Pico-PIO-USB */
