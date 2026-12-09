"""Staged routing of everything that is not hand-routed: shortest connections first, in passes of growing reach.

  pass 1..n : take the open ratsnest edges from KiCad, route the ones shorter than the pass limit (shortest first),
              re-read the ratsnest, raise the limit.
Short hops are kept on the top layer; long ones may drop to the bottom layer through vias.
"""
import json
import math
import re
import subprocess
import sys
import pcbnew
from pcbnew import ToMM
from myroute import Router

PCB = '/home/claude/proj/rp2350-pi-console/rp2350-pi-console.kicad_pcb'
PLANES = ('GND', '+3V3')
WIDTH = {'/Power/BUCK_SW': 0.5, '/Power/BUCK_FB': 0.2, 'VBUS': 0.4, '+5V': 0.4, '/Peripherals/PERIPH_5V': 0.4,
         '/Peripherals/VBUS_HOST': 0.4, '+1V1': 0.3, '/MCU/VREG_AVDD': 0.2}


def ratsnest():
    subprocess.run(['kicad-cli', 'pcb', 'drc', '--format', 'json', '--severity-all', '--refill-zones', '--units', 'mm',
                    '-o', '/tmp/drc_ar.json', PCB], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    d = json.load(open('/tmp/drc_ar.json'))
    out = []
    for u in d.get('unconnected_items', []):
        its = u['items']
        if len(its) != 2:
            continue
        m = re.search(r'\[(.*?)\]', its[0]['description'])
        if not m:
            continue
        net = m.group(1)
        ends = []
        for it in its:
            desc = it['description']
            on = [i for i, nm_ in enumerate(('F.Cu', 'PWR.Cu', 'B.Cu')) if nm_ in desc]
            if desc.startswith('PTH pad') or desc.startswith('Via') or len(on) != 1:
                lay = None
            else:
                lay = on[0]
            ends.append((it['pos']['x'], it['pos']['y'], lay))
        L = math.hypot(ends[0][0] - ends[1][0], ends[0][1] - ends[1][1])
        out.append((L, net, ends[0], ends[1]))
    out.sort()
    return out, d


def reserve_mcu_escapes(board, router, open_nets):
    """Keep an escape free for every MCU pin that still needs routing, alternating along each side:
    one pin keeps a straight exit outward on the top layer, the next keeps a via site just under the package."""
    u = board.FindFootprintByReference('U4')
    c = u.GetPosition(); cx, cy = ToMM(c.x), ToMM(c.y)
    pads = {int(p.GetNumber()): p for p in u.Pads() if p.GetNumber().isdigit() and int(p.GetNumber()) <= 80}
    power = {n for n, p in pads.items() if p.GetNetname() in ('+3V3', '+1V1', 'GND')}
    n_in = n_out = 0
    for side in range(4):
        prev_in = False
        for num in range(side * 20 + 1, side * 20 + 21):
            p = pads[num]
            net = p.GetNetname()
            if num in power:
                prev_in = True            # supply pins already have a via under the package
                continue
            if net not in open_nets:
                prev_in = False
                continue
            px, py = ToMM(p.GetPosition().x), ToMM(p.GetPosition().y)
            dx, dy = px - cx, py - cy
            if abs(dx) > abs(dy):
                ox, oy = (1 if dx > 0 else -1), 0
            else:
                ox, oy = 0, (1 if dy > 0 else -1)
            nxt_power = (num + 1) in power and (num % 20) != 0
            if not prev_in and not nxt_power:
                vx, vy = px - ox * 0.9, py - oy * 0.9
                router.sh.items.append((('s', px, py, vx, vy, 0.075), net, {0}, 'resv', None))
                router.sh.items.append((('c', vx, vy, 0.25), net, {0, 1, 2}, 'resv', None))
                prev_in = True; n_in += 1
            else:
                router.sh.items.append((('s', px, py, px + ox * 1.8, py + oy * 1.8, 0.075), net, {0}, 'resv', None))
                prev_in = False; n_out += 1
    return n_in + n_out


def params(net, L):
    w = WIDTH.get(net, 0.15)
    short = L < 6
    return dict(width=w, clr=0.15, via=(0.5, 0.3) if w < 0.3 else (0.6, 0.3),
                layer_cost=(1.0, 2.0, 1.15) if short else (1.0, 1.3, 1.0), via_cost=40.0 if short else 14.0, verbose=False)


def main(limits=(2.5, 5, 9, 16, 30, 200), rip_iters=14):
    import collections
    board = pcbnew.LoadBoard(PCB)
    nm = {str(k): v for k, v in board.GetNetsByName().items()}
    log = lambda *s: print(*s, flush=True)
    # ---- stage 1: shortest first, no rip-up
    for pi, lim in enumerate(limits):
        pcbnew.SaveBoard(PCB, board)
        rn, _ = ratsnest()
        rn = [r for r in rn if r[1] not in PLANES]
        todo = [r for r in rn if r[0] <= lim]
        if not rn:
            break
        router = Router(board, nm)
        reserve_mcu_escapes(board, router, {r[1] for r in rn})
        ok = bad = 0
        for L, net, a, b in todo:
            if a[2] is None and b[2] is not None:
                a, b = b, a
            if router.connect(net, a, b, max_nodes=1500000, hweight=1.6, **params(net, L)):
                ok += 1
            else:
                bad += 1
        log('pass %d (<= %.1f mm): %d open, %d tried, %d routed, %d failed' % (pi + 1, lim, len(rn), len(todo), ok, bad))
    # ---- stage 2: rip-up and retry
    ripcount = collections.Counter()
    for it in range(rip_iters):
        pcbnew.SaveBoard(PCB, board)
        rn, _ = ratsnest()
        rn = [r for r in rn if r[1] not in PLANES]
        if not rn:
            break
        router = Router(board, nm)
        reserve_mcu_escapes(board, router, {r[1] for r in rn})
        gone = set()
        ok = bad = 0
        for L, net, a, b in rn:
            if net in gone:
                continue
            if a[2] is None and b[2] is not None:
                a, b = b, a
            norip = {n for n, c in ripcount.items() if c >= 2}
            if router.connect(net, a, b, rip=True, norip=norip, max_nodes=5000000, hweight=2.0, soft_cost=20.0, **params(net, L)):
                ok += 1
                for n in router.ripped:
                    ripcount[n] += 1; gone.add(n)
            else:
                bad += 1
                log('   hard-blocked: %s %.1f mm (%.1f,%.1f)->(%.1f,%.1f)' % (net, L, a[0], a[1], b[0], b[1]))
        log('rip iteration %d: %d open, %d routed, %d failed, ripped %s' % (it + 1, len(rn), ok, bad, sorted(gone)))
    pcbnew.SaveBoard(PCB, board)
    rn, d = ratsnest()
    rn = [r for r in rn if r[1] not in PLANES]
    log('remaining open:', len(rn), [(r[1], round(r[0], 1)) for r in rn])


def reroute_net(router, net):
    """Route a completely unrouted net pad to pad (nearest-first), strictly.  Returns (ok, created objects)."""
    pads = router.net_pads(net)
    made = []
    if len(pads) < 2:
        return True, made
    done = [pads[0]]; rest = pads[1:]
    while rest:
        # nearest remaining pad to the connected set
        k, j = min(((math.hypot(p[0] - q[0], p[1] - q[1]), (pi, qi)) for pi, p in enumerate(rest) for qi, q in enumerate(done)))[1]
        p, q = rest[k], done[j]
        L = math.hypot(p[0] - q[0], p[1] - q[1])
        a, b = (p, q) if p[2] is not None else (q, p)
        ok = router.connect(net, a, b, max_nodes=1500000, hweight=1.6, **params(net, L))
        made += router.created
        if not ok:
            return False, made
        done.append(p); rest.pop(k)
    return True, made


def finish(rounds=4, tries=5):
    """Monotone rip-up: route an open connection by ripping other nets only if every ripped net can be put back."""
    board = pcbnew.LoadBoard(PCB)
    nm = {str(k): v for k, v in board.GetNetsByName().items()}
    log = lambda *s: print(*s, flush=True)
    for rnd in range(rounds):
        pcbnew.SaveBoard(PCB, board)
        rn, _ = ratsnest()
        rn = [r for r in rn if r[1] not in PLANES]
        log('finish round %d: %d open' % (rnd + 1, len(rn)))
        if not rn:
            break
        router = Router(board, nm)
        reserve_mcu_escapes(board, router, {r[1] for r in rn})
        progress = 0
        touched = set()
        for L, net, a, b in rn:
            if net in touched:
                continue          # its copper changed this round; pick it up next round
            if a[2] is None and b[2] is not None:
                a, b = b, a
            norip = set()
            done = False
            for t in range(tries):
                if not router.connect(net, a, b, rip=True, norip=norip, max_nodes=3000000, hweight=2.0, soft_cost=20.0, **params(net, L)):
                    break
                created, ripped_items, ripped = list(router.created), list(router.ripped_items), list(router.ripped)
                failed = None
                for rnet in ripped:
                    ok, made = reroute_net(router, rnet)
                    created += made
                    if not ok:
                        failed = rnet
                        break
                if failed is None:
                    done = True
                    touched.update(ripped)
                    log('   %-24s routed (re-laid %s)' % (net, ripped))
                    break
                router.undo(created, ripped_items)
                norip.add(failed)
            if done:
                progress += 1
            else:
                log('   %-24s still open (cannot displace %s)' % (net, sorted(norip)))
        if not progress:
            break
    pcbnew.SaveBoard(PCB, board)
    rn, _ = ratsnest()
    rn = [r for r in rn if r[1] not in PLANES]
    log('remaining open:', len(rn), [(r[1], round(r[0], 1)) for r in rn])


class Trans:
    def __init__(self):
        self.created, self.ripped = [], []


def place_conn(router, net, a, b, depth, forbidden, trans):
    """Route one connection.  With depth > 0 it may displace other nets, each of which must then be re-laid
    (itself allowed to displace at depth - 1).  Returns (ok, net that could not be re-laid)."""
    L = math.hypot(a[0] - b[0], a[1] - b[1])
    if a[2] is None and b[2] is not None:
        a, b = b, a
    if depth > 0:
        ok = router.connect(net, a, b, rip=True, norip=forbidden, max_nodes=3000000, hweight=2.0, soft_cost=20.0, **params(net, L))
    else:
        ok = router.connect(net, a, b, max_nodes=1500000, hweight=1.6, **params(net, L))
    if not ok:
        return False, None
    trans.created += router.created; trans.ripped += router.ripped_items
    ripped = list(router.ripped)
    forb = set(forbidden) | {net} | set(ripped)
    for r in ripped:
        if not relay(router, r, depth - 1, forb, trans):
            return False, r
    return True, None


def relay(router, net, depth, forbidden, trans):
    pads = router.net_pads(net)
    if len(pads) < 2:
        return True
    done = [pads[0]]; rest = pads[1:]
    while rest:
        k, j = min(((math.hypot(p[0] - q[0], p[1] - q[1]), (pi, qi)) for pi, p in enumerate(rest) for qi, q in enumerate(done)))[1]
        ok, _ = place_conn(router, net, rest[k], done[j], depth, forbidden, trans)
        if not ok:
            return False
        done.append(rest.pop(k))
    return True


def finish2(rounds=4, tries=6, depth=2):
    """Like finish(), but a displaced net may itself displace others (to the given depth); all-or-nothing per connection."""
    board = pcbnew.LoadBoard(PCB)
    nm = {str(k): v for k, v in board.GetNetsByName().items()}
    log = lambda *s: print(*s, flush=True)
    for rnd in range(rounds):
        pcbnew.SaveBoard(PCB, board)
        rn, _ = ratsnest()
        rn = [r for r in rn if r[1] not in PLANES]
        log('deep finish round %d: %d open' % (rnd + 1, len(rn)))
        if not rn:
            break
        router = Router(board, nm)
        reserve_mcu_escapes(board, router, {r[1] for r in rn})
        progress = 0
        touched = set()
        for L, net, a, b in rn:
            if net in touched:
                continue
            norip = set()
            done = False
            for t in range(tries):
                tr = Trans()
                ok, culprit = place_conn(router, net, a, b, depth, norip, tr)
                if ok:
                    done = True
                    nets = sorted({it[1] for it in tr.ripped})
                    touched.update(nets)
                    log('   %-24s routed (re-laid %s)' % (net, nets))
                    break
                router.undo(tr.created, tr.ripped)
                if culprit is None:
                    break
                norip.add(culprit)
            if done:
                progress += 1
            else:
                log('   %-24s still open (cannot displace %s)' % (net, sorted(norip)))
        if not progress:
            break
    pcbnew.SaveBoard(PCB, board)
    rn, _ = ratsnest()
    rn = [r for r in rn if r[1] not in PLANES]
    log('remaining open:', len(rn), [(r[1], round(r[0], 1)) for r in rn])


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == 'finish':
        finish(rounds=10)
    elif len(sys.argv) > 1 and sys.argv[1] == 'deep':
        finish2()
    else:
        main(rip_iters=0)
        finish(rounds=10)
        finish2()
