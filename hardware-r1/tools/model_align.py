"""Line up each locally-imported 3D model with its footprint outline (courtyard).

The EasyEDA -> KiCad import leaves several connector models displaced in X/Y.  Measure each model as exported,
compare with the courtyard centre and shift the model offset.  Z is left alone.  Purely cosmetic: pads are untouched.
"""
import math, re, struct, subprocess, sys, json
import pcbnew
from pcbnew import ToMM

PCB = '/home/claude/proj/rp2350-pi-console/rp2350-pi-console.kicad_pcb'
LOCAL = '/home/claude/proj/rp2350-pi-console/local.pretty/'
GRAVE = []


def stl_bbox(ref):
    out = '/tmp/stl/_%s.stl' % ref
    subprocess.run(['kicad-cli', 'pcb', 'export', 'stl', '--no-board-body', '--component-filter', ref, '-f', '-o', out, PCB],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        d = open(out, 'rb').read()
    except FileNotFoundError:
        return None
    if d[:5] == b'solid' and b'facet' in d[:400]:
        pts = [tuple(map(float, m)) for m in re.findall(rb'vertex\s+(\S+)\s+(\S+)\s+(\S+)', d)]
    else:
        n = struct.unpack('<I', d[80:84])[0]; pts = []
        for i in range(n):
            o = 84 + i * 50 + 12
            for k in range(3): pts.append(struct.unpack('<3f', d[o + k * 12:o + k * 12 + 12]))
    xs, ys, zs = zip(*pts)
    return (min(xs), max(xs), -max(ys), -min(ys))        # board coordinates (y down)


def main(apply=True):
    board = pcbnew.LoadBoard(PCB)
    done = {}
    report = []
    for fp in sorted(board.GetFootprints(), key=lambda f: f.GetReference()):
        ms = list(fp.Models())
        if not ms or 'local.3dshapes' not in ms[0].m_Filename:
            continue
        ref = fp.GetReference()
        name = fp.GetFPID().GetUniStringLibItemName()
        bb = stl_bbox(ref)
        if bb is None:
            continue
        cb = fp.GetCourtyard(pcbnew.F_CrtYd).BBox()
        cx, cy = ToMM(cb.GetLeft() + cb.GetRight()) / 2, ToMM(cb.GetTop() + cb.GetBottom()) / 2
        mx, my = (bb[0] + bb[1]) / 2, (bb[2] + bb[3]) / 2
        dx, dy = cx - mx, cy - my
        th = math.radians(fp.GetOrientationDegrees())
        ox = dx * math.cos(th) - dy * math.sin(th)
        oy = -dx * math.sin(th) - dy * math.cos(th)
        report.append((ref, name, round(dx, 2), round(dy, 2)))
        if math.hypot(dx, dy) < 0.25:
            continue
        m0 = ms[0]
        new = pcbnew.FP_3DMODEL()
        new.m_Filename = m0.m_Filename
        new.m_Offset.x = m0.m_Offset.x + ox; new.m_Offset.y = m0.m_Offset.y + oy; new.m_Offset.z = m0.m_Offset.z
        new.m_Rotation.x, new.m_Rotation.y, new.m_Rotation.z = m0.m_Rotation.x, m0.m_Rotation.y, m0.m_Rotation.z
        new.m_Scale.x, new.m_Scale.y, new.m_Scale.z = m0.m_Scale.x, m0.m_Scale.y, m0.m_Scale.z
        fp.Models().clear(); fp.Models().push_back(new)
        done[name] = (new.m_Offset.x, new.m_Offset.y, new.m_Offset.z)
    for r in report:
        print('%-5s %-46s model is off by dx=%6.2f dy=%6.2f' % r)
    if apply and done:
        pcbnew.SaveBoard(PCB, board)
        for name, (x, y, z) in done.items():
            f = LOCAL + name + '.kicad_mod'
            try:
                s = open(f).read()
            except FileNotFoundError:
                continue
            s2, n = re.subn(r'\(offset\s*\(xyz\s+[-\d.]+\s+[-\d.]+\s+[-\d.]+\)\)', '(offset (xyz %.3f %.3f %.3f))' % (x, y, z), s)
            if n == 1:
                open(f, 'w').write(s2)
        print('updated', sorted(done))


if __name__ == '__main__':
    main()
