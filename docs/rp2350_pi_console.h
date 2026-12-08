/*
 * RP2350 Pi Console, rev A -- board definition
 *
 * pico-sdk style board header. To use it:
 *
 *     set(PICO_BOARD rp2350_pi_console)
 *     set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards)   # the directory this file is in
 *
 * before pico_sdk_init(), or just #include it for the pin names.
 *
 * Pin numbers are taken from the rev A schematic (mcu.kicad_sch). The Waveshare column in the
 * comparison at the end is taken from the Waveshare RP2350-PiZero schematic PDF.
 *
 * Nothing here has run on hardware yet: the board has not been built.
 */

// -----------------------------------------------------
// NOTE: THIS HEADER IS ALSO INCLUDED BY ASSEMBLER SO
//       SHOULD ONLY CONSIST OF PREPROCESSOR DIRECTIVES
// -----------------------------------------------------

// pico_cmake_set PICO_PLATFORM=rp2350
#ifdef pico_board_cmake_set
pico_board_cmake_set(PICO_PLATFORM, rp2350)
#endif

#ifndef _BOARDS_RP2350_PI_CONSOLE_H
#define _BOARDS_RP2350_PI_CONSOLE_H

// For board detection
#define RP2350_PI_CONSOLE
#define RP2350_PI_CONSOLE_REV_A

// --- RP2350 VARIANT ---
// RP2350B (QFN-80, GPIO0-47)
#define PICO_RP2350A 0

// --- CLOCK ---
// 12 MHz crystal, the SDK default. Nothing to set.

// --- FLASH ---
// W25Q128JVSIQ, 16 MB, on QSPI CS0
#define PICO_BOOT_STAGE2_CHOOSE_W25Q080 1

#ifndef PICO_FLASH_SPI_CLKDIV
#define PICO_FLASH_SPI_CLKDIV 2
#endif

// pico_cmake_set_default PICO_FLASH_SIZE_BYTES = (16 * 1024 * 1024)
#ifdef pico_board_cmake_set_default
pico_board_cmake_set_default(PICO_FLASH_SIZE_BYTES, (16 * 1024 * 1024))
#endif
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (16 * 1024 * 1024)
#endif

// pico_cmake_set_default PICO_RP2350_A2_SUPPORTED = 1
#ifdef pico_board_cmake_set_default
pico_board_cmake_set_default(PICO_RP2350_A2_SUPPORTED, 1)
#endif
#ifndef PICO_RP2350_A2_SUPPORTED
#define PICO_RP2350_A2_SUPPORTED 1
#endif

// --- PSRAM ---
// APS6404L, 8 MB, shares the QSPI bus with the flash. Chip select is XIP_CS1n on GPIO0:
// gpio_set_function(RP2350_PI_CONSOLE_PSRAM_CS_PIN, GPIO_FUNC_XIP_CS1), then set up QMI M1.
// Mapped at 0x11000000 once QMI is configured.
#define RP2350_PI_CONSOLE_PSRAM_CS_PIN      0
#define RP2350_PI_CONSOLE_PSRAM_SIZE_BYTES  (8 * 1024 * 1024)

// --- LED ---
// ACT, white, active high
#ifndef PICO_DEFAULT_LED_PIN
#define PICO_DEFAULT_LED_PIN 25
#endif

// --- UART0: RS-232 console on the RJ45 (Cisco pinout, through an SP3232) ---
// This is the SDK default UART, so stdio_uart comes out of the RJ45 at RS-232 levels.
// CTS/RTS are wired; the DTR-DSR pair is only looped at the jack (JP1), not connected to the MCU.
#ifndef PICO_DEFAULT_UART
#define PICO_DEFAULT_UART 0
#endif
#ifndef PICO_DEFAULT_UART_TX_PIN
#define PICO_DEFAULT_UART_TX_PIN 28
#endif
#ifndef PICO_DEFAULT_UART_RX_PIN
#define PICO_DEFAULT_UART_RX_PIN 29
#endif
#define RP2350_PI_CONSOLE_UART0_TX_PIN   28
#define RP2350_PI_CONSOLE_UART0_RX_PIN   29
#define RP2350_PI_CONSOLE_UART0_CTS_PIN  30
#define RP2350_PI_CONSOLE_UART0_RTS_PIN  31

// --- UART1: 3-pin JST-SH, Raspberry Pi debug-connector pinout, 3V3 logic ---
#define RP2350_PI_CONSOLE_UART1_TX_PIN   20
#define RP2350_PI_CONSOLE_UART1_RX_PIN   21

// --- DVI out on HSTX ---
// HSTX is fixed to GPIO12-19; HSTX output bit n drives GPIO(12 + n).
// Lane order is CK, D0, D1, D2 and the EVEN GPIO is the NEGATIVE leg of every pair.
#define RP2350_PI_CONSOLE_HSTX_CK_N_PIN  12
#define RP2350_PI_CONSOLE_HSTX_CK_P_PIN  13
#define RP2350_PI_CONSOLE_HSTX_D0_N_PIN  14
#define RP2350_PI_CONSOLE_HSTX_D0_P_PIN  15
#define RP2350_PI_CONSOLE_HSTX_D1_N_PIN  16
#define RP2350_PI_CONSOLE_HSTX_D1_P_PIN  17
#define RP2350_PI_CONSOLE_HSTX_D2_N_PIN  18
#define RP2350_PI_CONSOLE_HSTX_D2_P_PIN  19

// The same thing as HSTX bit indices (index into hstx_ctrl_hw->bit[]). The _P bit gets the lane
// data (or clock); the _N bit, one below it, gets the same setting plus the invert flag.
#define RP2350_PI_CONSOLE_HSTX_CK_P_BIT  1
#define RP2350_PI_CONSOLE_HSTX_D0_P_BIT  3
#define RP2350_PI_CONSOLE_HSTX_D1_P_BIT  5
#define RP2350_PI_CONSOLE_HSTX_D2_P_BIT  7
#define RP2350_PI_CONSOLE_HSTX_FIRST_PIN 12
#define RP2350_PI_CONSOLE_HSTX_PIN_COUNT 8

// --- HDMI DDC (EDID) and hot-plug ---
// DDC is I2C0, wired straight to the connector with 2.2k pull-ups to the switched 5 V rail
// (the GPIOs are 5 V tolerant while IOVDD is up). Leave the internal pull-ups off.
// It is the only I2C bus on the board, so it is also the SDK default.
#ifndef PICO_DEFAULT_I2C
#define PICO_DEFAULT_I2C 0
#endif
#ifndef PICO_DEFAULT_I2C_SDA_PIN
#define PICO_DEFAULT_I2C_SDA_PIN 8
#endif
#ifndef PICO_DEFAULT_I2C_SCL_PIN
#define PICO_DEFAULT_I2C_SCL_PIN 9
#endif
#define RP2350_PI_CONSOLE_HDMI_SDA_PIN   8
#define RP2350_PI_CONSOLE_HDMI_SCL_PIN   9
// High = a sink is attached. The connector's 5 V HPD line through a 10k / 20k divider.
#define RP2350_PI_CONSOLE_HDMI_HPD_PIN   10
#define RP2350_PI_CONSOLE_EDID_I2C_ADDR  0x50

// --- USB host on PIO (USB-A) ---
// D+ / D- are adjacent with D- = D+ + 1 (Pico-PIO-USB "DPDM" pinout).
// GPIO32/33 are above the default PIO window: the PIO block that runs the host must have its
// GPIO base set to 16 (pio_set_gpio_base(pio, 16)) before the program is loaded.
#define RP2350_PI_CONSOLE_USBH_DP_PIN    32
#define RP2350_PI_CONSOLE_USBH_DM_PIN    33
// Enable of the VBUS switch (SY6280, about 0.68 A limit). Pulled up on the board, so the port is
// powered whenever the pin is left as an input. Drive low to cut VBUS.
#define RP2350_PI_CONSOLE_USBH_VBUS_EN_PIN    27
#define RP2350_PI_CONSOLE_USBH_VBUS_EN_STATE  1

#ifndef PICO_DEFAULT_PIO_USB_DP_PIN
#define PICO_DEFAULT_PIO_USB_DP_PIN 32
#endif
#ifndef PICO_DEFAULT_PIO_USB_VBUSEN_PIN
#define PICO_DEFAULT_PIO_USB_VBUSEN_PIN 27
#endif
#ifndef PICO_DEFAULT_PIO_USB_VBUSEN_STATE
#define PICO_DEFAULT_PIO_USB_VBUSEN_STATE 1
#endif
// Picked up by Pico-PIO-USB's PIO_USB_DEFAULT_CONFIG
#ifndef PIO_USB_DP_PIN_DEFAULT
#define PIO_USB_DP_PIN_DEFAULT 32
#endif

// --- PS/2 keyboard (6-pin mini-DIN) ---
// Open-drain to 5 V with 4.7k pull-ups: drive low or release, never drive high.
// (Also above GPIO31: a PIO-based PS/2 receiver needs the GPIO base 16 window as well.)
#define RP2350_PI_CONSOLE_PS2_DATA_PIN   34
#define RP2350_PI_CONSOLE_PS2_CLK_PIN    35

// --- microSD ---
// 4-bit SDIO. All six lines sit in GPIO40-47, so a PIO SDIO driver needs GPIO base 16.
#define RP2350_PI_CONSOLE_SD_D0_PIN      40
#define RP2350_PI_CONSOLE_SD_D1_PIN      41
#define RP2350_PI_CONSOLE_SD_D2_PIN      42
#define RP2350_PI_CONSOLE_SD_D3_PIN      43
#define RP2350_PI_CONSOLE_SD_CLK_PIN     46
#define RP2350_PI_CONSOLE_SD_CMD_PIN     47
// Card-detect switch to GND, low = card present. No external pull-up: enable the GPIO pull-up.
#define RP2350_PI_CONSOLE_SD_DET_PIN     1

// pico-sdk SD names
#ifndef PICO_SD_CLK_PIN
#define PICO_SD_CLK_PIN 46
#endif
#ifndef PICO_SD_CMD_PIN
#define PICO_SD_CMD_PIN 47
#endif
#ifndef PICO_SD_DAT0_PIN
#define PICO_SD_DAT0_PIN 40
#endif
// 1 or 4
#ifndef PICO_SD_DAT_PIN_COUNT
#define PICO_SD_DAT_PIN_COUNT 4
#endif
// 1 or -1
#ifndef PICO_SD_DAT_PIN_INCREMENT
#define PICO_SD_DAT_PIN_INCREMENT 1
#endif

// The same card in SPI mode lands on hardware SPI1 (SCK 46, TX 47, RX 40); CS is a plain GPIO.
#ifndef PICO_DEFAULT_SPI
#define PICO_DEFAULT_SPI 1
#endif
#ifndef PICO_DEFAULT_SPI_SCK_PIN
#define PICO_DEFAULT_SPI_SCK_PIN 46
#endif
#ifndef PICO_DEFAULT_SPI_TX_PIN
#define PICO_DEFAULT_SPI_TX_PIN 47
#endif
#ifndef PICO_DEFAULT_SPI_RX_PIN
#define PICO_DEFAULT_SPI_RX_PIN 40
#endif
#ifndef PICO_DEFAULT_SPI_CSN_PIN
#define PICO_DEFAULT_SPI_CSN_PIN 43
#endif
#define RP2350_PI_CONSOLE_SD_SPI_SCK_PIN   46
#define RP2350_PI_CONSOLE_SD_SPI_MOSI_PIN  47
#define RP2350_PI_CONSOLE_SD_SPI_MISO_PIN  40
#define RP2350_PI_CONSOLE_SD_SPI_CS_PIN    43

// --- Power button (STM6601) ---
// PWR_HOLD: pulled up on the board, so a blank or crashed MCU stays powered.
//           Drive LOW to switch the board off.
// PWR_INT_N: low while the PWR button is held. Treat a press as a soft-off request:
//           flush, then drive PWR_HOLD low. Holding the button about 5 s forces power off
//           in hardware whatever the firmware is doing.
#define RP2350_PI_CONSOLE_PWR_HOLD_PIN   44
#define RP2350_PI_CONSOLE_PWR_INT_N_PIN  45

// --- Expansion header J8 (1x6, 2.54 mm, not fitted) ---
// Pin 1 = 3V3, pins 2-5 = GPIO36-39, pin 6 = GND
#define RP2350_PI_CONSOLE_EXP0_PIN       36
#define RP2350_PI_CONSOLE_EXP1_PIN       37
#define RP2350_PI_CONSOLE_EXP2_PIN       38
#define RP2350_PI_CONSOLE_EXP3_PIN       39

// Not connected to anything: GPIO2-7, 11, 22-24, 26.
// Not on a GPIO: RESET button (RUN), BOOT button (QSPI_SS), SWD (3-pin JST-SH),
// native USB device on the USB-C socket.

/*
 * ---------------------------------------------------------------------------------------------
 * Differences from the Waveshare RP2350-PiZero (the base design)
 * ---------------------------------------------------------------------------------------------
 *
 * Same on both: RP2350B, 12 MHz crystal, W25Q128 16 MB flash on QSPI CS0, native USB on a USB-C
 * socket, SD data lines D0-D3 on GPIO40-43, SD in SPI mode on SPI1 with MISO 40 and CS 43.
 *
 * Function             Waveshare RP2350-PiZero            This board
 * -------------------  ---------------------------------  -------------------------------------
 * DVI method           PIO (GPIO32-39 are not HSTX pins)  HSTX
 * DVI D2  +/-          GPIO32 / 33                        GPIO19 / 18
 * DVI D1  +/-          GPIO34 / 35                        GPIO17 / 16
 * DVI D0  +/-          GPIO36 / 37                        GPIO15 / 14
 * DVI CLK +/-          GPIO38 / 39                        GPIO13 / 12
 * DVI pair polarity    even GPIO is +                     even GPIO is -
 * DDC SDA / SCL        GPIO44 / 45 (I2C0)                 GPIO8 / 9 (I2C0)
 * HDMI CEC             GPIO46                             not connected
 * HDMI hot-plug        not connected                      GPIO10
 * SD CLK / CMD         GPIO30 / 31                        GPIO46 / 47
 * SD SPI SCK / MOSI    GPIO30 / 31 (SPI1)                 GPIO46 / 47 (SPI1)
 * SD card detect       none                               GPIO1, low = present
 * PSRAM chip select    GPIO47 (footprint, not fitted)     GPIO0 (APS6404L fitted)
 * PIO-USB D+ / D-      GPIO28 / 29, USB-C socket          GPIO32 / 33, USB-A socket
 * PIO-USB VBUS         always on                          switched, GPIO27, 0.68 A limit
 * UART on a connector  UART1 GPIO4 / 5 on the 40-pin      UART0 GPIO28-31 as RS-232 on RJ45,
 *                      header (3V3)                       UART1 GPIO20 / 21 on 3-pin JST-SH
 * PS/2 keyboard        none                               GPIO34 / 35
 * User LED             none (power LED only)              GPIO25
 * 40-pin header        GPIO0-27                           none (GPIO36-39 on J8)
 * Power                always on, Li-ion charger and      push-button controller on GPIO44 / 45,
 *                      battery header                     no battery support
 *
 * What that means when porting Waveshare example code:
 *
 *  - DVI: their examples drive GPIO32-39 from PIO. This board's lanes are on the HSTX pins, so
 *    use an HSTX DVI driver and give it the lane map above. A PIO DVI driver can also be pointed
 *    at GPIO12-19, but mind the reversed pair polarity.
 *  - SD: only CLK and CMD moved, and they are no longer below the data lines. A driver that
 *    assumes CLK/CMD/D0 are consecutive needs the pins given separately.
 *  - PIO-USB: the pin numbers change AND GPIO32/33 need the PIO block's GPIO base set to 16.
 *    On the Waveshare board GPIO28/29 are reachable with the default base of 0, so its examples
 *    never set it. Check that the PIO-USB version you use can do this.
 *  - PSRAM: change the XIP_CS1 pin from 47 to 0. GPIO47 is SD CMD here.
 *  - EDID: I2C0 moved from GPIO44/45 to GPIO8/9. GPIO44/45 are the power-button pins here, and
 *    driving GPIO44 low switches the board off.
 *  - Anything using the 40-pin header has no equivalent.
 */

#endif
