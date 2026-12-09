# 036 — A keyboard on the second board

*2026-12-07*

![hw2's boot banner over HSTX, "USB keyboard port: on"](img/036-usb-host-hw2.jpg)

The RP2350 Pi Console's USB-A socket takes a keyboard now. Same host
stack as the Waveshare board (TinyUSB over Pico-PIO-USB, `usbhost.c`),
same two PIO blocks, different pins: D+ and D- are GPIO 32 and 33, and
that was the whole problem.

## A PIO block sees 32 pins

The RP2350B has 48 GPIOs and a PIO block reaches 32 of them: 0-31, or
16-47 after `pio_set_gpio_base(pio, 16)`. Our vendored Pico-PIO-USB
(0.5.2, six local patches deep) never calls it, and worse, builds its
pin masks itself:

```c
pio_sm_set_pindirs_with_mask(pio, sm, 0b11 << pin_dp, 0b11 << pin_dp);
```

For pin 32 that is a 32-bit shift by 32: undefined, and nothing useful
in practice. The SDK says of those calls that they are for pins below
32, and offers `..._mask64` twins that take a 64-bit mask and subtract
the block's base themselves.

So patch 7 (`lib/pico_pio_usb/PATCHES.md`) is two things: move both
blocks' windows when D- is GPIO 32 or up, before any program is loaded,
and use the 64-bit calls with `ull` masks everywhere. Upstream fixed the
first half in 0.6.0 but tests "highest pin > 32", which misses a port on
31/32; ours says `>= 32`. Taking upstream's version instead would also
take its move to a single PIO block, and we split transmit and receive
on purpose (patch 3).

`ps2port.c` had the same disease in one line: `wait gpio N` counts from
the bottom of the block's window, so it now encodes `clock_pin - base`.
(Devlog 050: that did not work on the PS/2 socket; it is `wait pin` now.)
That path (a combo keyboard talking PS/2 on the USB pins) has not been
tried on this board.

## Power

The socket's VBUS goes through a switch, enable on GPIO 27, pulled up:
the port has power from reset whether we like it or not. `struct
machine` grew `usbh.vbus_en` (-1 on the Waveshare board, whose port is
always powered) and `usbhost_init` drives it high once the host is up.
Nothing switches it off yet.

## Did it cost the picture anything

Measured with `console-stats`, a keyboard (1915:1025) attached and idle:

| | no USB host (devlog 035) | host running |
|---|---|---|
| frames | 60 /s | 60 /s |
| render, average | 2773 cycles/line | 2785 |
| render, worst line | 3531 | 6544 |
| budget | 8000 | 8000 |
| starved lines | 0 | 0 |

The worst line nearly doubled: that is the host's start-of-frame
interrupt, top priority, landing in the middle of a line's render once a
millisecond. Still inside the budget, and the ring of rendered lines
never ran dry. Worth watching when a bigger mode shrinks the budget.

## Not done

- Only this one keyboard, only idle and typing by hand. No hub, no
  full-speed device, no unplug and replug.
- Nothing since the board split has run on the Waveshare board. Patch 7
  changes nothing for pins below 32 on paper; on paper.
- EDID: the plan is to read the monitor's safe modes first and offer
  video modes from that, before trying the other six by hand.
