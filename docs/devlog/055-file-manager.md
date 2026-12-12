# 055: a file manager, out of the file picker

![Tools > Files on hw2: the card's root, two hint lines of keys, "Receive files here" and "New folder..." above the folders](img/055-files.jpg)

054 ended with a picker that could choose a folder, make one and delete
things. Add listing files while doing so, and a way to rename, and
that is a file manager. So Tools > Files is not a new screen: it is the
same picker (`lib/setup/picker`), asked for everything at once.

| key | does |
|---|---|
| Enter on a file | sends it, ZMODEM or YMODEM, whichever the host answers |
| S on a file | sends it straight: its bytes, no protocol |
| Enter on "Receive files here" | receives into the folder shown |
| Enter on "New folder..." | type a name, Enter makes it |
| R | edit the entry's whole path: rename, or move |
| Del, then y | delete a file or an empty folder |
| Enter on a folder, `../` | walk |

When a transfer started from here ends, the manager comes back, in the
same folder, with the result on the status line.

## Rename is move

R turns the row into `To: /download/notes.txt_`: the full path, to be
edited. Change the end and the file is renamed; change the middle and
it is somewhere else. One operation, one `storage_rename`, no second
"move to..." dialog with a second folder picker inside the folder
picker. The folder named has to exist and the name has to be free:
nothing is created on the way and nothing is replaced. A path longer
than the box shows its end, where the typing is.

## Straight

"Send straight" is the transfer with nothing in it: the file's bytes
down the line and no more, for `cat > file` on a raw tty or anything
that just takes bytes. It lives next to the protocols in
`src/xfer_sd.c` (`xfer_sd_send_raw`) because it needs the same things
from the app (the line to itself, the status line, Esc to cancel) but
runs neither machine. Whatever the host says back meanwhile is thrown
away. Nothing checks arrival, and on a UART without flow control the
host can be overrun: that is what the protocols are for.

There is no straight receive. With no protocol there is no end of file
either, only a guess at one.

## How the picker took it

`picker_begin` had grown to five arguments in two days. It now takes a
`struct picker_wants`: hint, second hint line, the "this folder" row,
the new-folder row, whether files are listed, whether R renames, and
one letter that is the caller's own (`PICKER_OTHER`: the picker has no
idea that S means send). The new-folder name and the rename path share
one line editor. In `src/app.c` the manager is a fourth row of
`picker_uses`, next to Replay, Send and Receive, through the same
`open_picker` and `picker_key_pressed`.

The picker still never touches the card. It returns what the user
decided and the app calls `storage_mkdir`, `storage_remove` or
`storage_rename`.

## Tried on hw2

From Tools > Files, `console-debug`, the line on USB:

- `xfer-test.bin` (5000 bytes) sent straight, read raw off the port on
  the Mac: identical.
- R, path edited to `/download/moved.bin`: gone from the root, there in
  /download.
- Enter on it with `lrz` waiting: identical again.
- "Receive files here" in /download with `lsz`: the file appears in the
  list when the manager comes back.
- Both deleted with Del.

Host tests: 254, the picker's manager mode among them.

## Not done

- The list still stops at 64 entries per folder ("first 64" in the
  title).
- No recursive delete, no copy, no straight receive.

## Afterwards: where a tool sits is not what it is stored as

Files first went in at the bottom of the Tools menu, under About,
because "has no hotkey" was spelt "comes after `TOOL_HOTKEY_COUNT` in
the enum" and the enum was also the menu's order. Now each tool has a
line in `hotkey_slots` (`lib/setup/settings.c`): its slot in the stored
array, or `TOOL_NO_HOTKEY`. `settings_hotkey()` hands back the hotkey
or `nullptr`. The enum is only the menu's order, so Files sits under
Receive file where it belongs, and the stored record has not moved: on
hw2 the saved Ctrl+F3 and F12 still do what they did.

## And then there was one

With the manager sending and receiving, Tools > Send file and Receive
file were two more doors into the same room, each with its own picker
row. They are gone: the Tools menu has Files, and transfers start
there. Files took over Send file's hotkey slot, so it can be bound on
the Hotkeys page (and a key someone had on Send file opens Files);
Receive file's slot is free for whatever comes next.

Checked again on hw2 after the removal, through Tools > Files: 200 kB
by ZMODEM (`lsz` in, `lrz` back) and 60 kB by YMODEM (`lsb`, `lrb`),
both identical.
