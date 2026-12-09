"""Small two-layer grid router (A*, 45-degree, direction-aware) for hand-directed connections.

Used for the things the autorouter is bad at: long power runs that belong on the bottom layer, and
mopping up the few connections it leaves open.  Works on F.Cu/B.Cu only; the inner layers stay solid planes.
"""
import heapq
import math
import numpy as np
import pcbnew
from pcbnew import FromMM, ToMM, VECTOR2I

G = 0.1                       # grid pitch, mm
X0, Y0, W, H = 100.0, 100.0, 85.0, 56.0
NX, NY = int(round(W / G)) + 1, int(round(H / G)) + 1
LAYERS = (pcbnew.F_Cu, pcbnew.In2_Cu, pcbnew.B_Cu)     # top, PWR.Cu, bottom  (In1 = GND plane, never routed)
NL = len(LAYERS)
ALL = set(range(NL))
LIDX = {l: i for i, l in enumerate(LAYERS)}
PWR = 1
DIRS = [(1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1), (0, -1), (1, -1)]
DCOST = [1.0, 1.4142] * 4
GRAVE = []


def P(x, y):
    return VECTOR2I(FromMM(x), FromMM(y))


def cell(x, y):
    return int(round((x - X0) / G)), int(round((y - Y0) / G))


def xy(i, j):
    return round(X0 + i * G, 4), round(Y0 + j * G, 4)


class Shapes:
    """All copper on the board as simple primitives: ('c', x, y, r) | ('r', x0, y0, x1, y1) | ('s', x0, y0, x1, y1, hw)."""

    def __init__(self, board):
        self.board = board
        self.items = []          # (prim, net, layers(set of 0/1), kind)
        for fp in board.GetFootprints():
            for p in fp.Pads():
                bb = p.GetBoundingBox()
                x0, y0, x1, y1 = ToMM(bb.GetLeft()), ToMM(bb.GetTop()), ToMM(bb.GetRight()), ToMM(bb.GetBottom())
                attr = p.GetAttribute()
                if attr == pcbnew.PAD_ATTRIB_SMD:
                    lay = {0} if p.IsOnLayer(pcbnew.F_Cu) else {NL - 1}
                    kind = 'smd'
                else:
                    lay = set(ALL)
                    kind = 'npth' if attr == pcbnew.PAD_ATTRIB_NPTH else 'th'
                w, h = x1 - x0, y1 - y0
                if kind != 'smd' and abs(w - h) < 0.05:
                    prim = ('c', (x0 + x1) / 2, (y0 + y1) / 2, w / 2)
                else:
                    prim = ('r', x0, y0, x1, y1)
                self.items.append((prim, p.GetNetname(), lay, kind, None))
        for t in board.GetTracks():
            self.add_track(t)

    def add_track(self, t):
        if t.GetClass() == 'PCB_VIA':
            c = t.GetPosition()
            self.items.append((('c', ToMM(c.x), ToMM(c.y), ToMM(t.GetWidth(pcbnew.F_Cu)) / 2), t.GetNetname(), set(ALL), 'via', t))
        else:
            a, b = t.GetStart(), t.GetEnd()
            li = LIDX.get(t.GetLayer())
            if li is None:
                return
            self.items.append((('s', ToMM(a.x), ToMM(a.y), ToMM(b.x), ToMM(b.y), ToMM(t.GetWidth()) / 2), t.GetNetname(), {li}, 'track', t))


def _stamp(grid, prim, infl, val=True):
    """Mark every cell whose centre is within `infl` of the primitive."""
    if prim[0] == 'c':
        _, cx, cy, r = prim
        R = r + infl
        bx0, by0, bx1, by1 = cx - R, cy - R, cx + R, cy + R
    elif prim[0] == 'r':
        _, rx0, ry0, rx1, ry1 = prim
        bx0, by0, bx1, by1 = rx0 - infl, ry0 - infl, rx1 + infl, ry1 + infl
    else:
        _, sx0, sy0, sx1, sy1, hw = prim
        R = hw + infl
        bx0, by0, bx1, by1 = min(sx0, sx1) - R, min(sy0, sy1) - R, max(sx0, sx1) + R, max(sy0, sy1) + R
    i0 = max(0, int(math.floor((bx0 - X0) / G))); i1 = min(NX - 1, int(math.ceil((bx1 - X0) / G)))
    j0 = max(0, int(math.floor((by0 - Y0) / G))); j1 = min(NY - 1, int(math.ceil((by1 - Y0) / G)))
    if i1 < i0 or j1 < j0:
        return
    xs = X0 + np.arange(i0, i1 + 1) * G
    ys = Y0 + np.arange(j0, j1 + 1) * G
    XX, YY = np.meshgrid(xs, ys, indexing='ij')
    if prim[0] == 'c':
        m = (XX - cx) ** 2 + (YY - cy) ** 2 <= R * R
    elif prim[0] == 'r':
        dx = np.maximum(np.maximum(rx0 - XX, XX - rx1), 0)
        dy = np.maximum(np.maximum(ry0 - YY, YY - ry1), 0)
        m = dx * dx + dy * dy <= infl * infl
    else:
        vx, vy = sx1 - sx0, sy1 - sy0
        L2 = vx * vx + vy * vy
        if L2 < 1e-12:
            m = (XX - sx0) ** 2 + (YY - sy0) ** 2 <= R * R
        else:
            tt = np.clip(((XX - sx0) * vx + (YY - sy0) * vy) / L2, 0, 1)
            m = (XX - (sx0 + tt * vx)) ** 2 + (YY - (sy0 + tt * vy)) ** 2 <= R * R
    sub = grid[i0:i1 + 1, j0:j1 + 1]
    sub[m] = val


class Router:
    def __init__(self, board, netmap, edge=0.5):
        self.board, self.netmap = board, netmap
        self.sh = Shapes(board)
        self.edge = edge
        self.ripped, self.created, self.ripped_items, self.fail = [], [], [], ''

    def masks(self, net, hw, clr, via_r, rip=False, norip=()):
        """blocked[layer] for a track of half-width hw; viablk for a via of radius via_r; own[layer] = same-net copper.
        With rip=True, unlocked routed copper of other nets is not blocked but recorded in soft[layer]/vsoft (owner net index)."""
        blk = [np.zeros((NX, NY), bool) for _ in range(NL)]
        vb = np.zeros((NX, NY), bool)
        own = [np.zeros((NX, NY), bool) for _ in range(NL)]
        soft = [np.full((NX, NY), -1, np.int16) for _ in range(NL)]
        vsoft = np.full((NX, NY), -1, np.int16)
        self.netidx = {}
        m = 0.04          # grid slack
        for prim, n, lay, kind, obj in self.sh.items:
            if kind == 'resv':
                if n != net:
                    for l in lay:
                        _stamp(blk[l], prim, hw + clr + m)
                    if prim[0] == 'c':
                        _stamp(vb, prim, via_r + clr + m)      # somebody else's reserved via site
                continue
            if rip and obj is not None and n != net and n not in norip and not obj.IsLocked():
                k = self.netidx.setdefault(n, len(self.netidx))
                for l in lay:
                    _stamp(soft[l], prim, hw + clr + m, k)
                _stamp(vsoft, prim, via_r + (max(clr, 0.25) if kind == 'via' else clr) + m, k)
                continue
            if n == net and kind != 'npth':
                for l in lay:
                    _stamp(own[l], prim, 0.0)
                if kind == 'smd':
                    _stamp(vb, prim, via_r + 0.1)          # no via-in-pad
                elif kind in ('via', 'th'):
                    _stamp(vb, prim, via_r + 0.2)          # keep drills apart
                continue
            c = clr if kind != 'npth' else max(clr, 0.25)
            for l in lay:
                # on PWR.Cu keep clear of 3V3 vias/pins so the plane can still reach them
                extra = 0.3 if (l == PWR and n == '+3V3' and kind in ('via', 'th')) else 0.0
                _stamp(blk[l], prim, hw + c + m + extra)
            if kind in ('via', 'th', 'npth'):
                _stamp(vb, prim, via_r + max(c, 0.25) + m)
            else:
                _stamp(vb, prim, via_r + c + m)
        for l in range(NL):
            blk[l][own[l]] = False        # copper of this net that is already there is always legal to stand on
        e = int(math.ceil(self.edge / G))
        for a in blk + [vb]:
            a[:e, :] = True; a[-e:, :] = True; a[:, :e] = True; a[:, -e:] = True
        # rounded board corners (r = 3 mm)
        r = 3.0
        for (cx, cy, sx, sy) in ((X0 + r, Y0 + r, -1, -1), (X0 + W - r, Y0 + r, 1, -1), (X0 + r, Y0 + H - r, -1, 1), (X0 + W - r, Y0 + H - r, 1, 1)):
            i0, j0 = cell(cx, cy)
            n = int(r / G) + 1
            for di in range(n + 1):
                for dj in range(n + 1):
                    if math.hypot(di, dj) * G > r - self.edge:
                        i, j = i0 + sx * di, j0 + sy * dj
                        if 0 <= i < NX and 0 <= j < NY:
                            vb[i, j] = True
                            for a in blk:
                                a[i, j] = True
        return blk, vb, own, soft, vsoft

    def connect(self, net, a, b, width=0.15, clr=0.15, via=(0.5, 0.3), layer_cost=(1.0, 1.5, 1.0), via_cost=25.0,
                turn_cost=0.6, lock=False, max_nodes=3000000, verbose=True, hweight=1.25, rip=False, norip=(), soft_cost=6.0, fast=True):
        """Route net from point a=(x, y, layer_index) to b=(x, y, layer_index or None for either)."""
        hw = width / 2
        self.ripped, self.created, self.ripped_items = [], [], []
        blk, vb, own, soft, vsoft = self.masks(net, hw, clr, via[0] / 2, rip, norip)
        (ax, ay, al), (bx, by, bl) = a, b
        s = cell(ax, ay); t = cell(bx, by)
        goals = {(t[0], t[1], l) for l in (range(NL) if bl is None else (bl,))}
        # endpoints are legal by definition (pad centres)
        for (i, j, l) in list(goals):
            blk[l][i, j] = False

        def hfun(i, j):
            dx, dy = abs(i - t[0]), abs(j - t[1])
            return (max(dx, dy) + 0.4142 * min(dx, dy)) * min(layer_cost) * hweight

        dist = {}
        prev = {}
        dirof = {}
        pq = []
        # fast: one state per cell and layer (the arrival direction is remembered, not searched) - far fewer nodes
        mk = (lambda i_, j_, l_, k_: (i_, j_, l_)) if fast else (lambda i_, j_, l_, k_: (i_, j_, l_, k_))
        for l0 in (range(NL) if al is None else (al,)):
            blk[l0][s[0], s[1]] = False
            st0 = mk(s[0], s[1], l0, 8)
            dist[st0] = 0.0; dirof[st0] = 8
            pq.append((hfun(s[0], s[1]), 0.0, st0))
        found = None
        n = 0
        self.fail = ''
        while pq:
            f, g, st = heapq.heappop(pq)
            if g > dist.get(st, 1e18) + 1e-9:
                continue
            i, j, l = st[:3]
            d = dirof[st]
            if (i, j, l) in goals:
                found = st
                break
            n += 1
            if n > max_nodes:
                self.fail = 'nodes'
                break
            b_l = blk[l]
            o_l = own[l]
            for k in range(8):
                di, dj = DIRS[k]
                ni, nj = i + di, j + dj
                if not (0 <= ni < NX and 0 <= nj < NY) or b_l[ni, nj]:
                    continue
                if k & 1 and (b_l[i + di, j] or b_l[i, j + dj]):
                    continue          # no squeezing diagonally past a corner
                step = DCOST[k] * (0.05 if (o_l[ni, nj] and o_l[i, j]) else layer_cost[l])
                if rip and soft[l][ni, nj] >= 0:
                    step += soft_cost
                if d != 8 and k != d:
                    dd = min((k - d) % 8, (d - k) % 8)
                    if dd > 2:
                        continue      # no acute turns
                    step += turn_cost * dd
                ns = mk(ni, nj, l, k)
                ng = g + step
                if ng < dist.get(ns, 1e18):
                    dist[ns] = ng; prev[ns] = st; dirof[ns] = k
                    heapq.heappush(pq, (ng + hfun(ni, nj), ng, ns))
            # layer change
            if not vb[i, j]:
                for ol in range(NL):
                    if ol == l or blk[ol][i, j]:
                        continue
                    ns = mk(i, j, ol, 8)
                    ng = g + via_cost + (soft_cost * 6 if (rip and (vsoft[i, j] >= 0 or soft[ol][i, j] >= 0)) else 0.0)
                    if ng < dist.get(ns, 1e18):
                        dist[ns] = ng; prev[ns] = st; dirof[ns] = 8
                        heapq.heappush(pq, (ng + hfun(i, j), ng, ns))
        if not found:
            self.fail = self.fail or 'blocked'
            if verbose:
                print('  ROUTE FAILED %s (%.2f,%.2f)->(%.2f,%.2f) after %d nodes' % (net, ax, ay, bx, by, n))
            return False
        path = [found]
        while path[-1] in prev:
            path.append(prev[path[-1]])
        path.reverse()
        self.ripped = []
        self.created = []
        self.ripped_items = []
        if rip:
            inv = {v: k for k, v in self.netidx.items()}
            hit = set()
            for u, q in zip([path[0]] + path, path):
                if soft[q[2]][q[0], q[1]] >= 0:
                    hit.add(int(soft[q[2]][q[0], q[1]]))
                if u[2] != q[2]:
                    for arr in [vsoft] + soft:
                        if arr[q[0], q[1]] >= 0:
                            hit.add(int(arr[q[0], q[1]]))
            for k in hit:
                self.rip_net(inv[k])
                self.ripped.append(inv[k])
            # the owner maps hold one net per cell; look again until nothing rippable is left under the new path
            for _ in range(6):
                if not hit:
                    break
                blk2, vb2, own2, soft2, vsoft2 = self.masks(net, hw, clr, via[0] / 2, True, norip)
                inv = {v: k for k, v in self.netidx.items()}
                hit = set()
                for u, q in zip([path[0]] + path, path):
                    if soft2[q[2]][q[0], q[1]] >= 0:
                        hit.add(int(soft2[q[2]][q[0], q[1]]))
                    if u[2] != q[2]:
                        for arr in [vsoft2] + soft2:
                            if arr[q[0], q[1]] >= 0:
                                hit.add(int(arr[q[0], q[1]]))
                for k in hit:
                    self.rip_net(inv[k])
                    self.ripped.append(inv[k])
        # emit: collapse collinear runs per layer, vias at layer changes
        ni = self.netmap[net]
        pts = [(path[0][0], path[0][1])]
        cur_l = path[0][2]
        segs = []
        vias = []
        for q in path[1:]:
            if q[2] != cur_l:
                segs.append((cur_l, pts)); vias.append((q[0], q[1]))
                pts = [(q[0], q[1])]; cur_l = q[2]
            else:
                pts.append((q[0], q[1]))
        segs.append((cur_l, pts))
        length = 0.0
        for l, pp in segs:
            if len(pp) < 2:
                continue
            simp = [pp[0]]
            for u in range(1, len(pp) - 1):
                d1 = (pp[u][0] - pp[u - 1][0], pp[u][1] - pp[u - 1][1]); d2 = (pp[u + 1][0] - pp[u][0], pp[u + 1][1] - pp[u][1])
                if d1 != d2:
                    simp.append(pp[u])
            simp.append(pp[-1])
            for u, v in zip(simp, simp[1:]):
                (x1, y1), (x2, y2) = xy(*u), xy(*v)
                # skip pieces that only retrace existing copper of the same net
                if all(own[l][c] for c in (u, v)) and self._on_own(own[l], u, v):
                    continue
                tr = pcbnew.PCB_TRACK(self.board)
                tr.SetStart(P(x1, y1)); tr.SetEnd(P(x2, y2)); tr.SetWidth(FromMM(width)); tr.SetLayer(LAYERS[l]); tr.SetNet(ni)
                if lock: tr.SetLocked(True)
                self.board.Add(tr); self.sh.add_track(tr); self.created.append(tr)
                length += math.hypot(x2 - x1, y2 - y1)
        # tie the grid path to the exact end points
        for (ex, ey, el), (ci, cj, cl) in (((ax, ay, al), path[0][:3]), ((bx, by, bl), path[-1][:3])):
            gx, gy = xy(ci, cj)
            if math.hypot(gx - ex, gy - ey) > 0.004:
                tr = pcbnew.PCB_TRACK(self.board)
                tr.SetStart(P(ex, ey)); tr.SetEnd(P(gx, gy)); tr.SetWidth(FromMM(width)); tr.SetLayer(LAYERS[cl]); tr.SetNet(ni)
                if lock: tr.SetLocked(True)
                self.board.Add(tr); self.sh.add_track(tr); self.created.append(tr)
        for (i, j) in vias:
            x, y = xy(i, j)
            v = pcbnew.PCB_VIA(self.board)
            v.SetPosition(P(x, y)); v.SetWidth(pcbnew.F_Cu, FromMM(via[0])); v.SetDrill(FromMM(via[1]))
            v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu); v.SetNet(ni)
            if lock: v.SetLocked(True)
            self.board.Add(v); self.sh.add_track(v); self.created.append(v)
        if verbose:
            print('  routed %-28s %.1f mm, %d vias, %d nodes' % (net, length, len(vias), n))
        return True

    def rip_net(self, net):
        """Remove every unlocked track and via of a net from the board."""
        keep = []
        for it in self.sh.items:
            prim, n, lay, kind, obj = it
            if n == net and obj is not None and not obj.IsLocked():
                self.board.Remove(obj)
                GRAVE.append(obj)        # keep the proxy alive: letting SWIG free removed items corrupts its type table
                self.ripped_items.append(it)
            else:
                keep.append(it)
        self.sh.items = keep

    def undo(self, created, ripped_items):
        """Roll back: drop the given new tracks/vias and put ripped ones back."""
        ids = {id(o) for o in created}
        self.sh.items = [it for it in self.sh.items if it[4] is None or id(it[4]) not in ids]
        for o in created:
            self.board.Remove(o); GRAVE.append(o)
        for it in ripped_items:
            self.board.Add(it[4]); self.sh.items.append(it)

    def net_pads(self, net):
        out = []
        for fp in self.board.GetFootprints():
            for p in fp.Pads():
                if p.GetNetname() == net:
                    l = None if p.GetAttribute() != pcbnew.PAD_ATTRIB_SMD else 0
                    out.append((ToMM(p.GetPosition().x), ToMM(p.GetPosition().y), l))
        return out

    @staticmethod
    def _on_own(own, u, v):
        steps = max(abs(v[0] - u[0]), abs(v[1] - u[1]))
        if steps == 0:
            return True
        for k in range(steps + 1):
            i = u[0] + (v[0] - u[0]) * k // steps; j = u[1] + (v[1] - u[1]) * k // steps
            if not own[i, j]:
                return False
        return True


def padxy(board, ref, num):
    fp = board.FindFootprintByReference(ref)
    for p in fp.Pads():
        if p.GetNumber() == num:
            l = None if p.GetAttribute() != pcbnew.PAD_ATTRIB_SMD else 0
            return (ToMM(p.GetPosition().x), ToMM(p.GetPosition().y), l)
    raise KeyError((ref, num))
