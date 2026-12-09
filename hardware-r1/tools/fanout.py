"""Plane fan-out: give every GND / +3V3 SMD pad a short stub and a via into the inner planes.

Done deterministically (and locked) so the autorouter only has to deal with real signal routing.
"""
import math
import pcbnew
from pcbnew import FromMM, ToMM, VECTOR2I
from shapely.geometry import Point, LineString, box
from shapely.strtree import STRtree

VIA_D, VIA_DRILL = 0.5, 0.3
CLR = 0.15            # copper-to-copper to other nets
EDGE = 0.7            # via centre to board edge
PLANE_NETS = ('GND', '+3V3')
DIRS8 = [(1, 0), (0, 1), (-1, 0), (0, -1), (1, 1), (-1, 1), (-1, -1), (1, -1)]


def P(x, y):
    return VECTOR2I(FromMM(x), FromMM(y))


class Obst:
    """Spatial index of copper obstacles: (geometry, net name, kind)."""

    def __init__(self):
        self.items = []
        self.tree = None

    def add(self, geom, net, kind):
        self.items.append((geom, net, kind))
        self.tree = None

    def query(self, geom):
        if self.tree is None:
            self.tree = STRtree([g for g, _, _ in self.items])
        return [self.items[i] for i in self.tree.query(geom)]


def collect(board):
    ob = Obst()
    for fp in board.GetFootprints():
        for p in fp.Pads():
            bb = p.GetBoundingBox()
            g = box(ToMM(bb.GetLeft()), ToMM(bb.GetTop()), ToMM(bb.GetRight()), ToMM(bb.GetBottom()))
            kind = 'pad'
            if p.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH:
                kind = 'npth'
                g = g.buffer(0.15)
            ob.add(g, p.GetNetname(), kind)
    for t in board.GetTracks():
        if t.GetClass() == 'PCB_VIA':
            c = t.GetPosition()
            ob.add(Point(ToMM(c.x), ToMM(c.y)).buffer(ToMM(t.GetWidth(pcbnew.F_Cu)) / 2), t.GetNetname(), 'via')
        else:
            a, b = t.GetStart(), t.GetEnd()
            ob.add(LineString([(ToMM(a.x), ToMM(a.y)), (ToMM(b.x), ToMM(b.y))]).buffer(ToMM(t.GetWidth()) / 2), t.GetNetname(), 'track')
    return ob


def via_ok(ob, x, y, net, bounds, own_pad_geom=None):
    x0, y0, x1, y1 = bounds
    if not (x0 + EDGE <= x <= x1 - EDGE and y0 + EDGE <= y <= y1 - EDGE):
        return False
    v = Point(x, y).buffer(VIA_D / 2)
    for g, n, kind in ob.query(v.buffer(0.6)):
        d = v.distance(g)
        if kind == 'via':
            if n == net:
                if d < 0.25:      # same net: keep drills apart
                    return False
            elif d < 0.25:        # different-net vias: 0.25 copper gap (and 0.45 drill wall)
                return False
        elif kind == 'npth':
            if d < 0.25:
                return False
        elif n == net:
            if g is own_pad_geom:
                continue
            if d < 0.08:          # no via-in-pad on somebody else's pad
                return False
        elif d < CLR:
            return False
    return True


def stub_ok(ob, a, b, w, net):
    s = LineString([a, b]).buffer(w / 2)
    for g, n, kind in ob.query(s.buffer(0.3)):
        if n == net and kind != 'npth':
            continue
        if s.distance(g) < CLR:
            return False
    return True


def add_via(board, ob, x, y, netinfo, name):
    v = pcbnew.PCB_VIA(board)
    v.SetPosition(P(x, y)); v.SetWidth(pcbnew.F_Cu, FromMM(VIA_D)); v.SetDrill(FromMM(VIA_DRILL))
    v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu); v.SetNet(netinfo); v.SetLocked(True)
    board.Add(v)
    ob.add(Point(x, y).buffer(VIA_D / 2), name, 'via')


def add_stub(board, ob, a, b, w, netinfo, name):
    t = pcbnew.PCB_TRACK(board)
    t.SetStart(P(*a)); t.SetEnd(P(*b)); t.SetWidth(FromMM(w)); t.SetLayer(pcbnew.F_Cu); t.SetNet(netinfo); t.SetLocked(True)
    board.Add(t)
    ob.add(LineString([a, b]).buffer(w / 2), name, 'track')


def run(board, netmap, bounds, mcu='U4', verbose=True):
    ob = collect(board)
    todo = []
    routed_ends = set()
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        c = fp.GetPosition(); cx, cy = ToMM(c.x), ToMM(c.y)
        pads = [p for p in fp.Pads()]
        for p in pads:
            net = p.GetNetname()
            if net not in PLANE_NETS or p.GetAttribute() != pcbnew.PAD_ATTRIB_SMD:
                continue
            bb = p.GetBoundingBox()
            w, h = ToMM(bb.GetWidth()), ToMM(bb.GetHeight())
            px, py = ToMM(p.GetPosition().x), ToMM(p.GetPosition().y)
            if (round(px, 3), round(py, 3), net) in routed_ends or any(
                    n == net and k == 'track' and g.intersects(Point(px, py)) for g, n, k in ob.query(Point(px, py))):
                continue                      # already hand-routed
            todo.append((ref, p.GetNumber(), net, px, py, w, h, cx, cy, len(pads)))
    # exposed pad of the MCU: via grid straight into the ground plane
    placed, failed, shared = 0, [], 0
    by_net_vias = {n: [] for n in PLANE_NETS}
    rest = []
    for item in todo:
        ref, num, net, px, py, w, h, cx, cy, npads = item
        if ref == mcu and w > 2.0:
            for ix in (-1.1, 0, 1.1):
                for iy in (-1.1, 0, 1.1):
                    add_via(board, ob, px + ix, py + iy, netmap[net], net)
                    by_net_vias[net].append((px + ix, py + iy)); placed += 1
        else:
            rest.append(item)

    def prio(it):
        ref, num, net, px, py, w, h, cx, cy, npads = it
        return (0 if ref == mcu else 1, -npads, ref, num)

    for ref, num, net, px, py, w, h, cx, cy, npads in sorted(rest, key=prio):
        own = box(px - w / 2, py - h / 2, px + w / 2, py + h / 2)
        own_geom = None
        for g, n, kind in ob.query(own):
            if kind == 'pad' and n == net and g.equals_exact(own, 1e-6):
                own_geom = g
        sw = min(0.3, min(w, h))
        ox, oy = px - cx, py - cy
        # outward unit direction snapped to the dominant axis
        if abs(ox) < 1e-6 and abs(oy) < 1e-6:
            out = (0, 1)
        elif abs(ox) >= abs(oy):
            out = (1 if ox > 0 else -1, 0)
        else:
            out = (0, 1 if oy > 0 else -1)
        inw = (-out[0], -out[1])
        perp = [(-out[1], out[0]), (out[1], -out[0])]
        diag_out = [(out[0] + q[0], out[1] + q[1]) for q in perp]
        diag_in = [(inw[0] + q[0], inw[1] + q[1]) for q in perp]
        if ref == mcu:
            order = [inw] + diag_in             # QFN power pins: via goes under the package
            steps = (0.45, 0.6, 0.8, 1.0, 1.25, 1.5)
        elif npads <= 2:
            order = [out] + perp + diag_out      # passives: never back between their own pads
            steps = (0.4, 0.55, 0.75, 1.0, 1.3, 1.7)
        else:
            order = [out, inw] + perp + diag_out + diag_in
            steps = (0.4, 0.55, 0.75, 1.0, 1.3, 1.7, 2.2)
        done = False
        # 1) share an existing same-net via if one is right there
        best = None
        for (vx, vy) in by_net_vias[net]:
            d = math.hypot(vx - px, vy - py)
            if d < 1.3 and (best is None or d < best[0]):
                edge_d = Point(vx, vy).buffer(VIA_D / 2).distance(own)
                if edge_d >= 0.08 and stub_ok(ob, (px, py), (vx, vy), sw, net):
                    best = (d, vx, vy)
        if best and ref != mcu:
            add_stub(board, ob, (px, py), (best[1], best[2]), sw, netmap[net], net)
            shared += 1
            continue
        # 2) new via
        for st in steps:
            for d in order:
                n = math.hypot(*d)
                ux, uy = d[0] / n, d[1] / n
                # distance from pad centre to pad edge along this direction
                ext = min((w / 2) / abs(ux) if abs(ux) > 1e-9 else 1e9, (h / 2) / abs(uy) if abs(uy) > 1e-9 else 1e9)
                r = ext + VIA_D / 2 + (st - 0.25)
                vx, vy = round(px + ux * r, 3), round(py + uy * r, 3)
                if via_ok(ob, vx, vy, net, bounds, own_geom) and stub_ok(ob, (px, py), (vx, vy), sw, net):
                    add_stub(board, ob, (px, py), (vx, vy), sw, netmap[net], net)
                    add_via(board, ob, vx, vy, netmap[net], net)
                    by_net_vias[net].append((vx, vy)); placed += 1; done = True
                    break
            if done:
                break
        if not done:
            failed.append((ref, num, net))
    if verbose:
        print('fanout: %d vias, %d shared stubs, %d failed %s' % (placed, shared, len(failed), failed))
    return failed
