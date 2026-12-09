from common import *
from common import _reg, _p

_reg(make_box_symbol('APS6404L-3SQR-SN', 'U', left=[_p('1', '~{CE}', 'input')],
    right=[_p('6', 'SCLK', 'input'), _p('5', 'SI/SIO0', 'bidirectional'), _p('2', 'SO/SIO1', 'bidirectional'),
           _p('3', 'SIO2', 'bidirectional'), _p('7', 'SIO3', 'bidirectional')],
    top=[_p('8', 'VCC', 'power_in')], bottom=[_p('4', 'VSS', 'power_in')],
    footprint='Package_SO:SOIC-8_3.9x4.9mm_P1.27mm', desc='64 Mbit (8 MB) QSPI PSRAM, 3.3 V, SOP-8',
    extra_props={'LCSC': 'C5333729', 'MPN': 'APS6404L-3SQR-SN'}, width=17.78))

GPIO = {0: 'PSRAM_CS', 1: 'SD_DET', 8: 'HDMI_SDA', 9: 'HDMI_SCL', 10: 'HDMI_HPD',
        12: 'HSTX_CK_N', 13: 'HSTX_CK_P', 14: 'HSTX_D0_N', 15: 'HSTX_D0_P', 16: 'HSTX_D1_N', 17: 'HSTX_D1_P',
        18: 'HSTX_D2_N', 19: 'HSTX_D2_P', 20: 'UART1_TX', 21: 'UART1_RX', 27: 'USBH_EN',
        28: 'UART0_TX', 29: 'UART0_RX', 30: 'UART0_CTS', 31: 'UART0_RTS',
        32: 'USBH_DP', 33: 'USBH_DM', 34: 'PS2_DATA', 35: 'PS2_CLK',
        40: 'SD_D0', 41: 'SD_D1', 42: 'SD_D2', 43: 'SD_D3', 44: 'PWR_HOLD', 45: 'PWR_INT_N',
        46: 'SD_CLK', 47: 'SD_CMD'}
HEADER = {36: 'GPIO36', 37: 'GPIO37', 38: 'GPIO38', 39: 'GPIO39'}


def build():
    s = Sheet('MCU', 'mcu.kicad_sch', 3, 'RP2350B, core regulator, flash, PSRAM, clock, debug')
    cx, cy = 150, 118
    nets = {'RUN': 'RUN', 'USB_DM': 'USB_DM', 'USB_DP': 'USB_DP', '~{QSPI_SS}': 'QSPI_SS', 'QSPI_SCLK': 'QSPI_SCLK',
            'QSPI_SD0': 'QSPI_SD0', 'QSPI_SD1': 'QSPI_SD1', 'QSPI_SD2': 'QSPI_SD2', 'QSPI_SD3': 'QSPI_SD3',
            'XIN': 'XIN', 'XOUT': 'XOUT', 'SWCLK': 'SWCLK', 'SWDIO': 'SWDIO', 'VREG_PGND': 'GND', 'GND': 'GND',
            'VREG_AVDD': 'VREG_AVDD', 'USB_OTP_VDD': '+3V3', 'ADC_AVDD': '+3V3', 'QSPI_IOVDD': '+3V3',
            'VREG_VIN': '+3V3', 'VREG_LX': 'VREG_LX', 'VREG_FB': '+1V1', 'GPIO25': 'LED_ACT'}
    for n in ('5', '15', '24', '29', '41', '50', '60', '76'): nets[n] = '+3V3'
    for n in ('10', '32', '51'): nets[n] = '+1V1'
    for g, n in list(GPIO.items()) + list(HEADER.items()):
        nets['GPIO%d' % g if g < 40 else 'GPIO%d/ADC%d' % (g, g - 40)] = n
    U4 = s.place('MCU_RaspberryPi', 'RP2350B', 'U4', 'RP2350B', cx, cy, lcsc='C42415655', mpn='RP2350B', nets=nets,
                 ref_at=(8, 47, 'left'), val_at=(8, 49, 'left'))

    def gp(n):
        return U4['GPIO%d' % n if n < 40 else 'GPIO%d/ADC%d' % (n, n - 40)]

    # ------------------------------------------------------------- right-hand GPIO
    for g in range(40):
        p = gp(g)
        if g in GPIO:
            s.pin_glabel(p, GPIO[g], 2)
        elif g in HEADER or g == 25:
            pass
        else:
            s.nc(p.pt)
    for g in range(40, 48):
        p = gp(g)
        if g in GPIO: s.pin_glabel(p, GPIO[g], 2)
        else: s.nc(p.pt)
    # expansion header (unpopulated)
    J8 = s.place('Connector_Generic', 'Conn_01x06', 'J8', 'EXP (not fitted)', 206, int(gp(36).uy) + 2,
                 fp='Connector_PinHeader_2.54mm:PinHeader_1x06_P2.54mm_Vertical', dnp=True, in_bom=False,
                 ref_at=(-1, -9.4, 'left'), val_at=(-1, 11.4, 'left'),
                 nets={'1': '+3V3', '2': 'GPIO36', '3': 'GPIO37', '4': 'GPIO38', '5': 'GPIO39', '6': 'GND'})
    jx = int(J8['1'].ux)
    for i, g in enumerate(range(36, 40)):
        y = int(gp(g).uy)
        assert y == int(J8[str(i + 2)].uy)
        s.w((int(gp(g).ux), y), (jx, y))
        s.lab('GPIO%d' % g, int(gp(g).ux) + 20, y)
    y1, y8 = int(J8['1'].uy), int(J8['6'].uy)
    s.w((jx, y1), (jx - 4, y1), (jx - 4, y1 - 4)); s.power('+3V3', jx - 4, y1 - 4)
    s.w((jx, y8), (jx - 4, y8), (jx - 4, y8 + 4)); s.power('GND', jx - 4, y8 + 4)
    # activity LED on GPIO25
    y = int(gp(25).uy); x0 = int(gp(25).ux)
    s.w((x0, y), (199, y)); s.lab('LED_ACT', x0 + 18, y)
    s.series_r('330R', 202, y, ('LED_ACT', 'LED_ACT_A'))
    s.LED('white', 214, y, rot=180, nets=('GND', 'LED_ACT_A'), ref_at=(0, -3.2, 'center'), val_at=(0, 3.4, 'center'), value='ACT (white)')
    s.w((205, y), (211, y)); s.w((217, y), (221, y), (221, y + 4)); s.power('GND', 221, y + 4)

    # ------------------------------------------------------------- 3V3 rail + decoupling bank
    s.rect(10, 14, 248, 76, None)
    s.text('RP2350B SUPPLIES: 3V3 DECOUPLING (ONE 100 nF PER SUPPLY PIN) AND 1V1 CORE REGULATOR', 12, 18.5, size=2.0, bold=True)
    ry = 30
    top = int(U4['IOVDD'].uy)
    s.w((16, ry), (int(U4['VREG_VIN'].ux), ry)); s.power('+3V3', 16, ry)
    s.shunt_c('10uF', 22, ry, '+3V3', pkg='0805')
    for i in range(11):
        s.shunt_c('100nF', 32 + 10 * i, ry, '+3V3')
    for n in ('USB_OTP_VDD', 'ADC_AVDD', 'QSPI_IOVDD', 'IOVDD', 'VREG_VIN'):
        s.w((int(U4[n].ux), top), (int(U4[n].ux), ry))
    # VREG_VIN bulk
    vx = int(U4['VREG_VIN'].ux)
    s.w((vx, 38), (190, 38)); s.shunt_c('4.7uF', 190, 38, '+3V3')
    # VREG_AVDD RC filter
    ax = int(U4['VREG_AVDD'].ux)
    s.w((ax, top), (ax, 62), (116, 62))
    s.shunt_c('4.7uF', 127, 62, 'VREG_AVDD'); s.rail_up('PWR_FLAG', 132, 62)
    s.series_r('33R', 113, 62, ('+3V3', 'VREG_AVDD'))
    s.w((110, 62), (106, 62), (106, 60)); s.power('+3V3', 106, 60)
    s.lab('VREG_AVDD', 117, 62)
    # core regulator
    lxx, fbx, dvx = int(U4['VREG_LX'].ux), int(U4['VREG_FB'].ux), int(U4['DVDD'].ux)
    s.w((lxx, top), (lxx, 48), (163, 48))
    s.local('AOTA-B201610S3R3-101-T', 'L1', 166, 48, rot=90, value='3.3uH', nets={'1': 'VREG_LX', '2': '+1V1'},
            ref_at=(-0.6, -2.2, 'right'), val_at=(0.6, -2.2, 'left'))
    s.lab('VREG_LX', 155, 48)
    s.w((169, 48), (178, 48), (178, 56))
    s.w((fbx, top), (fbx, 52), (178, 52))
    s.w((dvx, top), (dvx, 56), (238, 56))
    s.shunt_c('4.7uF', 184, 56, '+1V1')
    for i in range(3):
        s.shunt_c('100nF', 194 + 10 * i, 56, '+1V1')
    s.shunt_c('4.7uF', 224, 56, '+1V1')
    s.rail_up('+1V1', 232, 56); s.rail_up('PWR_FLAG', 238, 56)
    s.text('L1 is polarity marked: the dot (pad 2 of this footprint) faces the +1V1 / Cout side,\nlayout copied from the RP2350 datasheet figure 26. Second 4.7uF sits on the far side of U4.', 158, 72)
    # grounds
    s.w((148, 164), (148, 166), (150, 166)); s.w((150, 164), (150, 168)); s.power('GND', 150, 168)

    # ------------------------------------------------------------- left side
    lx = int(U4['RUN'].ux)
    # RUN / reset
    yr = int(U4['RUN'].uy)
    SW2 = s.local('TS-1187A-B-A-B', 'SW2', 104, yr, value='RESET', ref_at=(0, -3.6, 'center'), val_at=(0, 2.2, 'center'),
                  nets={'1': 'GND', '2': 'GND', '3': 'RUN', '4': 'RUN'})
    s.w((lx, yr), (108, yr)); s.w((100, yr), (96, yr), (96, yr + 4)); s.power('GND', 96, yr + 4)
    s.w((120, yr), (120, yr - 4), (116, yr - 4)); s.gl('RUN', 116, yr - 4, 'left')
    # native USB
    ydm, ydp = int(U4['USB_DM'].uy), int(U4['USB_DP'].uy)
    s.w((lx, ydm), (123, ydm)); s.series_r('27R', 120, ydm, ('USB_D_N', 'USB_DM')); s.w((117, ydm), (112, ydm)); s.gl('USB_D_N', 112, ydm, 'left')
    s.w((lx, ydp), (126, ydp), (126, ydp + 2), (123, ydp + 2)); s.series_r('27R', 120, ydp + 2, ('USB_D_P', 'USB_DP'))
    s.w((117, ydp + 2), (112, ydp + 2)); s.gl('USB_D_P', 112, ydp + 2, 'left')
    # QSPI flash, wired straight across
    yss = int(U4['~{QSPI_SS}'].uy)
    U5 = s.place('Memory_Flash', 'W25Q128JVS', 'U5', 'W25Q128JVSIQ', 70, yss + 6, mirror='y', lcsc='C97521', mpn='W25Q128JVSIQ',
                 ref_at=(1.5, -11.4, 'left'), val_at=(1.5, -9.6, 'left'),
                 nets={'~{CS}': 'QSPI_SS', 'CLK': 'QSPI_SCLK', 'DI/IO_{0}': 'QSPI_SD0', 'DO/IO_{1}': 'QSPI_SD1',
                       '~{WP}/IO_{2}': 'QSPI_SD2', '~{HOLD}/~{RESET}/IO_{3}': 'QSPI_SD3', 'VCC': '+3V3', 'GND': 'GND'})
    fx = int(U5['~{CS}'].ux)
    names = ['QSPI_SS', 'QSPI_SCLK', 'QSPI_SD0', 'QSPI_SD1', 'QSPI_SD2', 'QSPI_SD3']
    for i, n in enumerate(names):
        s.w((lx, yss + 2 * i), (fx, yss + 2 * i))
        s.lab(n, 112, yss + 2 * i)
    fvx, fvy = int(U5['VCC'].ux), int(U5['VCC'].uy)
    s.w((fvx, fvy), (fvx, fvy - 10)); s.power('+3V3', fvx, fvy - 10)
    s.w((fvx, fvy - 6), (58, fvy - 6)); s.shunt_c('100nF', 58, fvy - 6, '+3V3')
    s.pin_power(U5['GND'], 'GND')
    # QSPI_SS pull-up and BOOTSEL
    s.pullup('10k', 90, yss, 'QSPI_SS')
    s.w((86, yss), (86, 80), (81, 80))
    s.series_r('1k', 78, 80, ('BOOTSEL_SW', 'QSPI_SS'))
    SW3 = s.local('TS-1187A-B-A-B', 'SW3', 66, 80, value='BOOTSEL', ref_at=(0, -3.6, 'center'), val_at=(0, 2.2, 'center'),
                  nets={'1': 'GND', '2': 'GND', '3': 'BOOTSEL_SW', '4': 'BOOTSEL_SW'})
    s.w((75, 80), (70, 80)); s.w((62, 80), (58, 80), (58, 84)); s.power('GND', 58, 84)
    # PSRAM hanging off the same bus
    U6 = s.local('APS6404L-3SQR-SN', 'U6', 62, 150, ref_at=(-7, 7.4, 'left'), val_at=(-7, 9.2, 'left'),
                 nets={'~{CE}': 'PSRAM_CS', 'SCLK': 'QSPI_SCLK', 'SI/SIO0': 'QSPI_SD0', 'SO/SIO1': 'QSPI_SD1',
                       'SIO2': 'QSPI_SD2', 'SIO3': 'QSPI_SD3', 'VCC': '+3V3', 'VSS': 'GND'})
    pxr = int(U6['SCLK'].ux)
    for i, n in enumerate(['SCLK', 'SI/SIO0', 'SO/SIO1', 'SIO2', 'SIO3']):
        yb = yss + 2 * (i + 1); yp = int(U6[n].uy); vx_ = 80 + 2 * i
        s.w((vx_, yb), (vx_, yp), (pxr, yp))
    ce = U6['~{CE}']
    s.w((int(ce.ux), int(ce.uy)), (38, int(ce.uy))); s.pullup('10k', 44, int(ce.uy), 'PSRAM_CS')
    s.gl('PSRAM_CS', 38, int(ce.uy), 'left')
    pvx, pvy = int(U6['VCC'].ux), int(U6['VCC'].uy)
    s.w((pvx, pvy), (pvx, pvy - 14)); s.power('+3V3', pvx, pvy - 14)
    s.w((pvx, pvy - 10), (54, pvy - 10)); s.shunt_c('100nF', 54, pvy - 10, '+3V3')
    s.pin_power(U6['VSS'], 'GND')
    # crystal
    yxi, yxo = int(U4['XIN'].uy), int(U4['XOUT'].uy)
    s.w((lx, yxi), (92, yxi)); s.w((lx, yxo), (123, yxo))
    s.series_r('1k', 120, yxo, ('XTAL_OUT', 'XOUT'))
    s.w((117, yxo), (100, yxo))
    Y1 = s.place('Device', 'Crystal_GND24', 'Y1', '12MHz', 108, yxi + 4, rot=270, fp='Crystal:Crystal_SMD_3225-4Pin_3.2x2.5mm',
                 lcsc='C9002', mpn='X322512MSB4SI', ref_at=(2.6, -1, 'left'), val_at=(2.6, 1, 'left'),
                 nets={'1': 'XIN', '3': 'XTAL_OUT', '2': 'GND', '4': 'GND'})
    s.w((108, yxi), (108, yxi + 1)); s.w((108, yxo - 1), (108, yxo))
    s.pin_power(Y1['2'], 'GND')
    s.shunt_c('22pF', 92, yxi, 'XIN')
    s.shunt_c('22pF', 100, yxo, 'XTAL_OUT')
    s.lab('XIN', 122, yxi); s.lab('XOUT', 124, yxo)
    # SWD debug connector
    ysc, ysd = int(U4['SWCLK'].uy), int(U4['SWDIO'].uy)
    J7 = s.local('BM03B-SRSS-TB', 'J7', 110, ysc + 2, mirror='y', value='SWD', ref_at=(-4, -5.4, 'left'), val_at=(0, -5.4, 'left'),
                 nets={'1': 'SWCLK', '2': 'GND', '3': 'SWDIO', 'MP': 'GND', '5': 'GND'})
    jx7 = int(J7['1'].ux)
    s.w((lx, ysc), (jx7, ysc)); s.lab('SWCLK', 122, ysc)
    s.w((lx, ysd), (126, ysd), (126, ysd + 2), (jx7, ysd + 2)); s.lab('SWDIO', 119, ysd + 2)
    s.w((jx7, ysd), (jx7 + 4, ysd)); s.power('GND', jx7 + 4, ysd, rot=90)
    s.pin_power(J7['MP'], 'GND')
    return s
