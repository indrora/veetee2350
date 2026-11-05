# 033 — The cheap keyboard that spoke PS/2

*2026-11-04*

![A whole frame of solid red: what the capture card showed every time a key went down on the cheap keyboard](img/033-red.jpg)

A cheap USB keyboard that works fine on the Mac did three things on the
VeeTee. Keys went missing. Every keypress turned the capture card's
picture solid red. And now and then the board fell over into "the last
boots crashed or hung repeatedly: running on factory defaults".

That's three bugs stacked on top of each other, and some forensics had
to be built before any of them could be seen.

## Forensics first

The crash screen only ever said *that* something crashed. A HardFault
did record its PC, but only in the boot banner, and the defaults screen
wipes the banner. A hang recorded nothing at all. So now
(`lib/hal/board.h`):

- **Breadcrumbs** go in a watchdog scratch register, which survives the
  reset. The main loop writes which stage it's in. The render doorbell
  and PIO-USB's SOF timer each set a bit on the way in and clear it on
  the way out (PIO-USB patch 4). Each is one store, and they're always
  on.
- **A hang catcher** (debug builds) is a spare TIMER0 alarm routed to
  the **NMI** through the M33's EPPB, so it can preempt even the
  top-priority interrupts. If the watchdog hasn't been fed for 5 s, it
  records the PC it interrupted, again and again until the watchdog
  bites. It leaves a recorded HardFault alone: the first version sampled
  `hardfault_record`'s own spin loop and overwrote the real PC.
- The defaults screen now shows a **"Last crash"** line: the kind, the
  PC and LR, the loop stage, and any interrupt that never returned.

## Bug 1: it isn't speaking USB

A once-a-second probe of the raw D+/D− levels showed both lines **high**
at idle. A USB device never does that, since it pulls up exactly one
line. Every keypress then wiggled both lines, D+ about four times as
often as D−. That's PS/2: D+ is the clock and D− the data.

Cheap "combo" keyboards decide at power-up what they've been plugged
into. If D+ and D− are pulled down by a real host's 15 kΩ, they speak
USB. If the lines look pulled up, like a passive USB-to-PS/2 adapter,
they speak PS/2. This board has only the RP2350's weak internal
pull-downs, and they only switch on once the firmware runs. The
keyboard had made up its mind long before that.

So now it gets a PS/2 port. `lib/hal/usbhost.c` spots PS/2 idle (both
lines high, steady for 1 s), holds PIO-USB (patch 5: `sof_timer` just
returns), and starts `lib/hal/ps2port.c`. That's a three-instruction
PIO receiver built with `pio_encode_*`: wait for the clock to go high,
wait for it to fall, sample data. A GPIO interrupt can't do this job,
because the render and USB IRQs can hold it off longer than the clock's
low half. `lib/input/ps2kbd.c` turns scan code set 2 into the same
8-byte boot reports a USB keyboard sends, so `hidkbd` handles layout,
locks and repeat for both. It ignores the "fake shifts" around Print
Screen, handles Pause's eight-byte make, and leaves typematic repeats to
`hidkbd`. Eleven host tests cover it.

PS/2 mode hands the port back when it sees a USB idle state (exactly one
line high, steady for 200 ms). A plain USB keyboard can show both lines
high for about 2 s while it powers up, so it says nothing about a PS/2
keyboard until a valid byte has actually arrived.

## Bug 2: the red screen, the hangs, the crashes

Before PS/2 mode existed, PIO-USB tried to treat those PS/2 edges as
USB. In 60 s it saw 77 attaches, made 76 bus resets and got **0**
successful transfers. The frame rate fell to 6 a second, once to 0, and
with no frames the capture card showed red.

The real damage was in PIO-USB's receive loop. It stores bytes until
the receiver flags end-of-packet, into a 128-byte buffer, **with no
length check and no timeout**. Garbage with no end-of-packet either
spins forever inside the top-priority SOF interrupt (no video, then the
watchdog) or writes off the end of the buffer. The NMI-era crash screen
showed exactly that: a HardFault in `term_status_poll` on a trashed
`term->state` pointer. Patch 6 caps the stores, bounds every wait for
end-of-packet with a loop-pass counter, and refuses a packet bigger than
the transfer has room for.

Two things went wrong on the way to that patch, and the board caught
both:

- **Reading the timer** for the timeout broke every full-speed device.
  The timer is an APB register, slow while DVI's DMA owns the bus, and
  reading it on each pass of the loop delayed spotting end-of-packet. A
  loop-pass counter does the same job at almost no cost.
- A **max-packet-size check** rejected every full-speed device's
  descriptors, because PIO-USB doesn't keep EP0's size in step with what
  enumeration learns. An A/B build (`-DVEETEE_RX_BOUNDS=0`) proved patch
  6 was the cause, and dropping that check fixed it.

A flap guard backs all this up. Six attaches in 5 s without one good
transfer holds the port until the device is unplugged, so no device,
however broken, can starve the video again.

## Bug 3: ghosts

Hot-swapping kept failing in a way that only showed after the other two
bugs were fixed. Unplug a full-speed keyboard and D+ **stays high**.
That's RP2350 erratum E9: a pad with only the internal pull-down latches
at about 2 V. On top of that, every packet PIO-USB sends ends by
driving D+ high, which latches it again. PIO-USB never sees the SE0 that
means "gone", so it polls a ghost forever and never notices the next
keyboard. The "PIO-USB keeps delivering the last report after an unplug"
noted in `hidkbd.h` since devlog 027 was this same bug.

Draining the pads (input buffers off, so the pull-down can win) didn't
free it on this board: the line read high every time. So the firmware
now judges a device by its traffic instead of its pins. A device that's
really there answers every poll, with data or a NAK. If the port is
"connected" and nothing at all comes back for 1.5 s, the device is
dropped and PIO-USB looks again. A real keyboard plugged in meanwhile is
found at the next look.

## Where it stands

On the board, in one session: the normal keyboard plugged in, typed on,
unplugged, and found again; a swap to the cheap one (PS/2, typing); a
swap back. No crash and no red frame anywhere.

For the HAT: **15 kΩ pull-downs on D+ and D−** would fix both
underlying problems in hardware. Combo keyboards would choose USB, and
E9 would have nothing to latch against. The firmware no longer depends
on them.

Debug aids left in: `-DVEETEE_USB_TRACE` prints the port's pins, pads
and PIO-USB counters once a second over the debug HID, and debug builds
log every port event and every ghost they drop.
