from common import *


def build():
    s = Sheet('Power', 'power.kicad_sch', 2, 'Power input, soft on/off, 3V3 regulator')

    # ------------------------------------------------------------------ USB-C input
    s.rect(10, 12, 96, 84, 'USB-C POWER / DEVICE PORT')
    J1 = s.local('TYPE-C-31-M-12', 'J1', 28, 52, value='USB-C', ref_at=(-6, -15.2, 'left'), val_at=(2.5, 15.4, 'left'),
                 nets={'VBUS': 'VBUS', 'B4A9': 'VBUS', 'DP1': 'USBC_D_P', 'DP2': 'USBC_D_P', 'DN1': 'USBC_D_N',
                       'DN2': 'USBC_D_N', 'CC1': 'USBC_CC1', 'CC2': 'USBC_CC2', 'GND': 'GND', 'B1A12': 'GND',
                       '1': 'GND', '2': 'GND', '3': 'GND', '4': 'GND'})
    yv, ydp, ydn = int(J1['VBUS'].uy), int(J1['DP1'].uy), int(J1['DN1'].uy)
    px = int(J1['VBUS'].ux)                      # x of right-hand pin ends
    # VBUS rail, raised above the data lines
    s.w((px, yv), (px + 2, yv), (px + 2, 26), (64, 26))
    s.rail_up('VBUS', 44, 26)
    s.rail_up('PWR_FLAG', 50, 26)
    s.shunt_c('10uF', 56, 26, 'VBUS', pkg='0805')
    # ESD protection in the data path
    U1 = s.place('Power_Protection', 'USBLC6-2SC6', 'U1', 'USBLC6-2SC6', 64, ydp, lcsc='C7519', mpn='USBLC6-2SC6',
                 ref_at=(1, -5.6, 'left'), val_at=(1, 6.6, 'left'),
                 nets={'1': 'USBC_D_P', '6': 'USB_D_P', '3': 'USBC_D_N', '4': 'USB_D_N', '5': 'VBUS', '2': 'GND'})
    s.w((64, 26), (64, int(U1['5'].uy)))
    s.pin_power(U1['2'], 'GND')
    s.w((px, ydp), (int(U1['1'].ux), ydp))
    s.w((px, ydp + 2), (px + 2, ydp + 2), (px + 2, ydp))
    s.w((px, ydn), (px + 8, ydn), (px + 8, ydp + 2), (int(U1['3'].ux), ydp + 2))
    s.w((px, ydn + 2), (px + 2, ydn + 2), (px + 2, ydn))
    s.lab('USBC_D_P', px + 10, ydp)
    s.lab('USBC_D_N', px + 10, ydp + 2)
    s.pin_glabel(U1['6'], 'USB_D_P', 6)
    s.pin_glabel(U1['4'], 'USB_D_N', 6)
    s.nc(J1['SBU1'].pt); s.nc(J1['SBU2'].pt)
    # CC pull-downs (sink)
    y1, y2 = int(J1['CC1'].uy), int(J1['CC2'].uy)
    s.w((px, y2), (px + 6, y2)); s.pulldown('5.1k', px + 6, y2, 'USBC_CC2')
    s.w((px, y1), (px + 16, y1)); s.pulldown('5.1k', px + 16, y1, 'USBC_CC1')
    gx, gy = int(J1['GND'].ux), int(J1['GND'].uy)
    s.w((gx, gy), (gx, gy + 4)); s.power('GND', gx, gy + 4)
    s.w((gx, gy + 2), (gx + 6, gy + 2)); s.power('PWR_FLAG', gx + 6, gy + 2)

    # ------------------------------------------------------------------ soft power controller
    s.rect(102, 12, 290, 84, 'SOFT POWER: PUSH-BUTTON CONTROLLER + 5V LOAD SWITCH')
    U2 = s.local('STM6601DS2BDM6F', 'U2', 170, 52, ref_at=(-8, -9.4, 'left'), val_at=(2, 9.6, 'left'),
                 nets={'VCC': 'VBUS', 'GND': 'GND', '~{PB}': 'PWR_SW_N', '~{SR}': 'PWR_SW_N', 'C_SRD': 'STM_CSRD',
                       'VREF': 'STM_VREF', '~{EN}': 'PWR_EN_N', 'PS_HOLD': 'PWR_HOLD', '~{INT}': 'PWR_INT_N',
                       '~{RST}': 'RUN'})
    lx, rx = int(U2['~{PB}'].ux), int(U2['~{EN}'].ux)      # 160 / 180
    ypb, ysr, ycs, yvr = (int(U2[n].uy) for n in ('~{PB}', '~{SR}', 'C_SRD', 'VREF'))
    # supply + decoupling
    tx, ty = int(U2['VCC'].ux), int(U2['VCC'].uy)
    s.w((tx, ty), (tx, ty - 16)); s.power('VBUS', tx, ty - 16)
    s.w((tx, ty - 12), (tx - 16, ty - 12)); s.shunt_c('100nF', tx - 16, ty - 12, 'VBUS')
    s.pin_power(U2['GND'], 'GND')
    # power button (also wired to SR so a long press forces power-off)
    SW1 = s.local('TS-1187A-B-A-B', 'SW1', lx - 20, ypb, value='PWR', ref_at=(0, -3.6, 'center'), val_at=(0, 2.2, 'center'),
                  nets={'1': 'GND', '2': 'GND', '3': 'PWR_SW_N', '4': 'PWR_SW_N'})
    s.w((lx, ypb), (int(SW1['3'].ux), ypb))
    s.w((lx, ysr), (lx - 6, ysr), (lx - 6, ypb))
    s.lab('PWR_SW_N', lx - 14, ypb)
    a = SW1['1']
    s.w((int(a.ux), ypb), (int(a.ux) - 4, ypb), (int(a.ux) - 4, ypb + 4)); s.power('GND', int(a.ux) - 4, ypb + 4)
    # timing / reference capacitors
    s.w((lx, ycs), (lx - 16, ycs)); s.shunt_c('470nF', lx - 16, ycs, 'STM_CSRD', pkg='0603')
    s.w((lx, yvr), (lx - 6, yvr)); s.shunt_c('1uF', lx - 6, yvr, 'STM_VREF')
    s.text('C_SRD 470 nF: hold PWR about 5 s\nto force power off (10 s/uF)', lx - 46, ycs + 22)
    # outputs
    yen, yhold, yint, ypbo, yrst = (int(U2[n].uy) for n in ('~{EN}', 'PS_HOLD', '~{INT}', '~{PBOUT}', '~{RST}'))
    s.nc(U2['~{VCCLO}'].pt); s.nc(U2['~{PBOUT}'].pt)
    # staircase of open-drain outputs with pull-ups
    s.w((rx, yhold), (rx + 14, yhold)); s.pullup('10k', rx + 8, yhold, 'PWR_HOLD'); s.gl('PWR_HOLD', rx + 14, yhold)
    s.w((rx, yint), (rx + 36, yint)); s.pullup('10k', rx + 30, yint, 'PWR_INT_N'); s.gl('PWR_INT_N', rx + 36, yint)
    s.w((rx, yrst), (rx + 14, yrst)); s.gl('RUN', rx + 14, yrst)
    # P-FET load switch, gate driven by EN (active low)
    Q1 = s.place('Transistor_FET', 'AO3401A', 'Q1', 'AO3401A', 226, 20, rot=90, mirror='y', lcsc='C15127', mpn='AO3401A',
                 ref_at=(0, -6.6, 'center'), val_at=(0, -4.8, 'center'), nets={'S': 'VBUS', 'D': '+5V', 'G': 'PWR_GATE'})
    sx, sy = int(Q1['S'].ux), int(Q1['S'].uy)
    dx, gy = int(Q1['D'].ux), int(Q1['G'].uy)
    yg = 30                                              # gate drive row
    s.w((rx, yen), (rx + 2, yen), (rx + 2, yg), (197, yg))
    s.series_r('10k', 200, yg, ('PWR_EN_N', 'PWR_GATE'))
    s.w((203, yg), (226, yg), (226, gy))
    s.lab('PWR_EN_N', rx + 3, yg)
    s.w((sx, sy), (202, sy)); s.power('VBUS', 202, sy)
    s.C('100nF', 210, yg - 5, nets=('VBUS', 'PWR_GATE')); s.w((210, sy), (210, yg - 8)); s.w((210, yg - 2), (210, yg))
    s.R('100k', 218, yg - 5, nets=('VBUS', 'PWR_GATE')); s.w((218, sy), (218, yg - 8)); s.w((218, yg - 2), (218, yg))
    s.w((dx, sy), (258, sy))
    s.rail_up('+5V', 240, sy); s.rail_up('PWR_FLAG', 248, sy)
    s.shunt_c('22uF', 258, sy, '+5V', pkg='0805')
    s.text('Short press: power on (STM6601 latches EN low).\nWhile on: PWR_INT_N is low while the button is held;\n'
           'firmware powers down by driving PWR_HOLD low.\nPWR_HOLD is pulled up so unprogrammed boards stay on.', 226, 76)

    # ------------------------------------------------------------------ 3V3 buck
    s.rect(10, 96, 150, 176, '3V3 BUCK REGULATOR')
    U3 = s.place('Regulator_Switching', 'TLV62569DBV', 'U3', 'TLV62569DBVR', 60, 126, lcsc='C141836', mpn='TLV62569DBVR',
                 ref_at=(-6, -8, 'left'), val_at=(-6, -6.2, 'left'),
                 nets={'VIN': '+5V', 'EN': '+5V', 'GND': 'GND', 'SW': 'BUCK_SW', 'FB': 'BUCK_FB'})
    vx, vy = int(U3['VIN'].ux), int(U3['VIN'].uy)
    s.w((24, vy), (vx, vy)); s.rail_up('+5V', 24, vy)
    s.shunt_c('10uF', 34, vy, '+5V', pkg='0805')
    s.w((vx, vy + 2), (vx - 6, vy + 2), (vx - 6, vy))
    s.pin_power(U3['GND'], 'GND')
    ox = int(U3['SW'].ux)
    L2 = s.local('ANR4018T2R2M', 'L2', ox + 12, vy, rot=90, value='2.2uH', ref_at=(-0.6, -2.2, 'right'),
                 val_at=(0.6, -2.2, 'left'), nets={'1': 'BUCK_SW', '2': '+3V3'})
    s.w((ox, vy), (ox + 9, vy)); s.lab('BUCK_SW', ox + 1, vy)
    s.w((ox + 15, vy), (ox + 64, vy))
    fx = ox + 24
    s.R('100k', fx, vy + 5, nets=('+3V3', 'BUCK_FB')); s.w((fx, vy), (fx, vy + 2))
    s.w((fx, vy + 8), (fx, vy + 12))
    s.R('22k', fx, vy + 15, nets=('BUCK_FB', 'GND')); s.gnd_down(fx, vy + 18)
    s.w((ox, vy + 2), (ox + 4, vy + 2), (ox + 4, vy + 10), (fx, vy + 10))
    s.lab('BUCK_FB', ox + 6, vy + 10)
    s.shunt_c('22uF', fx + 12, vy, '+3V3', pkg='0805')
    s.shunt_c('22uF', fx + 24, vy, '+3V3', pkg='0805')
    s.rail_up('+3V3', ox + 56, vy); s.rail_up('PWR_FLAG', ox + 64, vy)
    s.text('Vout = 0.6 V x (1 + 100k/22k) = 3.33 V', ox + 4, vy + 30)

    # ------------------------------------------------------------------ power LED + mounting
    s.rect(156, 96, 290, 176, 'POWER LED / MOUNTING HOLES')
    s.power('+3V3', 172, 116)
    s.R('330R', 172, 121, nets=('+3V3', 'LED_PWR_A'))
    s.w((172, 116), (172, 118)); s.w((172, 124), (172, 126))
    s.LED('green', 172, 129, nets=('GND', 'LED_PWR_A'), value='PWR (green)')
    s.gnd_down(172, 132)
    for i in range(4):
        x = 200 + i * 14
        h = s.place('Mechanical', 'MountingHole_Pad', 'H%d' % (i + 1), 'M2.5', x, 122, fp='MountingHole:MountingHole_2.7mm_M2.5_Pad',
                    nets={'1': 'GND'}, ref_at=(2.5, -3, 'left'), val_at=(2.5, -1, 'left'), in_bom=False)
        s.pin_power(h['1'], 'GND')
    return s
