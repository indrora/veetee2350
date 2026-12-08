# 039: both of hw2's UARTs, and what the monitor lists

Three small things off the TODO list, one evening.

![SET-UP's Display page with the monitor's modes under the settings](img/039-edid-modes.jpg)

## The monitor's modes, on the Display page

The EDID was read at boot (037) and decided which modes are "tried
first" (038), but the only place it showed was one line of the boot
banner. Now the Display page says who the monitor is and every mode it
lists, under the settings, where the Resolution line's "asks to keep"
is judged.

lib/setup doesn't learn EDID for this. The app hands it one string of
words (`setup_set_monitor`) and SET-UP wraps it at spaces into whatever
rows are free under the page's items, ending in "..." if they run out.
A mode is one word, so none is split across rows.

The capture above is a different monitor from 037's: an EVGA capture
box, ten modes, EDID 1.3. And the mode running in it, 960x540 @ 60, is
one of the two never seen on HSTX before. One left: 1280x720 @ 30.

## Two UARTs

hw2 has an RS-232 port on an RJ45 (UART0, Cisco console pinout, with
RTS and CTS) and a 3-pin 3.3 V header (UART1). The firmware knew one
UART a board. Now `struct machine` has a short list of them, each with
the words SET-UP shows, and the Port setting has a third value,
`LINE_UART2`. SET-UP offers only the ports the board has
(`setup_set_ports`); settings saved on the two-UART board and read on
the other fall back to USB, and SET-UP says so.

The list's order is part of what a saved setting means, so the 3-pin
header stays first on hw2: "UART" in settings saved last week still
means it.

This is not yet step 1b's `struct line_driver`. Both ports are PL011s
and one runs at a time, so a list of pin numbers is all the difference
there is. The driver struct waits for a line that isn't a PL011.

Tested on hw2 through a USB-TTL adapter on the 3-pin header, both
ways: typed keys arrive at the host, the host's text arrives on the
screen. Then, with a cable the user wasn't sure was the right one,
the RS-232 port on the RJ45: keys typed on the board arrived at the
host through a USB RS-232 adapter, and the host's line came up on the
screen (the user's eyes for that half). 115200 8N1.

## RTS/CTS: it never worked, anywhere

Then flow control on that port. The host dropped its RTS, the board
was asked to type, and the text came straight through: CTS held
nothing back.

`serial.c` chose the CTS pin's function with the SDK's
`UART_FUNCSEL_NUM`. That macro is for TX and RX pins. On the RP2350 a
UART's CTS and RTS pins have a second function, F11, which makes them
another TX and RX, and for those pins F11 is what the macro returns. So
turning flow control on made CTS a *transmitter*: nothing was ever held
back, and on hw2 the pin drove against the RS-232 receiver's output for
the minute it took to notice. The same on the Waveshare board's GPIO 6
since devlog 030, where flow control was written and, it turns out,
never once tried with a host that said stop.

CTS is plain F2 now. Proven on hw2: with the host's RTS low the board
sent nothing for six seconds, and the held text arrived the moment RTS
went high.

The other half, the board telling the host to stop, needs the board's
8 KiB receive ring to fill, and the terminal eats 115200 baud without
trying, in SET-UP too. So the automation HID got a new report,
`AUTOMATION_HOLD_LINE` (`sendkeys.py 'line:hold' ... 'line:go'`): the
main loop stops reading the line until told otherwise, and logs the
UART's error counts at each change.

Held for 12 seconds while the host sent 32 KiB with RTS/CTS on:

    [line] held; 0 waiting; errors: 1 framing, 0 parity, 0 overrun
    [line] released; 6146 waiting; errors: 1 framing, 0 parity, 0 overrun

The send took 11.0 s where it takes 3.5 s unhindered: the host stopped
at about 6 KiB, which is where RTS is raised, waited, and finished
after the release. No overruns. (The one framing error was there
before the test began.) The board's RTS works.

SET-UP's flow control line also named the Waveshare header's pins on
every board; the pins are in each port's own text now.

Seen on the way: a UART that isn't the chosen line leaves its TX pin
as the chip resets it, pulled low, which an adapter on the other end
reads as an endless break (a stream of NULs). Harmless, and not new.

## The splash's three seconds

Most of this TODO turned out to be done already: the EDID read, the
USB host's start and the settings (with a card font, if that's what
they name) all happen behind the splash. Two things were added. The
card is mounted there too, rather than at the first SET-UP or
screenshot. And the splash stays up to two seconds longer while a USB
device is plugged in but no keyboard of it is set up yet
(`usbhost_settling`), so the terminal doesn't appear with a dead
keyboard. A mouse would hold it the whole two seconds; that's the
limit's job.

Not measured: how often the grace is used, or how long this keyboard
takes. And the boot banner still reports the USB port as it was when
the banner was written, before enumeration: usually "no device".

## Not done

- RTS/CTS on the Waveshare board, now that CTS can work there.
- The Waveshare board: nothing since the board split has run there,
  and this changes its `machine` too.
- 1280x720 @ 30 on HSTX.
