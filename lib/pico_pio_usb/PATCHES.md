# Local patches to pico_pio_usb

Changes to the vendored Pico-PIO-USB 0.5.2 (`PROVENANCE.md`), each
marked `VeeTee patch N` in the source.

## 1. Three host calls TinyUSB 3.7.7 needs (`src/pio_usb_host.c`, `src/pio_usb_ll.h`)

Adafruit TinyUSB 3.7.7's `hcd_pio_usb.c` calls
`pio_usb_host_get_frame_number`, `pio_usb_host_endpoint_close` and
`pio_usb_host_endpoint_abort_transfer`, which upstream added after 0.5.2.
Here: a frame counter bumped in `sof_timer` (one frame a millisecond);
close clears the endpoint's `has_transfer` then its `size` (the pool's
"in use" mark, which `pio_usb_host_endpoint_open` and `_find_ep` test);
abort clears `has_transfer` if a transfer was pending. Written from 0.5.2's
own structures, not copied from a later release.

## 2. Bus counters (`src/pio_usb_ll.h`, `src/pio_usb.c`, `src/pio_usb_host.c`)

`pio_usb_veetee_stats`: connections seen, port resets, transfers
completed / failed / stalled, NAKs, and IN transactions that got no
reply at all. A few increments a frame; the firmware's debug builds print
them once a second (`[usb]`), which is how the first bring-up was
diagnosed (devlog 027).

## 3. Any PIO block (`src/pio_usb.c`)

0.5.2 picked a block with `num == 0 ? pio0 : pio1`, so PIO 2 couldn't be
had. Now `pio_get_instance(num)`. It matters because transmit and receive
can't share a block: the transmit program's end-of-packet flag is PIO
interrupt flag 1, and the receive program's bit-stuff error is flag 1
too, so in one block every packet sent looked like a receive error (the
first bring-up: four failed SETUPs, devlog 027). With DVI on PIO 0,
transmit has PIO 1 and receive PIO 2. (The device side's IRQ choice in
`pio_usb_device.c` still assumes 0 or 1; we don't use device mode.)

## 4. A breadcrumb in the SOF timer (`src/pio_usb_host.c`)

`sof_timer` -- the 1 ms repeating alarm that sends SOFs and runs every
queued transaction -- sets bit 9 of watchdog scratch register 4 on entry
and clears it on exit (atomic set/clear aliases, a store each). The
firmware's crash forensics (`lib/hal/board.h`, `BOARD_CRUMB_USB`) read it
after a watchdog reset: still set means the board hung inside this IRQ.
Added hunting a cheap keyboard that hangs the board (devlog 033).

## 5. Hold the bus (`src/pio_usb_ll.h`, `src/pio_usb_host.c`)

`pio_usb_veetee_hold`: while true, `sof_timer` returns straight away --
no SOF, no transactions, no connection detection. The firmware sets it
when the thing on the port isn't speaking USB: a combo keyboard that came
up in PS/2 mode, whose pins it then reads with its own PIO receiver, or a
device that keeps attaching and failing, which would otherwise eat core
0 with bus resets (devlog 033). The library's own `pio_usb_host_stop`
can't be used for this: it masks interrupts until `pio_usb_host_restart`,
and both are serviced only by its standalone host task, which TinyUSB
doesn't run.

## 6. Bounds on receiving (`src/pio_usb.c`, `src/pio_usb_host.c`)

Upstream stores received bytes until the receiver flags end-of-packet --
into a 128-byte `usb_rx_buffer`, with no length check and no timeout --
then `memcpy`s the length into the endpoint's buffer, unchecked too. A
device that isn't speaking USB (a combo keyboard in PS/2 mode clocking
D+, a half-seated plug) can produce bytes with no end-of-packet. Then
the loop either wrote off the end of the buffer, corrupting `.bss` (the
board HardFaulted later in `term_status_poll`, on a trashed `term->state`)
or spun forever inside the top-priority SOF IRQ (no video, then the
watchdog). Both seen, devlog 033. Now:

- stores stop at the buffer's end, and an overlong packet is an error;
- every wait for end-of-packet gives up after a bounded number of loop
  passes: sysclk-MHz x 200, so at least 200 us (the longest legal packet,
  8 bytes at low speed, takes ~70 us) and at most a couple of ms. Not the
  timer: reading it on each empty-FIFO pass (an APB read, slow under
  DVI's DMA) delayed spotting end-of-packet past full speed's ~1.3 us ACK
  window, and no full-speed device enumerated;
- `usb_in_transaction` refuses a packet longer than what's left of the
  transfer (the caller's buffer is `total_len` long). Not checked
  against `ep->size`: EP0's isn't kept in step with what enumeration
  learns, and that check failed every full-speed device's descriptors.
- `VEETEE_RX_BOUNDS=0` builds the upstream behaviour, for A/B tests.

## 7. Pins above GPIO 31 (`src/pio_usb.c`, `src/pio_usb_host.c`, `src/usb_tx.pio[.h]`, `src/usb_rx.pio[.h]`)

For the RP2350 Pi Console, whose host port is on GPIO 32/33. A PIO block
on the RP2350B reaches 32 of the 48 GPIOs: 0-31, or 16-47 once
`pio_set_gpio_base(pio, 16)` has been called. Upstream 0.5.2 does neither
half of what that needs:

- `apply_config` now moves both blocks' windows to 16-47 when D- (D+ + 1)
  is GPIO 32 or higher, before any program is loaded. Upstream `main`
  does the same from 0.6.0 on, tested as "highest pin > 32", which is
  wrong for a port on GPIO 31/32; ours is `>= 32`. A port that straddles
  like that still can't work with D+ below 16, and nothing checks.
- every `pio_sm_set_pins_with_mask` / `pio_sm_set_pindirs_with_mask`
  built its mask as `0b11 << pin_dp`: undefined for pin 32 in 32 bits,
  and the SDK documents those calls as "only for pins < 32". They are
  now the `...64` calls with `ull` masks, which subtract the block's
  base themselves. The debug-pin ones too, though we don't use them.

The other pin calls (`pio_sm_set_out_pins`, `sm_config_set_jmp_pin`,
`pio_gpio_init`, ...) take GPIO numbers and already honour the base.
Both `.pio` sources and their generated `.pio.h` were edited by hand,
identically. Nothing changes for a port below GPIO 32 (the Waveshare
board, GPIO 28/29). Bumping to upstream instead was weighed and dropped:
0.6.0 also went to a single PIO block, which undoes patch 3.
