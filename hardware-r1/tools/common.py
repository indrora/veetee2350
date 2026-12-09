"""Shared catalogue, custom symbols and builder helpers for the rp2350-pi-console schematic."""
import os, sys, copy
sys.path.insert(0, os.path.dirname(__file__))
from kisch import *

PROJECT = 'rp2350-pi-console'
OUT = '/home/claude/proj/' + PROJECT
ROOT_UUID = uid('root-sheet')

FP_R = 'Resistor_SMD:R_0402_1005Metric'
FP_C = {'0402': 'Capacitor_SMD:C_0402_1005Metric', '0603': 'Capacitor_SMD:C_0603_1608Metric',
        '0805': 'Capacitor_SMD:C_0805_2012Metric'}
R_LCSC = {'0R': 'C17168', '22R': 'C25092', '27R': 'C25100', '33R': 'C25105', '100R': 'C25076', '220R': 'C25091',
          '330R': 'C25104', '1k': 'C11702', '2.2k': 'C25879', '4.7k': 'C25900', '5.1k': 'C25905', '10k': 'C25744', '15k': 'C25756',
          '20k': 'C25765', '22k': 'C25768', '47k': 'C25792', '100k': 'C25741', '470k': 'C25790', '1M': 'C26083'}
R_MPN = {'0R': '0402WGF0000TCE', '22R': '0402WGF220JTCE', '27R': '0402WGF270JTCE', '33R': '0402WGF330JTCE',
         '100R': '0402WGF1000TCE', '220R': '0402WGF2200TCE', '330R': '0402WGF3300TCE', '1k': '0402WGF1001TCE',
         '2.2k': '0402WGF2201TCE', '4.7k': '0402WGF4701TCE', '5.1k': '0402WGF5101TCE', '10k': '0402WGF1002TCE', '15k': '0402WGF1502TCE',
         '20k': '0402WGF2002TCE', '22k': '0402WGF2202TCE', '47k': '0402WGF4702TCE', '100k': '0402WGF1003TCE',
         '470k': '0402WGF4703TCE', '1M': '0402WGF1004TCE'}
C_CAT = {('22pF', '0402'): ('C1555', '0402CG220J500NT'), ('100nF', '0402'): ('C1525', 'CL05B104KO5NNNC'),
         ('1uF', '0402'): ('C52923', 'CL05A105KA5NQNC'), ('4.7uF', '0402'): ('C23733', 'CL05A475MP5NRNC'),
         ('10uF', '0805'): ('C15850', 'CL21A106KAYNNNE'), ('22uF', '0805'): ('C45783', 'CL21A226MAQNNNE'),
         ('470nF', '0603'): ('C1623', 'CL10B474KA8NNNC')}

LOCAL = {}   # name -> lib symbol sexpr (unprefixed) for the project-local library


def _reg(sym):
    LOCAL[sym[1]] = sym
    return sym


def _p(n, name, t='passive'):
    return (n, name, t)


# ---- project-local symbols (parts imported from JLCPCB / EasyEDA; footprints + 3D models live in local.pretty)
_reg(make_box_symbol('TYPE-C-31-M-12', 'J', right=[
    _p(('A4B9', 'B4A9'), 'VBUS'), None, _p('A6', 'DP1'), _p('B6', 'DP2'), None, _p('A7', 'DN1'), _p('B7', 'DN2'), None,
    _p('A8', 'SBU1'), _p('B8', 'SBU2'), None, _p('A5', 'CC1'), _p('B5', 'CC2')],
    bottom=[_p(('A1B12', 'B1A12', '1', '2', '3', '4'), 'GND')],
    footprint='local:USB-C_SMD-TYPE-C-31-M-12_1', desc='USB Type-C receptacle, USB 2.0, 16 pin (HRO TYPE-C-31-M-12)',
    extra_props={'LCSC': 'C165948', 'MPN': 'TYPE-C-31-M-12'}, width=15.24))
_reg(make_box_symbol('USB-231-ARY', 'J', left=[_p('1', 'VBUS'), None, _p('3', 'D+'), _p('2', 'D-')],
    bottom=[_p(('4', '5', '6'), 'GND')], footprint='local:USB-A-TH_USB-231-ARY',
    desc='USB 2.0 Type-A receptacle, right angle, through hole', extra_props={'LCSC': 'C720525', 'MPN': 'USB-231-ARY'},
    width=15.24))
_reg(make_box_symbol('HDMI-001', 'J', left=[
    _p('1', 'D2+'), None, _p('3', 'D2-'), None, _p('4', 'D1+'), None, _p('6', 'D1-'), None, _p('7', 'D0+'), None,
    _p('9', 'D0-'), None, _p('10', 'CK+'), None, _p('12', 'CK-'), None, None, _p('18', '+5V'), None, None, None, None,
    _p('15', 'SCL'), None, _p('16', 'SDA'), None, _p('19', 'HPD'), None, _p('13', 'CEC'), _p('14', 'UTIL')],
    bottom=[_p(('2', '5', '8', '11', '17', '20', '21', '22', '23'), 'GND')], footprint='local:HDMI-SMD_19P-P0.50-H-F',
    desc='HDMI type A receptacle, right angle SMD (Boomele HDMI-001 19PCBTP)',
    extra_props={'LCSC': 'C138388', 'MPN': 'HDMI-001 19PCBTP'}, width=15.24))
_reg(make_box_symbol('TF-01A', 'J', left=[
    _p('4', 'VDD'), None, _p('3', 'CMD'), _p('7', 'DAT0'), _p('8', 'DAT1'), _p('1', 'DAT2'), _p('2', 'DAT3/CD'),
    _p('5', 'CLK'), None, _p('9', 'DET')],
    bottom=[_p(('6', '10', '11', '12', '13'), 'VSS')], footprint='local:TF-SMD_TF-01A',
    desc='microSD (TF) push-push socket with card detect (HRO TF-01A)', extra_props={'LCSC': 'C91145', 'MPN': 'TF-01A'},
    width=20.32))
_reg(make_box_symbol('XJRJ-5806-016', 'J', left=[
    _p('1', 'RTS'), None, _p('3', 'TXD'), None, _p('6', 'RXD'), None, _p('8', 'CTS'), None, _p('4', 'GND'), _p('5', 'GND'),
    None, _p('11', 'LED_L_A'), _p('13', 'LED_R_A'), None, _p('12', 'LED_L_K'), None, _p('14', 'LED_R_K')],
    right=[_p('2', 'DTR'), None, None, None, None, None, _p('7', 'DSR')],
    bottom=[_p(('9', '10'), 'SHIELD')], footprint='local:RJ45-TH_XJRJ-5806-016',
    desc='RJ45 8P8C jack, right angle, shielded, two LEDs, no magnetics. Pin names follow the Cisco console pinout.',
    extra_props={'LCSC': 'C7498177', 'MPN': 'XJRJ-5806-016'}, width=20.32))
_reg(make_box_symbol('SP3232EEY', 'U', left=[
    _p('1', 'C1+'), None, None, None, _p('3', 'C1-'), None, None, _p('10', 'T2IN', 'input'), None, _p('11', 'T1IN', 'input'), None,
    _p('12', 'R1OUT', 'output'), None, _p('9', 'R2OUT', 'output')],
    right=[_p('4', 'C2+'), None, None, None, _p('5', 'C2-'), None, None, _p('7', 'T2OUT', 'output'), None, _p('14', 'T1OUT', 'output'),
           None, _p('13', 'R1IN', 'input'), None, _p('8', 'R2IN', 'input')],
    top=[_p('16', 'VCC', 'power_in')],
    bottom=[_p('2', 'V+'), None, None, None, None, _p('15', 'GND', 'power_in'), None, None, None, None, _p('6', 'V-')],
    footprint='Package_SO:TSSOP-16_4.4x5mm_P0.65mm', desc='3.0-5.5 V RS-232 transceiver, 2 drivers / 2 receivers, 15 kV ESD',
    extra_props={'LCSC': 'C13482', 'MPN': 'SP3232EEY-L/TR'}, width=30.48))
_reg(make_box_symbol('DS1093-01-PN60', 'J', left=[
    _p('4', '+5V'), None, None, None, None, _p('5', 'CLK'), None, _p('1', 'DATA'), None, _p('2', 'NC'), _p('6', 'NC')],
    bottom=[_p(('3', '7', '8', '9'), 'GND')], footprint='local:CONN-TH_DS1093-01-PN60',
    desc='Mini-DIN 6 pin socket (PS/2), right angle, shielded (Connfly DS1093-01-PN60)',
    extra_props={'LCSC': 'C77848', 'MPN': 'DS1093-01-PN60'}, width=15.24))
_reg(make_box_symbol('BM03B-SRSS-TB', 'J', left=[_p('1', '1'), _p('2', '2'), _p('3', '3')],
    bottom=[_p(('4', '5'), 'MP')], footprint='local:CONN-SMD-3P-P1.00_BM03B-SRSS-TB-LF-SN',
    desc='JST SH 1.0 mm 3-pin top-entry header (Raspberry Pi 3-pin debug connector)',
    extra_props={'LCSC': 'C160389', 'MPN': 'BM03B-SRSS-TB(LF)(SN)'}, width=10.16))
_reg(make_box_symbol('SY6280AAC', 'U', left=[_p('5', 'IN', 'power_in'), _p('4', 'EN', 'input')],
    right=[_p('1', 'OUT', 'passive'), _p('3', 'ISET', 'passive')], bottom=[_p('2', 'GND', 'power_in')],
    footprint='local:SOT-23-5_L3.0-W1.7-P0.95-LS2.8-BL', desc='Current-limited power distribution switch, Ilim = 6800/Rset',
    extra_props={'LCSC': 'C55136', 'MPN': 'SY6280AAC'}, width=15.24))
_reg(make_box_symbol('STM6601DS2BDM6F', 'U', left=[_p('6', '~{PB}', 'input'), _p('2', '~{SR}', 'input'), None,
                                                     _p('5', 'C_SRD'), _p('3', 'VREF')],
    right=[_p('9', '~{EN}', 'output'), None, _p('4', 'PS_HOLD', 'input'), _p('11', '~{INT}', 'open_collector'),
           _p('8', '~{PBOUT}', 'open_collector'), _p('10', '~{RST}', 'open_collector'),
           _p('7', '~{VCCLO}', 'open_collector')],
    top=[_p('1', 'VCC', 'power_in')], bottom=[_p('12', 'GND', 'power_in')],
    footprint='local:TDFN-12_L3.0-W2.0-P0.50-BL',
    desc='Smart push-button on/off controller, active-low EN, long push de-asserts EN, 3.4 V lockout, 1.4 s blanking',
    extra_props={'LCSC': 'C2067209', 'MPN': 'STM6601DS2BDM6F'}, width=20.32))


def _make_switch():
    sw = flatten_symbol('Switch', 'SW_Push')
    sw[1] = 'TS-1187A-B-A-B'
    for sub in find(sw, 'symbol'):
        sub[1] = sub[1].replace('SW_Push', 'TS-1187A-B-A-B')
        newpins = []
        for p in find(sub, 'pin'):
            num = first(p, 'number')
            if num[1] == '2':
                num[1] = '3'
            q = copy.deepcopy(p)
            first(q, 'number')[1] = '2' if num[1] == '1' else '4'
            q.insert(3, [S('hide'), S('yes')])
            newpins.append(q)
        sub.extend(newpins)
    for p in find(sw, 'property'):
        if p[1] == 'Footprint': p[2] = 'local:SW-SMD_4P-L5.1-W5.1-P3.70-LS6.5-TL_H1.5'
        if p[1] == 'Value': p[2] = 'TS-1187A-B-A-B'
        if p[1] == 'Description': p[2] = 'Tactile switch 5.1x5.1 mm SMD, 160 gf (pads 1-2 and 3-4 are common)'
    return sw


_reg(_make_switch())


def _make_l(name, fp, lcsc, desc):
    l = flatten_symbol('Device', 'L')
    l[1] = name
    for sub in find(l, 'symbol'):
        sub[1] = sub[1].replace('L_', name + '_', 1)
    for p in find(l, 'property'):
        if p[1] == 'Footprint': p[2] = fp
        if p[1] == 'Value': p[2] = name
        if p[1] == 'Description': p[2] = desc
    return l


_reg(_make_l('AOTA-B201610S3R3-101-T', 'local:IND-SMD_L2.0-W1.6_AOTA-B201610S3R3-101-T', 'C42411119',
             '3.3 uH polarity-marked 2016 inductor for the RP2350 core regulator'))
_reg(_make_l('ANR4018T2R2M', 'local:IND-SMD_ANR4018T3R3M', 'C7427099', '2.2 uH 2.6 A shielded power inductor 4x4x1.8 mm'))


def write_local_lib(path):
    t = [S('kicad_symbol_lib'), [S('version'), 20241209], [S('generator'), 'kicad_symbol_editor'],
         [S('generator_version'), '9.0']]
    for k in sorted(LOCAL):
        t.append(LOCAL[k])
    open(path, 'w').write(dump(t) + '\n')


def local_flat(name):
    s = copy.deepcopy(LOCAL[name])
    s[1] = 'local:' + name
    return s


class Counter:
    def __init__(self):
        self.n = {}

    def __call__(self, prefix):
        self.n[prefix] = self.n.get(prefix, 0) + 1
        return '%s%d' % (prefix, self.n[prefix])


REF = Counter()
ALL_GOLDEN = {}
SHEETS = []


class Sheet(Schematic):
    def __init__(self, name, filename, page, title):
        super().__init__(PROJECT, name, filename, uid('sheet', filename), ROOT_UUID, str(page), title=title, paper='A3')
        SHEETS.append(self)

    # ---- parts
    def local(self, name, ref, x, y, value=None, **kw):
        props = {p[1]: p[2] for p in find(LOCAL[name], 'property')}
        extra = {'TS-1187A-B-A-B': ('C318884', 'TS-1187A-B-A-B'), 'AOTA-B201610S3R3-101-T': ('C42411119', 'AOTA-B201610S3R3-101-T'),
                 'ANR4018T2R2M': ('C7427099', 'ANR4018T2R2M')}.get(name, (None, None))
        kw.setdefault('lcsc', props.get('LCSC') or extra[0])
        kw.setdefault('mpn', props.get('MPN') or extra[1])
        return self.place('local', name, ref, value or name, x, y, flat=local_flat(name), **kw)

    def R(self, val, x, y, rot=0, nets=None, ref=None, **kw):
        ref = ref or REF('R')
        n = {'1': nets[0], '2': nets[1]} if nets else None
        if rot in (90, 270):
            kw.setdefault('ref_at', (-0.6, -1.4, 'right')); kw.setdefault('val_at', (0.6, -1.4, 'left'))
        return self.place('Device', 'R', ref, val, x, y, rot=rot, nets=n, fp=FP_R, lcsc=R_LCSC[val], mpn=R_MPN[val], **kw)

    def C(self, val, x, y, rot=0, nets=None, pkg='0402', ref=None, **kw):
        ref = ref or REF('C')
        n = {'1': nets[0], '2': nets[1]} if nets else None
        lcsc, mpn = C_CAT[(val, pkg)]
        if rot in (90, 270):
            kw.setdefault('ref_at', (-0.6, -2.2, 'right')); kw.setdefault('val_at', (0.6, -2.2, 'left'))
        return self.place('Device', 'C', ref, val, x, y, rot=rot, nets=n, fp=FP_C[pkg], lcsc=lcsc, mpn=mpn, **kw)

    def LED(self, color, x, y, rot=90, nets=None, ref=None, **kw):
        cat = {'red': ('LED_SMD:LED_0603_1608Metric', 'C2286', 'KT-0603R'),
               'white': ('LED_SMD:LED_0603_1608Metric', 'C2290', 'KT-0603W'),
               'green': ('LED_SMD:LED_0805_2012Metric', 'C2297', 'KT-0805G'),
               'yellow': ('LED_SMD:LED_0805_2012Metric', 'C2296', 'KT-0805Y')}[color]
        ref = ref or REF('D')
        n = {'K': nets[0], 'A': nets[1]} if nets else None
        if rot in (90, 270):
            kw.setdefault('ref_at', (2.5, -1, 'left')); kw.setdefault('val_at', (2.5, 1, 'left'))
        value = kw.pop('value', color.upper())
        return self.place('Device', 'LED', ref, value, x, y, rot=rot, nets=n, fp=cat[0], lcsc=cat[1], mpn=cat[2], **kw)

    # ---- idioms (all coordinates in grid units)
    def P(self, x, y):
        return (round(x * U, 4), round(y * U, 4))

    def w(self, *pts):
        """wire through points given in grid units"""
        return self.wire(*[self.P(*p) for p in pts])

    def shunt_c(self, val, x, y, net, pkg='0402', gnd='GND', **kw):
        """Capacitor dropping from (x,y) on a horizontal rail down to GND."""
        c = self.C(val, x, y + 5, nets=(net, gnd), pkg=pkg, **kw)
        self.w((x, y), (x, y + 2)); self.w((x, y + 8), (x, y + 10))
        self.power(gnd, x, y + 10)
        return c

    def pulldown(self, val, x, y, net, **kw):
        r = self.R(val, x, y + 5, nets=(net, 'GND'), **kw)
        self.w((x, y), (x, y + 2)); self.w((x, y + 8), (x, y + 10))
        self.power('GND', x, y + 10)
        return r

    def pullup(self, val, x, y, net, rail='+3V3', **kw):
        r = self.R(val, x, y - 5, nets=(rail, net), **kw)
        self.w((x, y), (x, y - 2)); self.w((x, y - 8), (x, y - 10))
        self.power(rail, x, y - 10)
        return r

    def rail_up(self, name, x, y, n=2):
        """Power symbol n units above a rail point."""
        self.w((x, y), (x, y - n)); self.power(name, x, y - n)

    def gnd_down(self, x, y, n=2):
        self.w((x, y), (x, y + n)); self.power('GND', x, y + n)

    def series_r(self, val, x, y, nets, **kw):
        """Horizontal resistor centred at x,y: pin1 (nets[0]) at x-3, pin2 at x+3."""
        return self.R(val, x, y, rot=90, nets=nets, **kw)

    def gl(self, net, x, y, direction='right', shape='bidirectional'):
        self.glabel(net, self.P(x, y), direction, shape)

    def lab(self, net, x, y):
        self.label(net, self.P(x, y))

    def finish(self):
        for k, v in self.golden.items():
            if k in ALL_GOLDEN and ALL_GOLDEN[k] != v:
                raise ValueError('conflicting golden net for %s' % (k,))
            ALL_GOLDEN[k] = v
        self.save(OUT)
        return self.check()
