"""Remove dead copper left by routing: vias that connect nothing and track tails that lead nowhere."""
import json, math, re, subprocess
import pcbnew
from pcbnew import FromMM, ToMM, VECTOR2I

PCB = '/home/claude/proj/rp2350-pi-console/rp2350-pi-console.kicad_pcb'
GRAVE = []      # removed items are kept referenced: letting SWIG free them corrupts its type table


def drc():
    subprocess.run(['kicad-cli', 'pcb', 'drc', '--format', 'json', '--severity-all', '--refill-zones', '--units', 'mm',
                    '-o', '/tmp/drc_cl.json', PCB], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return json.load(open('/tmp/drc_cl.json'))


def pt(v):
    return (ToMM(v.x), ToMM(v.y))


def dist_ps(p, a, b):
    vx, vy = b[0] - a[0], b[1] - a[1]
    L2 = vx * vx + vy * vy
    if L2 < 1e-12:
        return math.hypot(p[0] - a[0], p[1] - a[1]), 0.0
    t = max(0.0, min(1.0, ((p[0] - a[0]) * vx + (p[1] - a[1]) * vy) / L2))
    return math.hypot(p[0] - (a[0] + t * vx), p[1] - (a[1] + t * vy)), t


def main():
    for it in range(8):
        d = drc()
        vd = [v for v in d['violations'] if v['type'] == 'via_dangling']
        td = [v for v in d['violations'] if v['type'] == 'track_dangling']
        if not vd and not td:
            print('cleanup: nothing dangling'); return
        board = pcbnew.LoadBoard(PCB)
        tracks = list(board.GetTracks())
        n_v = n_t = n_trim = 0
        for v in vd:
            p = (v['items'][0]['pos']['x'], v['items'][0]['pos']['y'])
            for t in tracks:
                if t.GetClass() == 'PCB_VIA' and math.hypot(pt(t.GetPosition())[0] - p[0], pt(t.GetPosition())[1] - p[1]) < 0.01:
                    board.Remove(t); GRAVE.append(t); n_v += 1
                    break
        tracks = [t for t in board.GetTracks()]
        for v in td:
            p = (v['items'][0]['pos']['x'], v['items'][0]['pos']['y'])
            seg = None
            m = re.search(r'length ([\d.]+) mm', v['items'][0]['description'])
            want = float(m.group(1)) if m else None
            for t in tracks:
                if t.GetClass() == 'PCB_VIA':
                    continue
                a, b = pt(t.GetStart()), pt(t.GetEnd())
                if min(math.hypot(a[0] - p[0], a[1] - p[1]), math.hypot(b[0] - p[0], b[1] - p[1])) < 0.01 and \
                        v['items'][0]['description'].find('[%s]' % t.GetNetname()) >= 0 and \
                        (want is None or abs(math.hypot(a[0] - b[0], a[1] - b[1]) - want) < 0.006):
                    seg = t
                    break
            if seg is None:
                continue
            a, b = pt(seg.GetStart()), pt(seg.GetEnd())
            net, lay, hw = seg.GetNetname(), seg.GetLayer(), ToMM(seg.GetWidth()) / 2
            # every point where same-net copper touches this segment, as parameter t along a->b
            ts = []
            for o in tracks:
                if o is seg or o.GetNetname() != net:
                    continue
                if o.GetClass() == 'PCB_VIA':
                    dd, t_ = dist_ps(pt(o.GetPosition()), a, b)
                    if dd < hw + 0.02: ts.append(t_)
                elif o.GetLayer() == lay:
                    for q in (pt(o.GetStart()), pt(o.GetEnd())):
                        dd, t_ = dist_ps(q, a, b)
                        if dd < hw + 0.02: ts.append(t_)
            for fp in board.GetFootprints():
                for pad in fp.Pads():
                    if pad.GetNetname() == net and pad.IsOnLayer(lay):
                        bb = pad.GetBoundingBox()
                        for t_ in (0.0, 1.0):
                            q = (a[0] + t_ * (b[0] - a[0]), a[1] + t_ * (b[1] - a[1]))
                            if ToMM(bb.GetLeft()) - 0.01 <= q[0] <= ToMM(bb.GetRight()) + 0.01 and ToMM(bb.GetTop()) - 0.01 <= q[1] <= ToMM(bb.GetBottom()) + 0.01:
                                ts.append(t_)
            if len(ts) < 2 or max(ts) - min(ts) < 1e-3:
                board.Remove(seg); GRAVE.append(seg); n_t += 1
                tracks = [t for t in tracks if t is not seg]
            else:
                t0, t1 = min(ts), max(ts)
                na = (a[0] + t0 * (b[0] - a[0]), a[1] + t0 * (b[1] - a[1])); nb = (a[0] + t1 * (b[0] - a[0]), a[1] + t1 * (b[1] - a[1]))
                seg.SetStart(VECTOR2I(FromMM(na[0]), FromMM(na[1]))); seg.SetEnd(VECTOR2I(FromMM(nb[0]), FromMM(nb[1])))
                n_trim += 1
        pcbnew.SaveBoard(PCB, board)
        print('cleanup pass %d: removed %d vias, %d tracks, trimmed %d' % (it + 1, n_v, n_t, n_trim))


if __name__ == '__main__':
    main()
