"""Post-routing finish: ground pours on the outer layers, stitching vias, silkscreen, zone fill.

Run after autoroute.py.  Idempotent: everything it adds is tagged (zone names / a text marker) and removed first.
"""
import json
import math
import sys
import numpy as np
import pcbnew
from pcbnew import FromMM, ToMM, VECTOR2I
from myroute import Router, NX, NY, X0, Y0, W, H, G, cell, xy

PCB = '/home/claude/proj/rp2350-pi-console/rp2350-pi-console.kicad_pcb'
TAG = 'fin:'
STITCH = '/home/claude/proj/gen/stitch.json'


def P(x, y):
    return VECTOR2I(FromMM(x), FromMM(y))


GRAVE = []          # removed items stay referenced (freeing them through SWIG corrupts its type table)


def clean(board):
    zones = [z for z in board.Zones() if z.GetZoneName().startswith(TAG)]
    draws = [d for d in board.GetDrawings() if d.GetLayer() in (pcbnew.F_SilkS, pcbnew.B_SilkS) and d.GetClass() in ('PCB_TEXT', 'PCB_SHAPE')]
    try:
        old = {tuple(p) for p in json.load(open(STITCH))}
    except Exception:
        old = set()
    vias = [t for t in board.GetTracks() if t.GetClass() == 'PCB_VIA' and t.GetNetname() == 'GND' and
            (t.GetDrill() == FromMM(0.301) or (round(ToMM(t.GetPosition().x), 3), round(ToMM(t.GetPosition().y), 3)) in old)]
    for it in zones + draws + vias:          # stitching vias are remembered by position in stitch.json
        board.Remove(it); GRAVE.append(it)


def pours(board, gnd):
    for layer, nm in ((pcbnew.F_Cu, 'top'), (pcbnew.B_Cu, 'bottom')):
        z = pcbnew.ZONE(board)
        z.SetLayer(layer); z.SetNet(gnd); z.SetAssignedPriority(0); z.SetZoneName(TAG + 'GND pour ' + nm)
        z.SetLocalClearance(FromMM(0.2)); z.SetMinThickness(FromMM(0.2))
        z.SetPadConnection(pcbnew.ZONE_CONNECTION_THERMAL)
        z.SetThermalReliefGap(FromMM(0.2)); z.SetThermalReliefSpokeWidth(FromMM(0.3))
        z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
        o = z.Outline(); o.NewOutline()
        for (x, y) in ((X0, Y0), (X0 + W, Y0), (X0 + W, Y0 + H), (X0, Y0 + H)):
            o.Append(FromMM(x), FromMM(y))
        board.Add(z)


def stitch(board, nm, pitch=4.0):
    """GND vias on a coarse grid wherever both outer layers are free, tying the pours to the ground plane."""
    r = Router(board, nm, edge=1.0)
    blk, vb, own, soft, vsoft = r.masks('GND', 0.25, 0.2, 0.25)
    n = 0
    placed = []
    y = Y0 + 2.0
    row = 0
    while y < Y0 + H - 1.5:
        x = X0 + 2.0 + (pitch / 2 if row % 2 else 0)
        while x < X0 + W - 1.5:
            i, j = cell(x, y)
            if not vb[i, j] and not any(b_[i, j] for b_ in blk):
                v = pcbnew.PCB_VIA(board)
                v.SetPosition(P(*xy(i, j))); v.SetWidth(pcbnew.F_Cu, FromMM(0.5)); v.SetDrill(FromMM(0.3))
                v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu); v.SetNet(nm['GND'])
                board.Add(v); n += 1; placed.append([round(xy(i, j)[0], 3), round(xy(i, j)[1], 3)])
            x += pitch
        y += pitch * 0.866
        row += 1
    json.dump(placed, open(STITCH, 'w'))
    return n


def text(board, s, x, y, size=0.8, rot=0, just='c', thick=None):
    t = pcbnew.PCB_TEXT(board)
    t.SetText(s); t.SetLayer(pcbnew.F_SilkS); t.SetPosition(P(x, y))
    t.SetTextSize(VECTOR2I(FromMM(size), FromMM(size))); t.SetTextThickness(FromMM(thick or max(0.15, size * 0.15)))
    t.SetHorizJustify({'l': pcbnew.GR_TEXT_H_ALIGN_LEFT, 'c': pcbnew.GR_TEXT_H_ALIGN_CENTER, 'r': pcbnew.GR_TEXT_H_ALIGN_RIGHT}[just])
    t.SetVertJustify(pcbnew.GR_TEXT_V_ALIGN_CENTER)
    if rot:
        t.SetTextAngleDegrees(rot)
    board.Add(t)
    return t


def silk(board, labels, dots=(), bottom=()):
    # reference designators are hidden on silk (they remain on F.Fab for the assembly drawing); functional labels instead
    for fp in board.GetFootprints():
        fp.Reference().SetVisible(False)
        fp.Value().SetVisible(False)
    for (s, x, y, size, rot, just) in labels:
        text(board, s, x, y, size, rot, just)
    for (x, y, r) in dots:
        c = pcbnew.PCB_SHAPE(board); c.SetShape(pcbnew.SHAPE_T_CIRCLE); c.SetLayer(pcbnew.F_SilkS)
        c.SetCenter(P(x, y)); c.SetEnd(P(x + r, y)); c.SetWidth(FromMM(0.1)); c.SetFilled(True)
        board.Add(c)
    for (s, x, y, size) in bottom:
        t = text(board, s, x, y, size)
        t.SetLayer(pcbnew.B_SilkS); t.SetMirrored(True)


def fill(board):
    f = pcbnew.ZONE_FILLER(board)
    f.Fill(board.Zones())


def main(labels, dots=(), bottom=()):
    board = pcbnew.LoadBoard(PCB)
    nm = {str(k): v for k, v in board.GetNetsByName().items()}
    clean(board)
    n = stitch(board, nm)
    pours(board, nm['GND'])
    silk(board, labels, dots, bottom)
    fill(board)
    pcbnew.SaveBoard(PCB, board)
    print('finalize: %d stitching vias, %d silk labels' % (n, len(labels)))


if __name__ == '__main__':
    import silk_labels
    main(silk_labels.LABELS, silk_labels.DOTS, silk_labels.BOTTOM)
