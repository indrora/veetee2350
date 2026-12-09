from common import *

HC14 = dict(fp='Package_SO:SOIC-14_3.9x8.7mm_P1.27mm', lcsc='C5605', mpn='74HC14D,653')
GATE = {1: ('1', '2'), 2: ('3', '4'), 3: ('5', '6'), 4: ('9', '8'), 5: ('11', '10'), 6: ('13', '12')}


def gate(s, ref, unit, x, y, nin, nout):
    i, o = GATE[unit]
    return s.place('74xx', '74HC14', ref, '74HC14', x, y, unit=unit, nets={i: nin, o: nout}, hide_value=True,
                   ref_at=(0, -4.6, 'center'), **HC14)


def stretcher(s, ref, units, x0, y, n_in, tag):
    """Pulse stretcher: inverter, diode, RC hold, inverter.  Returns the output point (grid units)."""
    na, nn, no = tag + '_PULSE', tag + '_HOLD', tag + '_LED_N'
    gate(s, ref, units[0], x0 + 12, y, n_in, na)
    s.w((x0, y), (x0 + 6, y))
    s.place('Diode', '1N4148WS', REF('D'), '1N4148WS', x0 + 26, y, rot=180, lcsc='C2128', mpn='1N4148WS',
            nets={'A': na, 'K': nn}, ref_at=(0, -4.2, 'center'), val_at=(0, -2.6, 'center'))
    s.w((x0 + 18, y), (x0 + 23, y))
    s.w((x0 + 29, y), (x0 + 50, y))
    s.pulldown('470k', x0 + 34, y, nn)
    s.shunt_c('100nF', x0 + 43, y, nn)
    gate(s, ref, units[1], x0 + 56, y, nn, no)
    return (x0 + 62, y)


def build():
    s = Sheet('Serial', 'serial.kicad_sch', 5, 'RS-232 console port (UART0), 3-pin UART (UART1), activity LEDs')

    # ------------------------------------------------------------------ RS-232
    s.rect(10, 12, 322, 120, 'UART0: RS-232 ON RJ45, CISCO CONSOLE PINOUT, WITH TX / RX ACTIVITY LEDS IN THE JACK')
    U10 = s.local('SP3232EEY', 'U10', 110, 46, ref_at=(2, -19.4, 'left'), val_at=(13, -19.4, 'left'),
                  nets={'VCC': '+3V3', 'GND': 'GND', 'C1+': 'RS232_C1P', 'C1-': 'RS232_C1N', 'C2+': 'RS232_C2P',
                        'C2-': 'RS232_C2N', 'V+': 'RS232_VP', 'V-': 'RS232_VN', 'T1IN': 'UART0_TX', 'T2IN': 'UART0_RTS',
                        'R1OUT': 'UART0_RX', 'R2OUT': 'UART0_CTS', 'T1OUT': 'RS232_TXD', 'T2OUT': 'RS232_RTS',
                        'R1IN': 'RS232_RXD', 'R2IN': 'RS232_CTS'})
    L, Rr = int(U10['C1+'].ux), int(U10['C2+'].ux)        # 96 / 124
    # charge pump capacitors
    y1c, y2c = int(U10['C1+'].uy), int(U10['C1-'].uy)
    s.C('100nF', L - 6, y1c + 4, nets=('RS232_C1P', 'RS232_C1N'), ref_at=(-2, -1, 'right'), val_at=(-2, 1, 'right'))
    s.w((L, y1c), (L - 6, y1c), (L - 6, y1c + 1)); s.w((L - 6, y2c - 1), (L - 6, y2c), (L, y2c))
    s.C('100nF', Rr + 6, y1c + 4, nets=('RS232_C2P', 'RS232_C2N'))
    s.w((Rr, y1c), (Rr + 6, y1c), (Rr + 6, y1c + 1)); s.w((Rr + 6, y2c - 1), (Rr + 6, y2c), (Rr, y2c))
    for pin, net in (('V+', 'RS232_VP'), ('V-', 'RS232_VN')):
        p = U10[pin]
        s.C('100nF', int(p.ux), int(p.uy) + 5, nets=(net, 'GND'))
        s.w((int(p.ux), int(p.uy)), (int(p.ux), int(p.uy) + 2)); s.gnd_down(int(p.ux), int(p.uy) + 8)
    s.pin_power(U10['GND'], 'GND')
    tx_, ty_ = int(U10['VCC'].ux), int(U10['VCC'].uy)
    s.w((tx_, ty_), (tx_, ty_ - 6)); s.power('+3V3', tx_, ty_ - 6)
    s.w((tx_, ty_ - 4), (78, ty_ - 4)); s.shunt_c('100nF', 78, ty_ - 4, '+3V3')
    # logic side
    yrts, ytx, yrx, ycts = (int(U10[n].uy) for n in ('T2IN', 'T1IN', 'R1OUT', 'R2OUT'))
    s.w((L, yrts), (84, yrts)); s.gl('UART0_RTS', 84, yrts, 'left')
    s.w((L, ycts), (84, ycts)); s.gl('UART0_CTS', 84, ycts, 'left')
    s.w((L, yrx), (62, yrx)); s.gl('UART0_RX', 62, yrx, 'left')
    s.w((L, ytx), (44, ytx)); s.gl('UART0_TX', 44, ytx, 'left')
    # RJ45
    J5 = s.local('XJRJ-5806-016', 'J5', 280, yrts + 16, value='RJ45 console', ref_at=(-8, -19.4, 'left'), val_at=(2.5, 19.6, 'left'),
                 nets={'RTS': 'RS232_RTS', 'TXD': 'RS232_TXD', 'RXD': 'RS232_RXD', 'CTS': 'RS232_CTS', '4': 'GND', '5': 'GND',
                       'DTR': 'RS232_DTR', 'DSR': 'RS232_DSR', 'LED_L_A': '+3V3', 'LED_R_A': '+3V3',
                       'LED_L_K': 'U0RX_LED_K', 'LED_R_K': 'U0TX_LED_K', 'SHIELD': 'GND', '10': 'GND'})
    jx = int(J5['RTS'].ux)
    for pin, net in (('T2OUT', 'RS232_RTS'), ('T1OUT', 'RS232_TXD'), ('R1IN', 'RS232_RXD'), ('R2IN', 'RS232_CTS')):
        y = int(U10[pin].uy)
        s.w((Rr, y), (jx, y)); s.lab(net, 160, y)
    s.text('J5 pin   1    2    3    4    5    6    7    8\n'
           'signal  RTS  DTR  TXD  GND  GND  RXD  DSR  CTS   (same as a Cisco console / AUX port;\n'
           'use a rollover cable to reach another console port, or a Cisco RJ45-DB9 cable to a PC)', 150, 32)
    y4, y5 = int(J5['4'].uy), int(J5['5'].uy)
    s.w((jx, y4), (jx - 4, y4)); s.w((jx, y5), (jx - 4, y5), (jx - 4, y4)); s.w((jx - 4, y4), (jx - 8, y4)); s.power('GND', jx - 8, y4, rot=270)
    ya, yb = int(J5['LED_L_A'].uy), int(J5['LED_R_A'].uy)
    s.w((jx, ya), (jx - 14, ya), (jx - 14, ya - 2)); s.w((jx, yb), (jx - 4, yb), (jx - 4, ya)); s.power('+3V3', jx - 14, ya - 2)
    s.pin_power(J5['SHIELD'], 'GND')
    # DTR-DSR loopback through a normally-closed solder jumper
    dx_ = int(J5['DTR'].ux); yd, ys_ = int(J5['DTR'].uy), int(J5['DSR'].uy)
    JP1 = s.place('Jumper', 'SolderJumper_2_Bridged', 'JP1', 'DTR-DSR', dx_ + 10, (yd + ys_) // 2, rot=90,
                  fp='Jumper:SolderJumper-2_P1.3mm_Bridged_RoundedPad1.0x1.5mm', in_bom=False,
                  nets={'1': 'RS232_DSR', '2': 'RS232_DTR'}, ref_at=(2.4, -1, 'left'), val_at=(2.4, 1, 'left'))
    top_pin = min(JP1.pins.values(), key=lambda p: p.y); bot_pin = max(JP1.pins.values(), key=lambda p: p.y)
    s.golden[('JP1', top_pin.number)] = 'RS232_DTR'; s.golden[('JP1', bot_pin.number)] = 'RS232_DSR'
    s.w((dx_, yd), (dx_ + 10, yd), (dx_ + 10, int(top_pin.uy)))
    s.w((dx_, ys_), (dx_ + 10, ys_), (dx_ + 10, int(bot_pin.uy)))
    # activity LED stretchers
    s.w((66, yrx), (66, 84)); o = stretcher(s, 'U11', (1, 2), 66, 84, 'UART0_RX', 'U0RX')
    s.series_r('330R', 140, 84, ('U0RX_LED_N', 'U0RX_LED_K'))
    yk = int(J5['LED_L_K'].uy)
    s.w(o, (137, 84)); s.w((143, 84), (236, 84), (236, yk), (jx, yk)); s.lab('U0RX_LED_K', 150, 84)
    s.w((48, ytx), (48, 104)); o = stretcher(s, 'U11', (3, 4), 48, 104, 'UART0_TX', 'U0TX')
    s.series_r('330R', 140, 104, ('U0TX_LED_N', 'U0TX_LED_K'))
    yk = int(J5['LED_R_K'].uy)
    s.w(o, (137, 104)); s.w((143, 104), (242, 104), (242, yk), (jx, yk)); s.lab('U0TX_LED_K', 150, 104)
    s.text('Stretchers turn each start bit into a visible ~40 ms flash.\nLeft jack LED = RX, right jack LED = TX.', 200, 114)

    # ------------------------------------------------------------------ UART1
    s.rect(10, 126, 230, 212, 'UART1: 3-PIN JST-SH (RASPBERRY PI DEBUG-CONNECTOR PINOUT) WITH ACTIVITY LEDS')
    J6 = s.local('BM03B-SRSS-TB', 'J6', 204, 168, value='UART', ref_at=(-4, -5.4, 'left'), val_at=(0, -5.4, 'left'),
                 nets={'1': 'UART1_RX_C', '2': 'GND', '3': 'UART1_TX_C', 'MP': 'GND', '5': 'GND'})
    jx = int(J6['1'].ux)
    yrx, ytx = 162, 174
    s.w((jx, 166), (jx - 4, 166), (jx - 4, yrx), (jx - 9, yrx)); s.series_r('100R', jx - 12, yrx, ('UART1_RX', 'UART1_RX_C'))
    s.w((jx, 170), (jx - 4, 170), (jx - 4, ytx), (jx - 9, ytx)); s.series_r('100R', jx - 12, ytx, ('UART1_TX', 'UART1_TX_C'),
                                                                               ref_at=(-0.6, 1.6, 'right'), val_at=(0.6, 1.6, 'left'))
    s.w((jx, 168), (jx - 8, 168)); s.power('GND', jx - 8, 168, rot=270)
    s.pin_power(J6['MP'], 'GND')
    s.text('1 = RX (into board)\n2 = GND\n3 = TX (out of board)', 198, 190)
    s.w((jx - 15, yrx), (34, yrx)); s.gl('UART1_RX', 34, yrx, 'left')
    s.w((jx - 15, ytx), (34, ytx)); s.gl('UART1_TX', 34, ytx, 'left')
    s.pullup('10k', 166, yrx, 'UART1_RX')
    # RX stretcher above, TX stretcher below
    s.w((40, yrx), (40, 144)); o = stretcher(s, 'U12', (1, 2), 40, 144, 'UART1_RX', 'U1RX')
    s.series_r('330R', 112, 144, ('U1RX_LED_N', 'U1RX_LED_K'))
    s.w(o, (109, 144)); s.w((115, 144), (121, 144))
    s.LED('red', 124, 144, rot=0, nets=('U1RX_LED_K', '+3V3'), ref_at=(0, -4.6, 'center'), val_at=(0, -3, 'center'), value='RX (red)')
    s.w((127, 144), (134, 144), (134, 140)); s.power('+3V3', 134, 140)
    s.w((40, ytx), (40, 192)); o = stretcher(s, 'U12', (3, 4), 40, 192, 'UART1_TX', 'U1TX')
    s.series_r('330R', 112, 192, ('U1TX_LED_N', 'U1TX_LED_K'))
    s.w(o, (109, 192)); s.w((115, 192), (121, 192))
    s.LED('yellow', 124, 192, rot=0, nets=('U1TX_LED_K', '+3V3'), ref_at=(0, -4.6, 'center'), val_at=(0, -3, 'center'), value='TX (yellow)')
    s.w((127, 192), (134, 192), (134, 188)); s.power('+3V3', 134, 188)

    # ------------------------------------------------------------------ logic supply / spare gates
    s.rect(236, 126, 322, 196, '74HC14 SUPPLY AND SPARE GATES')
    for k, (ref, x) in enumerate((('U11', 248), ('U12', 280))):
        u = s.place('74xx', '74HC14', ref, '74HC14', x, 156, unit=7, nets={'14': '+3V3', '7': 'GND'},
                    ref_at=(5, -1, 'left'), val_at=(5, 1, 'left'), **HC14)
        vx, vy = int(u['14'].ux), int(u['14'].uy)
        s.w((vx, vy), (vx, vy - 8)); s.power('+3V3', vx, vy - 8)
        s.w((vx, vy - 4), (vx + 14, vy - 4)); s.shunt_c('100nF', vx + 14, vy - 4, '+3V3')
        s.pin_power(u['7'], 'GND')
    for k, (ref, unit) in enumerate((('U11', 5), ('U11', 6), ('U12', 5), ('U12', 6))):
        x, y = 256 + 32 * (k % 2), 178 + 10 * (k // 2)
        g = gate(s, ref, unit, x, y, 'GND', None)
        i, o = GATE[unit]
        s.w((x - 6, y), (x - 10, y), (x - 10, y + 2)); s.power('GND', x - 10, y + 2)
        s.nc(g[o].pt)
    return s
