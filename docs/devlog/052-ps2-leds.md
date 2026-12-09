# 052: the PS/2 keyboard's lock lights

![The boot banner on hw2, PS/2 keyboard port on](img/052-ps2-leds.jpg)

The screen has nothing to say about this one: the result is three
LEDs on a keyboard the capture box can't see. Flashed (`console-debug`,
hw2); the user reports Num Lock lit from boot and Caps, Num and Scroll
Lock each following its key. Host tests (214, 10 of them new);
`pizero` and `console` build.

## Two bytes, each acknowledged

Devlog 051 gave the socket a way to send a byte. Lock lights are the
obvious second use: ED, the keyboard answers FA, one byte of bits, FA
again. Between the two the keyboard is not scanning its keys, so the
second byte must not dawdle.

Only one exchange can be on the wire, and Echo is already an exchange,
so the lights live with it in `lib/input/ps2link.c`. What was a flag
("an Echo is out") is now a small state: idle, Echo out, light command
out, bits due, bits out. A tick with nothing out picks what to say
next, lights before Echo.

The rules it follows:

- **Sent when they differ.** The link remembers what the keyboard shows
  and what is wanted (`ps2link_set_leds`, called every loop with the
  PS/2 keyboard's own `hidkbd_leds`). No waiting for silence: this is
  the answer to a Caps Lock that was just pressed.
- **AA means lights off.** A keyboard fresh from power-up is known to
  be dark. One found any other way, a cold boot, or our own reset with
  its lights still on, is unknown and gets them sent.
- **Only FA or FE ends a light exchange.** A scan code the keyboard had
  ready (the Caps Lock key coming back up) can arrive ahead of the FA.
- **The bits are fixed when the exchange begins.** Caps Lock twice,
  quickly, is two exchanges, not one with the second half changed.
- **Three tries per wish.** FE or silence starts over; after three it
  is left alone until the lights wanted change or a keyboard attaches.
  An adapter that eats commands costs three tries, not one a second.
- **Silence counts as a miss**, the same as an unanswered Echo, so an
  unplug in the middle of a light change is still noticed.

PS/2's bit order is Scroll, Num, Caps; HID's is Num, Caps, Scroll. The
translation is in `ps2link_set_leds` and has a test.

## A send that can't start

`ps2port_send` refuses when a line is low: the keyboard is mid-byte.
For Echo that never mattered, a byte from the keyboard being the proof
of life Echo was after. A light command has to go out eventually, so
the link now gets told (`ps2link_unsent`) and asks again at the next
tick, without the try being counted.

## Not done, not checked

- **No debug text of the exchange was captured.** The recorder that
  runs beside the bench test wrote an empty file for the third time
  (it works in the foreground and not in the background; not looked
  into). What stands behind "works" is the user watching the lights.
- **FE and a keyboard that ignores ED** are handled by rule and by the
  host tests; the bench keyboard just said FA.
- **One lock state per keyboard.** Caps Lock on the PS/2 keyboard does
  not light the USB keyboard's LED or change what it types, and the
  other way round. Deliberate so far (devlog 050).
- **Typematic rate** (F3) is the same exchange with another first byte.
  Not sent: `hidkbd` does its own repeat and ignores the keyboard's.
