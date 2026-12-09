from common import *


def build():
    s = Sheet('Peripherals', 'io.kicad_sch', 4, 'DVI/HDMI output (HSTX), microSD, USB host port')

    # ------------------------------------------------------------------ HDMI
    s.rect(10, 12, 150, 110, 'DVI OUTPUT ON HDMI CONNECTOR (HSTX, GPIO12-19) WITH EDID / DDC')
    tm = [('D2+', 'HDMI_D2_P', 'HSTX_D2_P'), ('D2-', 'HDMI_D2_N', 'HSTX_D2_N'), ('D1+', 'HDMI_D1_P', 'HSTX_D1_P'),
          ('D1-', 'HDMI_D1_N', 'HSTX_D1_N'), ('D0+', 'HDMI_D0_P', 'HSTX_D0_P'), ('D0-', 'HDMI_D0_N', 'HSTX_D0_N'),
          ('CK+', 'HDMI_CK_P', 'HSTX_CK_P'), ('CK-', 'HDMI_CK_N', 'HSTX_CK_N')]
    nets = {a: b for a, b, c in tm}
    nets.update({'+5V': 'PERIPH_5V', 'SCL': 'HDMI_SCL', 'SDA': 'HDMI_SDA', 'HPD': 'HDMI_HPD_C'})
    for n in ('2', '5', '8', '11', '17', '20', '21', '22', '23'): nets[n] = 'GND'
    J3 = s.local('HDMI-001', 'J3', 128, 60, value='HDMI-A', nets=nets, ref_at=(-6, -33.4, 'left'), val_at=(2.5, 33.6, 'left'))
    px = int(J3['D2+'].ux)
    for pin, cn, gn in tm:
        y = int(J3[pin].uy)
        s.series_r('220R', px - 20, y, (gn, cn))
        s.w((px, y), (px - 17, y)); s.lab(cn, px - 13, y)
        s.w((px - 23, y), (px - 32, y)); s.gl(gn, px - 32, y, 'left')
    s.pin_power(J3['GND'], 'GND')
    s.nc(J3['CEC'].pt); s.nc(J3['UTIL'].pt)
    # +5V via current-limited switch
    y5 = int(J3['+5V'].uy)
    U7 = s.local('SY6280AAC', 'U7', 48, y5 + 2, ref_at=(-6, -7.4, 'left'), val_at=(-6, -5.6, 'left'),
                 nets={'IN': '+5V', 'EN': '+3V3', 'OUT': 'PERIPH_5V', 'ISET': 'PERIPH_ISET', 'GND': 'GND'})
    ix, ox = int(U7['IN'].ux), int(U7['OUT'].ux)
    s.w((ix, y5), (22, y5)); s.rail_up('+5V', 22, y5); s.shunt_c('1uF', 30, y5, '+5V')
    s.w((ix, y5 + 2), (ix - 4, y5 + 2), (ix - 4, y5 + 14), (ix - 14, y5 + 14)); s.rail_up('+3V3', ix - 14, y5 + 14)
    s.pin_power(U7['GND'], 'GND')
    s.w((ox, y5), (px, y5)); s.lab('PERIPH_5V', ox + 22, y5)
    s.w((ox, y5 + 2), (ox + 4, y5 + 2)); s.pulldown('10k', ox + 4, y5 + 2, 'PERIPH_ISET')
    s.shunt_c('1uF', ox + 14, y5, 'PERIPH_5V')
    s.text('PERIPH_5V feeds the HDMI +5V pin and the PS/2 keyboard.  Ilim = 6800 / 10k = 0.68 A.\nEN is tied to +3V3 so the 5 V pull-ups (DDC, PS/2) are only powered while the\nRP2350 IO supply is up (GPIOs are 5 V tolerant only when IOVDD is present).', 16, y5 + 26)
    # DDC pull-ups to the switched 5 V (GPIO8/9 are 5 V tolerant digital pads)
    ysc, ysd, yhp = int(J3['SCL'].uy), int(J3['SDA'].uy), int(J3['HPD'].uy)
    s.R('2.2k', px - 6, y5 + 5, nets=('PERIPH_5V', 'HDMI_SCL')); s.w((px - 6, y5), (px - 6, y5 + 2)); s.w((px - 6, y5 + 8), (px - 6, ysc))
    s.w((px, ysc), (px - 12, ysc)); s.gl('HDMI_SCL', px - 12, ysc, 'left')
    s.R('2.2k', px - 30, y5 + 5, nets=('PERIPH_5V', 'HDMI_SDA')); s.w((px - 30, y5), (px - 30, y5 + 2)); s.w((px - 30, y5 + 8), (px - 30, ysd))
    s.w((px, ysd), (px - 36, ysd)); s.gl('HDMI_SDA', px - 36, ysd, 'left')
    # hot-plug detect divider (5 V -> 3.3 V)
    s.series_r('10k', px - 8, yhp, ('HDMI_HPD', 'HDMI_HPD_C'), ref_at=(-0.6, 1.6, 'right'), val_at=(0.6, 1.6, 'left'))
    s.w((px, yhp), (px - 5, yhp)); s.w((px - 11, yhp), (px - 24, yhp)); s.gl('HDMI_HPD', px - 24, yhp, 'left')
    s.pulldown('20k', px - 16, yhp, 'HDMI_HPD')
    s.text('HSTX lane order follows the connector pin order so the pairs route\nwithout crossing: CK = GPIO12/13, D0 = 14/15, D1 = 16/17, D2 = 18/19\n(even GPIO = negative leg). Lane/polarity mapping is set in firmware.\nEDID: DDC SDA/SCL on I2C0 (GPIO8/GPIO9), 2.2k pull-ups to PERIPH_5V; HPD on GPIO10.', 16, 27)

    # ------------------------------------------------------------------ PS/2 keyboard
    s.rect(10, 116, 150, 190, 'PS/2 KEYBOARD PORT (GPIO34 = DATA, GPIO35 = CLK)')
    J9 = s.local('DS1093-01-PN60', 'J9', 128, 150, value='PS/2', ref_at=(-6, -13.4, 'left'), val_at=(2.5, 13.6, 'left'),
                 nets={'+5V': 'PERIPH_5V', 'CLK': 'PS2_CLK_C', 'DATA': 'PS2_DATA_C', 'GND': 'GND', '7': 'GND', '8': 'GND', '9': 'GND'})
    px = int(J9['+5V'].ux)
    yv, yc, yd = int(J9['+5V'].uy), int(J9['CLK'].uy), int(J9['DATA'].uy)
    s.nc(J9['2'].pt); s.nc(J9['6'].pt)
    s.pin_power(J9['GND'], 'GND')
    s.w((px, yv), (36, yv)); s.lab('PERIPH_5V', 36, yv)
    s.shunt_c('10uF', 52, yv, 'PERIPH_5V', pkg='0805'); s.shunt_c('100nF', 62, yv, 'PERIPH_5V')
    # CLK: pull-up, series resistor, label
    s.R('4.7k', px - 6, yv + 5, nets=('PERIPH_5V', 'PS2_CLK_C')); s.w((px - 6, yv), (px - 6, yv + 2)); s.w((px - 6, yv + 8), (px - 6, yc))
    s.w((px, yc), (px - 13, yc)); s.series_r('100R', px - 16, yc, ('PS2_CLK', 'PS2_CLK_C'), ref_at=(-0.6, 1.6, 'right'), val_at=(0.6, 1.6, 'left'))
    s.w((px - 19, yc), (px - 24, yc)); s.gl('PS2_CLK', px - 24, yc, 'left')
    # DATA
    s.R('4.7k', px - 42, yv + 5, nets=('PERIPH_5V', 'PS2_DATA_C')); s.w((px - 42, yv), (px - 42, yv + 2)); s.w((px - 42, yv + 8), (px - 42, yd))
    s.w((px, yd), (px - 49, yd)); s.series_r('100R', px - 52, yd, ('PS2_DATA', 'PS2_DATA_C'), ref_at=(-0.6, 1.6, 'right'), val_at=(0.6, 1.6, 'left'))
    s.w((px - 55, yd), (px - 60, yd)); s.gl('PS2_DATA', px - 60, yd, 'left')
    s.text('Mini-DIN 6: 1 DATA, 3 GND, 4 +5V, 5 CLK (2 and 6 unused).  Open-drain bus with 4.7k pull-ups to 5 V:\ndrive the GPIO low or leave it as an input, never drive it high.', 16, 184)

    # ------------------------------------------------------------------ microSD
    s.rect(156, 12, 322, 92, 'microSD CARD (SDIO 4-BIT, SPI-COMPATIBLE PINS)')
    J4 = s.local('TF-01A', 'J4', 296, 58, value='microSD', ref_at=(-8, -13.4, 'left'), val_at=(2.5, 13.6, 'left'),
                 nets={'VDD': '+3V3', 'CMD': 'SD_CMD', 'DAT0': 'SD_D0', 'DAT1': 'SD_D1', 'DAT2': 'SD_D2', 'DAT3/CD': 'SD_D3',
                       'CLK': 'SD_CLK', 'DET': 'SD_DET', 'VSS': 'GND', '10': 'GND', '11': 'GND', '12': 'GND', '13': 'GND'})
    jx = int(J4['VDD'].ux)
    ry = int(J4['VDD'].uy) - 10
    yv = int(J4['VDD'].uy)
    s.w((jx, yv), (jx - 4, yv), (jx - 4, ry), (226, ry)); s.power('+3V3', 226, ry)
    s.shunt_c('10uF', 232, ry, '+3V3', pkg='0805'); s.shunt_c('100nF', 242, ry, '+3V3')
    for i, (pin, net) in enumerate([('CMD', 'SD_CMD'), ('DAT0', 'SD_D0'), ('DAT1', 'SD_D1'), ('DAT2', 'SD_D2'), ('DAT3/CD', 'SD_D3')]):
        y = int(J4[pin].uy); x = jx - 10 - 6 * i
        s.R('47k', x, ry + 5, nets=('+3V3', net), ref_at=(1.2, -1, 'left'), val_at=(1.2, 1, 'left'))
        s.w((x, ry), (x, ry + 2)); s.w((x, ry + 8), (x, y))
        s.w((jx, y), (jx - 40, y)); s.gl(net, jx - 40, y, 'left')
    for pin, net in (('CLK', 'SD_CLK'), ('DET', 'SD_DET')):
        y = int(J4[pin].uy)
        s.w((jx, y), (jx - 40, y)); s.gl(net, jx - 40, y, 'left')
    s.pin_power(J4['VSS'], 'GND')
    s.text('SDIO: CLK GPIO46, CMD GPIO47, D0-D3 GPIO40-43 (data pins as on the RP2350-PiZero).\nSPI mode: SCK = CLK, MOSI = CMD, MISO = D0, CS = D3 (SPI1).\nDET closes to GND with a card inserted; use the GPIO1 pull-up.', 160, 88)

    # ------------------------------------------------------------------ USB host
    s.rect(156, 98, 322, 180, 'USB HOST PORT (PIO-USB ON GPIO32/33)')
    yb = 150
    J2 = s.local('USB-231-ARY', 'J2', 300, yb, value='USB-A', ref_at=(-6, -7.4, 'left'), val_at=(2.5, 7.6, 'left'),
                 nets={'VBUS': 'VBUS_HOST', 'D+': 'USBA_D_P', 'D-': 'USBA_D_N', 'GND': 'GND', '5': 'GND', '6': 'GND'})
    jx = int(J2['VBUS'].ux)
    ydp, ydm, yvb = int(J2['D+'].uy), int(J2['D-'].uy), int(J2['VBUS'].uy)
    U9 = s.place('Power_Protection', 'USBLC6-2SC6', 'U9', 'USBLC6-2SC6', 272, ydp, lcsc='C7519', mpn='USBLC6-2SC6',
                 ref_at=(1, -5.6, 'left'), val_at=(1, 6.6, 'left'),
                 nets={'1': 'USBH_D_P', '6': 'USBA_D_P', '3': 'USBH_D_N', '4': 'USBA_D_N', '5': 'VBUS_HOST', '2': 'GND'})
    s.w((276, ydp), (jx, ydp)); s.w((276, ydm), (jx, ydm))
    s.pin_power(U9['2'], 'GND')
    rail = yvb - 22
    s.w((jx, yvb), (jx - 4, yvb), (jx - 4, rail), (232, rail))
    s.w((272, int(U9['5'].uy)), (272, rail))
    s.lab('VBUS_HOST', 276, rail)
    s.shunt_c('22uF', 262, rail, 'VBUS_HOST', pkg='0805'); s.shunt_c('22uF', 252, rail, 'VBUS_HOST', pkg='0805')
    U8 = s.local('SY6280AAC', 'U8', 224, rail + 2, ref_at=(-6, -7.4, 'left'), val_at=(-6, -5.6, 'left'),
                 nets={'IN': '+5V', 'EN': 'USBH_EN', 'OUT': 'VBUS_HOST', 'ISET': 'USBH_ISET', 'GND': 'GND'})
    assert int(U8['OUT'].ux) == 232
    s.w((232, rail + 2), (236, rail + 2)); s.pulldown('10k', 236, rail + 2, 'USBH_ISET')
    s.pin_power(U8['GND'], 'GND')
    s.w((216, rail), (190, rail)); s.rail_up('+5V', 190, rail); s.shunt_c('1uF', 198, rail, '+5V')
    s.w((216, rail + 2), (212, rail + 2), (212, rail + 20), (176, rail + 20)); s.gl('USBH_EN', 176, rail + 20, 'left')
    s.pullup('10k', 186, rail + 20, 'USBH_EN')
    s.text('Ilim = 6800 / 10k = 0.68 A', 220, rail + 16)
    # D- (lower row): jog down, pull-down, series resistor
    s.w((268, ydm), (264, ydm), (264, ydm + 4), (251, ydm + 4)); s.pulldown('15k', 258, ydm + 4, 'USBH_D_N')
    s.series_r('22R', 248, ydm + 4, ('USBH_DM', 'USBH_D_N'))
    s.w((245, ydm + 4), (240, ydm + 4)); s.gl('USBH_DM', 240, ydm + 4, 'left')
    # D+ (upper row): runs further left
    s.w((268, ydp), (215, ydp)); s.pulldown('15k', 222, ydp, 'USBH_D_P')
    s.series_r('22R', 212, ydp, ('USBH_DP', 'USBH_D_P'))
    s.w((209, ydp), (204, ydp)); s.gl('USBH_DP', 204, ydp, 'left')
    s.lab('USBA_D_P', 278, ydp); s.lab('USBA_D_N', 278, ydm + 0)
    s.pin_power(J2['GND'], 'GND')
    return s
