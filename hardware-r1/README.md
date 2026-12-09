# RP2350 Pi Console — rev A

An RP2350B board in the Raspberry Pi 3B+/5 outline (85 x 56 mm, four M2.5 holes on the Pi pattern) with a
Cisco-pinout RS-232 console port where the Ethernet jack would be.

KiCad 10 project. All parts are from the JLCPCB/LCSC catalogue; parts imported from EasyEDA live in the project
(`local.kicad_sym`, `local.pretty/`, `local.3dshapes/`). Everything is on the top side.

## What is on it

| Block | Parts | Notes |
|---|---|---|
| MCU | RP2350B (QFN-80), 12 MHz crystal, internal 1V1 SMPS | regulator layout copied from the Raspberry Pi minimal reference design |
| Flash / RAM | W25Q128JVSIQ 16 MB, APS6404L 8 MB PSRAM | flash is 16 MB because the 8 MB part is not a JLC basic part |
| Video | HDMI connector, DVI over HSTX (GPIO12-19), EDID on I2C0, hot-plug detect | 220 R series resistors; pairs hand-routed, not impedance controlled |
| USB | USB-C (5 V in + native USB device / BOOTSEL), USB-A host on PIO-USB | host VBUS switched and limited to 0.68 A |
| Console | SP3232 + RJ45, Cisco pinout, TX/RX activity on the jack LEDs | DTR-DSR loop on solder jumper JP1 (closed by default) |
| UART1 | 3-pin JST-SH like the Pi 5 debug header, RX/TX LEDs | 100 R series protection |
| Keyboard | PS/2 mini-DIN where the upper USB stack would be | 5 V open-drain with 4.7k pull-ups, GPIOs are 5 V tolerant |
| Storage | microSD (SDIO 4-bit or SPI) | card detect switch |
| Power | STM6601 push-button controller + P-FET load switch, TLV62569 3V3 buck | PWR: press = on, press = soft-off request, hold about 5 s = forced off |
| Buttons / LEDs | PWR, RESET, BOOT; PWR, ACT, UART1 RX/TX LEDs | |
| Debug | SWD on a 3-pin JST-SH, 1x6 expansion header (not fitted) | |

## GPIO map

| GPIO | Function | GPIO | Function |
|---|---|---|---|
| 0 | PSRAM chip select (XIP_CS1) | 28 / 29 | UART0 TX / RX (console) |
| 1 | SD card detect (low = present) | 30 / 31 | UART0 CTS / RTS (console) |
| 8 / 9 | HDMI DDC SDA / SCL (I2C0) | 32 / 33 | PIO-USB host D+ / D- |
| 10 | HDMI hot-plug detect | 34 / 35 | PS/2 DATA / CLK |
| 12 / 13 | HSTX CK- / CK+ | 36-39 | expansion header J8 |
| 14 / 15 | HSTX D0- / D0+ | 40-43 | SD D0-D3 |
| 16 / 17 | HSTX D1- / D1+ | 44 | PWR_HOLD (drive low to power off) |
| 18 / 19 | HSTX D2- / D2+ | 45 | PWR_INT_N (low while PWR is pressed) |
| 20 / 21 | UART1 TX / RX | 46 / 47 | SD CLK / CMD |
| 25 | ACT LED (high = on) | 2-7, 11, 22-24, 26 | unused |
| 27 | USB host VBUS enable (pulled up = on) | | |

Changed during layout, relative to the first schematic: SD CLK/CMD 30/31 -> 46/47, SD detect 46 -> 1, PSRAM CS 47 -> 0,
UART0 32-35 -> 28-31, PIO-USB 28/29 -> 32/33, PS/2 22/23 -> 34/35. The moves put each signal on the side of the
package facing its connector. Against the Waveshare RP2350-PiZero that means the SD clock/command and PIO-USB pins
differ (SD data pins are the same), so its examples need those pin numbers changed.

## PCB

* 4 layers, 1.6 mm: **F.Cu** signals + GND fill / **GND.Cu** unbroken ground plane / **PWR.Cu** 3V3 fill, 5 V runs and
  some signal runs / **B.Cu** signals, the 1V1 rail under the MCU, GND fill.
* Rules: 0.125 mm clearance, 0.15 mm tracks (0.14 mm for one neck between two capacitor pads), vias 0.5 / 0.3 mm.
  Inside JLCPCB's standard 4-layer capability.
* Hand-routed and locked: HSTX lanes, core regulator, 1V1 rail, crystal, native USB pair, HDMI DDC fan-out, 5 V distribution.
  Everything else was routed by the scripts in `tools/` (shortest connections first, then rip-up and re-lay).
  It is DRC-clean but not hand-tidied.
* Checks on the delivered files: ERC 0 violations, DRC 0 errors and 0 unconnected, schematic parity 0 issues.
  The remaining DRC warnings are footprint silkscreen that runs over the board edge under the overhanging connectors
  or touches a pad (the fab clips it). Reports are in `docs/`.

## Ordering from JLCPCB

`fab/rp2350-pi-console-gerbers.zip`, `fab/rp2350-pi-console-BOM-JLCPCB.csv`, `fab/rp2350-pi-console-CPL-JLCPCB.csv`.

* 4 layers, 1.6 mm, layer order F.Cu / GND.Cu (`.g1`) / PWR.Cu (`.g2`) / B.Cu. Confirm the order in the Gerber viewer.
* Top-side assembly only. J2 (USB-A), J5 (RJ45) and J9 (PS/2) are through-hole: order them as hand-soldered parts or fit them yourself.
* **Check every polarised part in JLC's placement preview before paying.** The CPL carries KiCad's rotations unchanged
  and JLC's reel orientation differs for some packages. L1 matters most: its dot must face C24 (the +1V1 side).
  The silkscreen has a dot at that end.
* Stock was thin for STM6601DS2BDM6F (C2067209) and the AOTA inductor (C42411119) when the parts were chosen.

## Bring-up notes

* Nothing here has been built or simulated. Power the board from a current-limited supply first and check 3V3 and 1V1
  before trusting it with a display or keyboard.
* The console port is wired as a Cisco *device* console pinout, so it wants the same rollover cable a Cisco port does.
* HSTX lane order is CK, D0, D1, D2 on GPIO12-19 with the even GPIO as the negative leg; set that in the HSTX pin mapping.
* PS/2 lines are open-drain to 5 V: drive low or float, never drive high.
* The 5 V feed to the USB host switch runs on PWR.Cu at 0.5-1.2 mm (inner copper is 0.5 oz); it is sized for the 0.68 A limit, not more.

## Regenerating

`tools/` holds the Python that generated the schematics and the board (schematic writer, placement table, hand routes,
plane fan-out, router, finishing, fab export). Paths inside are absolute to the machine it was written on; treat it as
a record of how the layout was made rather than a turnkey build.
