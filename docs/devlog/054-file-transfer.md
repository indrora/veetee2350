# 054: files over the line (YMODEM, ZMODEM), and a build with no card

![hw2 receiving a 6 MB file from lsz: "Receive big.bin 1.0M/6.0M Z" in the status line](img/054-zmodem-receive.jpg)

Tools > Receive file and Tools > Send file, the two entries the hotkey
table has had slots for since devlog 022. The host runs lrzsz; the
VeeTee speaks whichever of ZMODEM and YMODEM answers. Flashed
(`console-debug`, hw2, the line on USB) and run against lrzsz 0.13.1
from Homebrew, each file there and back and compared:

| | to the card | back again | |
|---|---|---|---|
| ZMODEM | `lsz zrand.bin`, 150,000 bytes | `lrz` | identical |
| YMODEM | `lsb yrand.bin`, 40,000 bytes | `lrb` | identical |
| ZMODEM | `lsz big.bin`, 6,000,000 bytes | | 24.4 s, about 246 kB/s |

Host tests: 253, 29 of them new (12 YMODEM, 14 ZMODEM, the picker's
folder mode, new-folder row and delete). `pizero`,
`console` and both `-ndb` and `-debug` variants build.

## No XMODEM

The ask was XMODEM. XMODEM has no file name and no length, so every
received file would need a name invented for it and would end in up to
127 bytes of padding. Asked which way to cut that, the answer was "make
it YMODEM/ZMODEM then", and later "skip XMODEM". So there is none.

## Two state machines that never wait

Everything else that talks to the card blocks for it, and that is fine:
a block's read or write, then back to the main loop. A file transfer is
different. It lasts minutes, and the loop has a watchdog, a keyboard to
poll (Esc cancels) and USB to service. The classic implementations
(Menie's `xmodem.c`, NuttX's `system/zmodem`, which the old plan meant
to port) are written as loops around a blocking `getc`.

So `lib/ymodem` and `lib/zmodem` are written here, both to one shape:
bytes in (`*_feed`), the time in (`*_poll`), bytes out through a
callback that may take fewer than offered. That last part is not
politeness: `serial_write` drops what its ring has no room for, and a
1 K block is bigger than the ring. Each machine keeps its outgoing
frame and offers the rest next turn, and does not start the clock on an
answer until the question has finished leaving (at 300 baud a 1 K block
takes half a minute).

Both are pure: no pico-sdk, no allocation, no file system. The card
arrives as five callbacks (`src/xfer_sd.c`), so the host tests wire a
sender to a receiver in memory and flip, drop and dribble bytes between
them.

## Nobody is asked which protocol

There is no setting. Both machines start, and the first to hear its
own kind keeps the line; the other is dropped without a word.

It works because the openings can't be mistaken for each other.
Receiving, we say `C` and a ZRINIT header. `sb` wants the `C`; the
header is lowercase hex with a single CAN in it, and a cancel needs two
together. `sz` wants the header and ignores the `C`. Sending, YMODEM
says nothing until asked, and ZMODEM's ZRQINIT makes a waiting `rz`
repeat itself at once. What comes back carries a CRC either way. The
status line says which it turned out to be: the `Z` in the capture.

## What the tests found, and what the bench found

Three things, none of which were found by reading the code again.

**Both ends giving up on the same tick.** YMODEM, the `C` after the
header's ACK lost: the receiver repeats it after 10 s, and the sender
had been waiting 10 s for it. The sender now waits a minute.

**A file begun twice.** A ZMODEM receiver says ZRINIT when it starts
and again when it sees ZRQINIT, and a sender answers every ZRINIT with
a ZFILE. The second ZFILE arrived after data had started and restarted
the file. Now a ZFILE while a file is open only gets our position
repeated, and our own sender answers the first ZRINIT only.

**Tools nobody could bind.** `tool_ready()` still said Send and Receive
weren't built, so SET-UP's Hotkeys page left them out. Found on the
way to pressing the key.

## On a line that can't hold the host off

ZMODEM streams: the sender does not wait for anything. Over USB, or a
UART with RTS/CTS, the bytes that arrive during a card write wait in
the line's own buffers. A UART with no flow control has only its
receive ring, so there the receiver advertises a 1 KiB window and the
sender stops for a ZACK that often. If the ring overflows anyway, the
CRC says so and ZRPOS asks for the bytes again; nothing bad is written,
because a subpacket goes to the card only after its check passes.

That path is exercised by the host tests and has not been on a real
UART yet.

## Where to put it, and one picker

![Tools > Receive file: /download with "Save here" chosen, the way up below it](img/054-receive-where.jpg)

Receive first went straight to `/download`. Now it asks: the picker
opens there with "Save here" already chosen, so Enter is the old
behaviour and anything else is a walk through the folders. The next
Receive opens wherever the last one saved. Tried on hw2 by saving a
file to the card's root and sending it back from there: identical.

This is the same picker Replay and Send use, not a second one. It
learnt one thing (`picker_begin`'s `here`: a first row that means "this
folder", and files left out, since Enter on one would mean nothing),
and the app's three uses became rows of one table, `picker_uses` in
`src/app.c`: a hint, whether a folder is wanted, where it last was, and
the function that gets the answer. One opener, one key handler. Before
that there was a flag saying "this picker sends", and a third use would
have needed a second flag.

### A new folder, from the same box

![The picker's "New folder" row turned into a line to type on: "New folder: inbox_"](img/054-new-folder.jpg)

The folder you want is often one that isn't there yet. Under "Save
here" there is now "New folder...": Enter turns the row into a line to
type on, Enter again makes the folder and steps into it with "Save
here" chosen, so a third Enter starts the transfer. Esc while typing
goes back to the list. The name can't hold what FAT forbids, can't
start with a dot (the picker hides those) and stops at 32 characters.

The picker still never touches the card: it collects the name and
returns `PICKER_CREATE`; the app does the `storage_mkdir`. Only Receive
asks for the row (`create` in its `picker_uses` entry). On hw2: made
`/download/inbox`, received a file into it, sent it back, identical.

### And taking things away again

![Del on a folder in the Send picker: the hint line asks "Delete this?  y: delete  any other key: keep"](img/054-delete-ask.jpg)

Every test above left a file on the card and nothing could remove it.
Del on a file or folder, in any use of the picker, puts "Delete this?"
on the hint line. Only a typed `y` is yes; Enter and Esc are no, since
those are the keys a hand is already on. The list comes back with the
selection where it was.

Deliberately small: no undo, no recursion. A folder with anything in it
is refused ("folder not empty" on the status line), and so is every
delete while any file is open, a capture or the printer's included,
because the driver can't tell whose file a handle is and pulling one
from under its writer is how cards get corrupted. As before the picker
only asks (`PICKER_DELETE`); `storage_remove` is new in the card driver
and the app calls it. On hw2: the non-empty `/download/inbox` refused,
then its file deleted, then the folder.

## NDB: no card at all

![Tools > Send file: the picker over the card's root](img/054-send-picker.jpg)

`pizero-ndb` and `console-ndb` (`-DVEETEE_NO_STORAGE`) leave the SD
driver out. `src/storage_none.c` stands in for `storage_sd.cpp`, every
call failing as with an empty slot, so the card's users are compiled
unchanged and none grew an `#ifdef`. `storage_present()` is the one new
question: the Tools menu leaves the card's tools out, their hotkeys say
"No card support in this build", and a saved card font or scheme falls
back to the built-in one without a Configuration Error. About 21 KB of
flash and 3 KB of RAM saved.

Built for both boards; not flashed. It has no automation HID to press
its keys with, being a release build.

## Left for later

- Auto-start: `sz` on the host could open Receive by itself, from the
  ZRQINIT in the byte pre-pass (the old plan's step 7).
- Resume. A file always starts at 0 and replaces what was there.
- `sz -8` (8 K subpackets) is refused, with a reason.
- The windowed path on a real UART, and both protocols on the Waveshare
  board.
