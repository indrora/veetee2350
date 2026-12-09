# 050: the PS/2 socket

![A shell prompt reading "# It works!" behind the Tools menu, the banner saying the USB keyboard port has no device](img/050-ps2-port.jpg)

Typed on a PS/2 keyboard in hw2's mini-DIN, with nothing in the USB
port (the banner says so): a comment at the shell, then Ctrl+F3 for
Tools. Flashed (`console-debug`, hw2); host tests (191); `pizero` and
`console` build; core 1 audit clean.

## Most of it was already here

Devlog 033's cheap combo keyboard left the firmware with a PS/2
receiver (`lib/hal/ps2port.c`, three PIO instructions) and a scan code
set 2 decoder (`lib/input/ps2kbd.c`) that only ever ran on the USB
port's D+ and D-. The real socket needed three things:

- **`ps2port` takes a `struct ps2port`.** It had one set of statics;
  now the USB port's fallback has one and the socket has another, and
  both can run. The program is per port as well, since it names the
  clock pin.
- **`machine.ps2 {clk, data, pio}`.** hw2: GPIO 35, 34, PIO 0 (HSTX
  makes the picture there, so the block is empty and its window can be
  moved to GPIO 16-47). The Waveshare board: `-1`. `docs/hat.md` plans
  a port on GPIO 16/17 for a HAT, but there is no HAT, and with nothing
  on the header a floating clock would be a stream of bad frames.
- **`src/app.c` polls it** into a `ps2kbd` and a `hidkbd` of its own.
  A boot report is "everything that is down", so two keyboards sharing
  one `hidkbd` would release each other's keys. The price: each
  keyboard has its own Caps/Num/Scroll Lock.

The pins are made SIO inputs with the pulls off and never driven. The
board pulls both lines to 5 V through 4.7k; GPIO 34/35 are not ADC
pins, so they take it.

## `wait gpio` ran free

First flash: the banner said the port was on, and no key did anything.
A debug line (`ps2port_describe`, kept) showed why:

    [ps2] pio0 sm0 base 16 pc 1 fifo 0 clk=1 data=1 bad=15312
    [ps2] pio0 sm0 base 16 pc 1 fifo 0 clk=1 data=1 bad=17283

Both lines idle high as they should, and 4000 bad frames a second,
which is as fast as the resync loop goes round. The state machine was
not waiting for anything. The program was `wait 1 gpio N; wait 0 gpio
N; in pins, 1` with N = 35 - 16 = 19, counted from the bottom of the
window as devlog 036 and the SDK's comment on `pio_encode_wait_gpio`
both say. That line of devlog 036 had never run on a board.

What it was looking at instead was not measured. GPIO 19 is an HSTX
pair toggling far faster than the state machine samples, which would
look exactly like this, so the guess is that `wait gpio` on this chip
does not move with the window. A guess: it is written down as one.

The fix does not depend on the answer. The clock is now named from the
data pin, `wait pin (clk - data) & 31`: an index into the state
machine's input mapping, which the SDK sets from a GPIO number, window
included, and which PIO-USB already proves on GPIO 32/33. One flash
later:

    [ps2] pio0 sm0 base 16 pc 1 fifo 0 clk=1 data=1 bad=0
    [ps2] 42
    [key] k -> host

## Not done, not checked

- **Receive only.** No commands go to the keyboard, so its lock lights
  stay dark; the lock states themselves are kept by hidkbd.
- **The USB-pin fallback** (devlog 033) uses the same new code and
  program, and was not retried: no combo keyboard was on the bench. On
  the Waveshare board its clock is the pin below the data pin, index
  31, the wrapping case.
- **Unplugging** is not noticed. A PS/2 keyboard pulled out is a quiet
  one.
- Long typing sessions, Pause, and the keypad were not exercised on the
  board; the host tests cover the decoding.
