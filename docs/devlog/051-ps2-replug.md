# 051: is anyone there? PS/2 unplug and replug

![The boot banner with "PS/2 keyboard attached" on the status line](img/051-ps2-replug.jpg)

A cold boot with a PS/2 keyboard in hw2's socket and nothing typed: the
status line found it by asking. Flashed (`console-debug`, hw2). The
keyboard was then pulled and put back by hand: "removed", "attached",
and it typed again. Host tests (204, 13 of them new); `pizero` and
`console` build; core 1 audit clean.

## The problem with listening

Devlog 050 left the socket receive-only, and a receive-only port cannot
see an unplug: the board pulls both lines up, so an empty socket looks
exactly like a keyboard nobody is touching. That matters once. Pull the
plug with a key down and the release never arrives, so the key repeats
for ever.

A plug going *in* is audible: a keyboard says AA (self-test passed)
when it powers up. But not at a cold boot, when it says so before the
port is listening.

So the port has to talk. Echo (EE) is the command for it: the keyboard
answers EE and changes nothing about itself.

## Sending, in the same state machine

Host-to-device PS/2 is the odd half of the protocol. The host holds
the clock low for 100 us to ask for the bus, pulls data low, lets the
clock go, and then the *device* clocks the byte in, the host changing
the data line after each falling edge. Ten bits (eight data, odd
parity, stop), then one more pulse from the device with data held low:
its acknowledge.

The edges are 30-50 us apart, so for the reason the receiver is a PIO
program (devlog 033), the sender is one too. Eleven instructions,
placed in front of the receiver's three, in the same state machine:

     0: set  pindirs, 0b10       ; clock low: bus request
     1: set  x, 9
     2: jmp  x-- 2          [31] ; 160 us
     3: set  pindirs, 0b11       ; data low too: the start bit
     4: set  pindirs, 0b01  [31] ; let the clock go
     5: set  x, 9
     6: wait 0 pin CLOCK
     7: out  pindirs, 1          ; next bit
     8: wait 1 pin CLOCK
     9: jmp  x-- 6
    10: wait 0 pin CLOCK         ; the acknowledge pulse
    11: (the receiver)

Three things about it:

- **It falls through into the receiver.** The answer comes about a
  millisecond after the acknowledge, and the main loop can be away for
  45 ms writing flash. With no CPU in the hand-over there is nothing to
  be late.
- **Only `pindirs` ever changes.** The lines are open-collector to 5 V.
  The pins' output value is set to 0 once and the program switches
  output enables: a 1 pulls a line low, a 0 lets the pull-up have it.
  The bits in the OSR are therefore inverted, and the stop bit is just
  a tenth bit. No instruction in the program can drive a line high.
- **No TX FIFO.** The receiver has both FIFOs joined for itself. The
  ten bits are loaded with instructions executed directly while the
  state machine is stopped: five at a time through X into the ISR,
  across to the OSR, shifted down to the bottom.

If nobody clocks the byte in within 25 ms, the next `ps2port_read`
gives it up and lets the data line go.

It worked on the first flash, which after devlog 050 felt suspicious:

    [ps2] present=1 answers=1 misses=0 pio0 sm0 base 16 pc 12 fifo 0
          clk=1 data=1 bad=0 sent=7 unclocked=0

## Deciding

What the answers mean is `lib/input/ps2link.c`: pure, no hardware, 13
host tests. Its rules:

- Any byte proves the keyboard is there. Echo goes out only after a
  second of silence, so it never lands in the middle of typing, and a
  held key's typematic bytes keep it away altogether.
- An Echo unanswered for 100 ms is a miss; the retry comes 200 ms
  later; two in a row is "removed". At most about 1.4 s from the pull to the message.
- AA is always "attached", even if we thought one was there: a swap
  quicker than the Echo.
- A keyboard that has never answered an Echo is never "removed". Some
  adapters and KVMs eat commands, and those would otherwise be removed
  a second after every keystroke.
- An empty socket is asked once a second for ever. That is what finds
  the keyboard at a cold boot.

On either event the app starts the scan-code decoder over and tells
its `hidkbd` that everything is up.

## On the bench

Pulled and replugged by the user, who reported the status line
following both ways and the keyboard typing afterwards. The debug
text of that run was not recorded (the recorder's file came back
empty), so what stands behind it is their eyes and the port's counters
read just after: 6 Echoes nobody clocked, which is the time it was
out, then answering again with no bad frames.

## Not done, not checked

- **Unplugging with a key held** was offered as a test and not
  confirmed either way. The host tests cover the logic; the bench has
  not seen the repeat stop.
- **Lock LEDs.** The sender is what they needed (ED, wait for FA, the
  LED byte, FA), but nothing sends them yet.
- **A keyboard that ignores Echo** is handled by rule, not by a
  keyboard: none on the bench.
- **The USB-pin fallback** stays receive-only and is still unretried
  since devlog 050.
- Probing an empty socket holds its data line low for up to 25 ms a
  second. Hot-plugging into that has only been tried the few times
  above.
