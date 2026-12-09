"""5 V distribution, routed deliberately: wide, short on top at the parts, long hauls on PWR.Cu (inside the 3V3 pour)."""
from myroute import Router, padxy


def run(board, netmap):
    r = Router(board, netmap)
    haul = dict(width=0.5, clr=0.15, via=(0.6, 0.3), layer_cost=(3.0, 1.0, 2.5), via_cost=10.0, lock=True)   # long: PWR.Cu
    pw = dict(width=0.5, clr=0.15, via=(0.6, 0.3), layer_cost=(1.0, 2.0, 2.0), via_cost=30.0, lock=True)   # local: stay on top
    thin = dict(width=0.25, clr=0.15, via=(0.6, 0.3), layer_cost=(1.0, 2.0, 2.0), via_cost=30.0, lock=True)
    plan = [
        ('VBUS', [('J1.A4B9', 'C1.1', pw), ('J1.B4A9', 'J1.A4B9', pw), ('U1.5', 'J1.A4B9', thin), ('C1.1', 'Q1.2', pw),
                  ('R6.1', 'Q1.2', thin), ('C5.1', 'R6.1', thin), ('U2.1', 'Q1.2', dict(haul, width=0.25)), ('C2.1', 'U2.1', thin)]),
        ('+5V', [('Q1.3', 'C6.1', pw), ('C6.1', 'U7.5', haul), ('C33.1', 'U7.5', pw), ('C6.1', 'C7.1', haul), ('C7.1', 'U3.4', pw),
                 ('U3.1', 'U3.4', thin), ('U7.5', 'U8.5', haul), ('C41.1', 'U8.5', pw)]),
        ('/Peripherals/PERIPH_5V', [('U7.1', 'C34.1', pw), ('R28.1', 'U7.1', thin), ('R27.1', 'R28.1', thin), ('J3.18', 'R28.1', thin),
                                    ('U7.1', 'C35.1', haul), ('C36.1', 'C35.1', pw), ('J9.4', 'C36.1', pw), ('R33.1', 'C36.1', thin),
                                    ('R31.1', 'R33.1', thin)]),
        ('/Peripherals/VBUS_HOST', [('U8.1', 'C39.1', pw), ('C40.1', 'C39.1', pw), ('J2.1', 'C39.1', pw), ('U9.5', 'J2.1', thin)]),
    ]
    bad = []
    for net, conns in plan:
        for a, b, kw in conns:
            pa = padxy(board, *a.split('.')); pb = padxy(board, *b.split('.'))
            if not r.connect(net, pa, pb, **kw):
                bad.append((net, a, b))
    print('power: failed', bad)
    return bad
