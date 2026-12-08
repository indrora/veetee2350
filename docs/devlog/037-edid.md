# 037 — Asking the monitor what it is

*2026-12-07*

![hw2's boot banner with a "monitor:" line read from the capture dongle's EDID](img/037-edid.jpg)

The banner has a new line: `monitor: HJW HD TO USB (HDMI), prefers
1920x1080 @ 60; this mode: not listed`. The board asked the thing on the
other end of the cable what it is, and understood the answer.

The order is on purpose. Seven video modes exist and one had been tried
on the new board's HSTX output. Rather than try the other six by hand
and hope, read what the monitor says is safe first, and decide what to
offer from that afterwards. This entry is only the first half: it reads
and reports, and nothing acts on it yet.

## Two pieces

**`lib/edid`** is pure: 128-byte blocks in, a `struct edid_info` out. No
hardware headers, no allocation, host-tested. It reads the base block
(maker, name, size, range limits, established and standard timings, the
four descriptors) and a CTA-861 extension (video codes, the HDMI vendor
block, more detailed timings), and puts every mode it finds, once, in
one list with where it came from.

A library was considered first. libdisplay-info and edid-decode are the
real ones and both are desktop programs: allocation, C++ or a build
system we don't have, tens of kilobytes. What we need of EDID is about
300 lines and has been frozen since 2006, so it is written here.

The bytes come down a cable from a device we didn't make, so the parser
is written like that: checksum before believing anything, every offset
bounded by the block, fixed-size lists that say when they overflow, and
the monitor's name filtered to printable ASCII before it goes anywhere
near a terminal. There is a test that hands it an extension block whose
every length field lies.

**`lib/hal/ddc.c`** is the hardware half: I2C at 100 kHz, address 0x50,
write an offset, read 128 bytes, with time-outs. Its pins come from
`struct machine` (GPIO 8/9 here; the Waveshare board's 44/45 are filled
in from the schematic and have never been run). About 12 ms a block,
once at boot, behind the splash.

## It worked, and then the real ROM was wrong

First read off the board:

```
[edid] ok: HJW "HD TO USB" 2130, 1.3, 70 cm x 39 cm, HDMI, 1 ext,
       range yes 24-85 Hz 30-100 kHz max 300 MHz, tmds max 300 MHz
[edid] timing 0: 148500 kHz, h 1920+88+44+148 +, v 1080+4+5+36 +, 60 Hz
[edid] timing 1: 241700 kHz, h 2560+48+32+80 -, v 1440+2+5+34 -, 60 Hz
[edid] modes: 1920x1080@60 640x480@60 800x600@60 1024x768@60
       1280x720@60 256x160@60 ...
```

A 70 cm capture dongle is one thing. **256x160 @ 60** is another. The
standard says an unused "standard timing" slot is `01 01`; this ROM
writes `01 00`, six times, and taken at its word that is a 256-pixel
monitor. Ten tests built from the spec all passed and the first real
device found the hole. Any first byte of 0 or 1 is unused now, and both
of the dongle's blocks are in the tests, byte for byte, as
`test_real_monitor`.

Getting those bytes out was its own small fight: the stats log printed
all 256 at once and the debug text queue dropped most of them. It now
prints one 32-byte line a second, and a script listened for five laps.

## What it says about our modes

Of the terminal's seven modes this "monitor" lists three: 640x480 @ 60,
and 1280x720 at 30 and at 24 (CTA codes 62 and 60). It doesn't list
720x480, 800x480, 960x540 or 640x480 @ 72.

And yet the board in the picture is running **800x480**: the mode was
changed from SET-UP with the keyboard from devlog 036 while this was
being written, the dongle shows it, and the banner calls it "not
listed". So that is a second mode seen working on HSTX (60 frames/s, no
starved lines, worst line 8517 of a 9920-cycle budget), and a lesson for
the next step: a listing is a promise, but no listing is not a refusal.
`edid_lists_mode` says so in its comment. What "safe" means for an
unlisted mode (inside the range limits? under the TMDS ceiling?) is the
design question that comes next.

## Not done

- Nothing chooses a mode from this. Nothing re-reads on hot-plug; HPD
  (GPIO 10) isn't looked at.
- Only blocks 0 and 1. More need the E-DDC segment pointer.
- One monitor, and it is a capture dongle. A real one, and one that
  answers nothing, are both owed.
- `pio run -t upload` failed to find the board in BOOTSEL several times
  today, though the 1200-baud touch by hand followed by picotool works
  every time. Not understood; possibly timing in PlatformIO's wait.
