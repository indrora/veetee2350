#!/usr/bin/python3
"""Build the rp2350-pi-console PCB from the schematic netlist: footprints, nets, placement, outline, planes."""
import sys, os, math, json
sys.path.insert(0, '/home/claude/proj/gen')
import pcbnew
from pcbnew import FromMM, ToMM, VECTOR2I
from verify_net import load_net

PROJ = '/home/claude/proj/rp2350-pi-console'
NAME = 'rp2350-pi-console'
KFP = '/usr/share/kicad/footprints/'
X0, Y0, W, H = 100.0, 100.0, 85.0, 56.0
CX, CY = 138.0, 127.0


def P(x, y):
    return VECTOR2I(FromMM(x), FromMM(y))


# ---------------------------------------------------------------- placement table  ref: (x, y, rot)
PL = {
    # mechanical / connectors
    'H1': (103.5, 103.5, 0), 'H2': (161.5, 103.5, 0), 'H3': (103.5, 152.5, 0), 'H4': (161.5, 152.5, 0),
    'J1': (111.2, 151.51, 0),            # USB-C, bottom edge (Pi power position)
    'J3': (132.0, 150.2, 0),             # HDMI, bottom edge
    'J5': (175.7, 145.75, 90),           # RJ45, right edge (Pi Ethernet position)
    'J2': (175.93, 127.5, 90),           # USB-A host, right edge (lower Pi USB position)
    'J9': (179.11, 109.6, 90),           # PS/2 mini-DIN, right edge (upper Pi USB position)
    'J4': (109.57, 128.0, 270),          # microSD, left edge
    'J6': (146.6, 152.3, 0), 'J7': (153.4, 152.3, 0),
    'J8': (156.6, 102.4, 270),
    'SW1': (111.5, 104.3, 0), 'SW2': (120.0, 104.3, 0), 'SW3': (128.5, 104.3, 0),
    # LEDs along the top edge
    'D1': (133.5, 102.7, 90), 'D2': (136.0, 102.7, 90), 'D6': (138.5, 102.7, 90), 'D8': (141.0, 102.7, 90),
    'R9': (133.5, 105.5, 90), 'R10': (136.0, 105.5, 90), 'R54': (138.5, 105.5, 90), 'R56': (141.0, 105.5, 90),
    # MCU
    'U4': (CX, CY, 90),
    'Y1': (151.4, 127.65, 90), 'R17': (148.6, 126.95, 180), 'C31': (154.2, 128.75, 0), 'C32': (150.55, 124.5, 90),
    # decoupling around U4
    'C10': (137.0, 116.6, 0),
    'C11': (133.6, 133.6, 0), 'C25': (136.35, 134.3, 270),
    'C18': (131.3, 132.0, 180),
    'C20': (131.3, 133.1, 180), 'C19': (129.35, 133.4, 180),
    'C17': (134.4, 119.3, 90), 'C21': (134.4, 117.4, 270),
    'C16': (138.55, 118.8, 90), 'C27': (137.45, 118.8, 90),
    'C15': (143.4, 120.2, 90), 'C26': (146.5, 126.4, 0), 'C28': (145.3, 120.4, 0),
    'C13': (146.6, 129.9, 0), 'C14': (146.6, 131.0, 0), 'C12': (144.9, 133.3, 90),
    # QSPI memories
    'U5': (123.0, 134.3, 90), 'U6': (120.2, 143.2, 90),
    'C29': (119.3, 131.6, 90), 'R14': (127.4, 131.0, 0), 'R15': (127.4, 132.2, 0),
    'C30': (116.6, 141.6, 90), 'R16': (116.6, 144.6, 90),
    'R12': (127.6, 126.0, 0), 'R13': (127.6, 127.2, 0),
    # HDMI / PERIPH_5V
    'U7': (126.9, 140.6, 0), 'C33': (124.2, 139.45, 180), 'C34': (124.2, 141.75, 180), 'R26': (129.4, 141.75, 0),
    'R27': (130.7, 143.6, 270), 'R28': (129.0, 143.2, 270), 'R29': (127.0, 144.0, 270), 'R30': (126.0, 144.0, 270),
    # USB-C / power entry
    'U1': (111.2, 145.4, 90), 'R1': (114.7, 147.1, 90), 'R2': (107.7, 147.1, 90), 'C1': (105.6, 146.6, 90),
    'Q1': (104.4, 141.2, 270), 'C5': (101.6, 141.6, 90), 'R6': (101.6, 139.0, 90), 'R5': (103.4, 138.6, 0),
    'C6': (107.6, 140.6, 90),
    # soft power controller
    'U2': (108.6, 110.2, 0), 'C2': (106.0, 111.08, 180), 'C3': (109.95, 113.0, 270), 'C4': (108.3, 112.7, 270),
    'R3': (131.6, 119.4, 0), 'R4': (131.6, 118.2, 0),
    # buck
    'U3': (115.6, 112.4, 180), 'C7': (112.4, 113.2, 90), 'L2': (120.4, 112.2, 0), 'C8': (124.6, 111.6, 90),
    'C9': (126.9, 111.6, 90), 'R7': (118.6, 115.6, 180), 'R8': (116.2, 115.6, 180),
    # SD
    'R38': (117.6, 130.24, 180), 'R39': (117.6, 129.14, 180), 'R35': (117.6, 128.04, 180), 'C38': (117.6, 126.94, 0),
    'R36': (117.6, 123.64, 180), 'R37': (117.6, 122.54, 180), 'C37': (120.4, 125.3, 90),
    # USB host
    'U9': (169.6, 127.0, 0), 'R43': (165.4, 125.6, 0), 'R45': (165.4, 124.4, 0), 'R42': (167.2, 129.6, 90), 'R44': (165.9, 129.6, 90),
    'U8': (160.4, 131.2, 180), 'C39': (168.2, 133.2, 0), 'C40': (168.2, 135.3, 0), 'C41': (157.6, 131.8, 90),
    'R40': (163.3, 133.6, 90), 'R41': (157.6, 129.0, 0),
    # RS-232
    'U10': (165.4, 144.6, 0), 'C42': (160.95, 142.75, 270), 'C43': (160.95, 144.85, 270), 'C44': (163.0, 140.4, 0),
    'C45': (160.4, 147.1, 270), 'C46': (168.6, 140.4, 0), 'JP1': (165.9, 150.3, 90),
    # UART0 LED stretcher (U11) near the RJ45
    'U11': (153.4, 141.2, 90), 'C51': (148.2, 139.6, 90),
    'D3': (150.2, 136.4, 0), 'R46': (153.2, 136.4, 0), 'C47': (155.6, 136.4, 0),
    'D4': (150.6, 146.2, 0), 'R48': (153.6, 146.2, 0), 'C48': (156.0, 146.2, 0),
    'R47': (159.05, 137.2, 0), 'R49': (159.05, 138.4, 0),
    # UART1 LED stretcher (U12), series resistors at J6
    'U12': (152.6, 113.4, 90), 'C52': (147.4, 111.8, 90),
    'D5': (149.6, 108.6, 0), 'R53': (152.6, 108.6, 0), 'C49': (155.0, 108.6, 0),
    'D7': (149.6, 118.2, 0), 'R55': (152.6, 118.2, 0), 'C50': (155.0, 118.2, 0),
    'R50': (144.9, 148.6, 90), 'R51': (147.4, 148.6, 90), 'R52': (143.5, 147.0, 0),
    # PS/2
    'R31': (171.6, 106.6, 90), 'R33': (170.4, 106.6, 90), 'R32': (171.6, 110.2, 90), 'R34': (170.4, 110.2, 90),
    'C35': (168.2, 112.6, 90), 'C36': (170.9, 113.6, 0),
}

NETCLASS_POWER = ['VBUS', '+5V', '*VBUS_HOST', '*PERIPH_5V', '*BUCK_SW']


def write_project():
    pro = {
        "board": {"3dviewports": [], "design_settings": {
            "defaults": {}, "diff_pair_dimensions": [{"gap": 0.0, "via_gap": 0.0, "width": 0.0}, {"gap": 0.15, "via_gap": 0.25, "width": 0.15}],
            "drc_exclusions": [],
            "rules": {"min_clearance": 0.1, "min_connection": 0.0, "min_copper_edge_clearance": 0.3, "min_hole_clearance": 0.2,
                      "min_hole_to_hole": 0.25, "min_microvia_diameter": 0.2, "min_microvia_drill": 0.1, "min_resolved_spokes": 1,
                      "min_silk_clearance": 0.0, "min_text_height": 0.6, "min_text_thickness": 0.08,
                      "min_through_hole_diameter": 0.2, "min_track_width": 0.1, "min_via_annular_width": 0.075,
                      "min_via_diameter": 0.45, "solder_mask_to_copper_clearance": 0.0, "use_height_for_length_calcs": True},
            "track_widths": [0.0, 0.15, 0.2, 0.3, 0.4, 0.6],
            "via_dimensions": [{"diameter": 0.0, "drill": 0.0}, {"diameter": 0.5, "drill": 0.3}, {"diameter": 0.6, "drill": 0.3}],
            "zones_allow_external_fillets": False},
            "ipc2581": {}, "layer_pairs": [], "layer_presets": [], "viewports": []},
        "boards": [], "cvpcb": {"equivalence_files": []},
        "libraries": {"pinned_footprint_libs": ["local"], "pinned_symbol_libs": ["local"]},
        "meta": {"filename": NAME + ".kicad_pro", "version": 3},
        "net_settings": {
            "classes": [
                {"bus_width": 12, "clearance": 0.125, "diff_pair_gap": 0.15, "diff_pair_via_gap": 0.25, "diff_pair_width": 0.15,
                 "line_style": 0, "microvia_diameter": 0.3, "microvia_drill": 0.1, "name": "Default",
                 "pcb_color": "rgba(0, 0, 0, 0.000)", "priority": 2147483647, "schematic_color": "rgba(0, 0, 0, 0.000)",
                 "track_width": 0.15, "via_diameter": 0.5, "via_drill": 0.3, "wire_width": 6},
                {"bus_width": 12, "clearance": 0.15, "diff_pair_gap": 0.15, "diff_pair_via_gap": 0.25, "diff_pair_width": 0.15,
                 "line_style": 0, "microvia_diameter": 0.3, "microvia_drill": 0.1, "name": "Power",
                 "pcb_color": "rgba(0, 0, 0, 0.000)", "priority": 0, "schematic_color": "rgba(0, 0, 0, 0.000)",
                 "track_width": 0.4, "via_diameter": 0.6, "via_drill": 0.3, "wire_width": 6}],
            "meta": {"version": 4}, "net_colors": None, "netclass_assignments": None,
            "netclass_patterns": [{"netclass": "Power", "pattern": n} for n in NETCLASS_POWER]},
        "pcbnew": {"last_paths": {}, "page_layout_descr_file": ""},
        "schematic": {"legacy_lib_dir": "", "legacy_lib_list": []},
        "sheets": [], "text_variables": {}}
    json.dump(pro, open(PROJ + '/' + NAME + '.kicad_pro', 'w'), indent=2)


def main():
    write_project()
    comps, nets = load_net('/tmp/design.net')
    board = pcbnew.CreateEmptyBoard()
    board.SetCopperLayerCount(4)
    board.SetLayerName(pcbnew.In1_Cu, 'GND.Cu')
    board.SetLayerName(pcbnew.In2_Cu, 'PWR.Cu')
    board.SetLayerType(pcbnew.In1_Cu, pcbnew.LT_POWER); board.SetLayerType(pcbnew.In2_Cu, pcbnew.LT_POWER)
    ds = board.GetDesignSettings()
    ds.SetBoardThickness(FromMM(1.6))
    ds.m_MinClearance = FromMM(0.1)
    ds.m_TrackMinWidth = FromMM(0.1)
    ds.m_ViasMinSize = FromMM(0.45)
    ds.m_MinThroughDrill = FromMM(0.2)
    ds.m_CopperEdgeClearance = FromMM(0.3)
    ds.m_HoleClearance = FromMM(0.2)
    ds.m_HoleToHoleMin = FromMM(0.25)
    ds.m_ViasMinAnnularWidth = FromMM(0.075)
    # nets
    netmap = {}
    for name in sorted(nets):
        short = name
        ni = pcbnew.NETINFO_ITEM(board, short)
        board.Add(ni)
        netmap[name] = ni
    pinnet = {}
    for name, nodes in nets.items():
        for r, p, f, t in nodes:
            pinnet[(r, p)] = name
    # footprints
    missing = []
    for ref, c in sorted(comps.items()):
        lib, fpname = c['footprint'].split(':')
        path = PROJ + '/local.pretty' if lib == 'local' else KFP + lib + '.pretty'
        if ref == 'U4':
            fpname_load = fpname
        else:
            fpname_load = fpname
        fp = pcbnew.FootprintLoad(path, fpname_load)
        if fp is None:
            raise SystemExit('cannot load %s' % c['footprint'])
        if ref == 'U4':
            # stock KiCad footprint, but the JLC/EasyEDA body model kept in the project (stock lib model is not shipped everywhere)
            fp.Models().clear()
            m3 = pcbnew.FP_3DMODEL()
            m3.m_Filename = '${KIPRJMOD}/local.3dshapes/QFN-80_L10.0-W10.0-P0.40-TL-EP3.4.step'
            fp.Models().push_back(m3)
        fp.SetReference(ref)
        fp.SetValue(c['value'])
        fid = pcbnew.LIB_ID(lib, fpname)
        fp.SetFPID(fid)
        sp = c['sheetpath'].rstrip('/')
        fp.SetPath(pcbnew.KIID_PATH(sp + '/' + c['tstamps'][0]))
        fp.SetSheetname(c['sheetname'])
        for k in ('Datasheet', 'Description'):       # keep schematic parity clean
            v = c['fields'].get(k)
            if v:
                fp.SetField(k, v)
                fld = fp.GetField(k)
                if fld: fld.SetVisible(False)
        for k in ('LCSC', 'MPN'):
            v = c['fields'].get(k) or c['props'].get(k)
            if v:
                fp.SetField(k, v)
                fld = fp.GetField(k)
                if fld: fld.SetVisible(False)
        if ref.startswith('H') or ref in ('JP1',):
            fp.SetAttributes(fp.GetAttributes() | pcbnew.FP_EXCLUDE_FROM_BOM | pcbnew.FP_EXCLUDE_FROM_POS_FILES)
        if ref == 'J8':
            fp.SetAttributes(fp.GetAttributes() | pcbnew.FP_EXCLUDE_FROM_BOM | pcbnew.FP_EXCLUDE_FROM_POS_FILES | pcbnew.FP_DNP)
        board.Add(fp)
        if ref in PL:
            x, y, rot = PL[ref]
        else:
            missing.append(ref)
            x, y, rot = 195 + 4 * (len(missing) % 8), 100 + 4 * (len(missing) // 8), 0
        fp.SetPosition(P(x, y))
        fp.SetOrientationDegrees(rot)
        for pad in fp.Pads():
            n = pinnet.get((ref, pad.GetNumber()))
            if n:
                pad.SetNet(netmap[n])
        # value text off the silk; reference small
        fp.Value().SetVisible(False)
    # ---- parts placed relative to U4 pins
    u4 = board.FindFootprintByReference('U4')
    upad = {}
    for pad in u4.Pads():
        if pad.GetNumber() != '81':
            upad[pad.GetNumber()] = (ToMM(pad.GetPosition().x), ToMM(pad.GetPosition().y))
    lx, ly = upad['63']
    rel = {'C22': (lx - 1.16, ly, 90), 'C24': (lx - 2.10, ly, 90), 'L1': (lx - 3.75, ly, 270),
           'C23': (lx - 1.60, ly - 2.2, 0), 'R11': (lx - 3.45, ly - 2.2, 0)}
    # HSTX series resistors: two staggered rows (N lanes near, P lanes far) so they sit at 0.7 mm lane pitch without courtyard clashes
    hx = {'R25': (137.4, 135.5), 'R24': (138.1, 137.5), 'R23': (138.8, 135.5), 'R22': (139.5, 137.5),
          'R21': (140.2, 135.5), 'R20': (140.9, 137.5), 'R19': (141.6, 135.5), 'R18': (142.3, 137.5)}
    for k, v in hx.items():
        rel[k] = (v[0], v[1], 270)
    for ref, (x, y, rot) in rel.items():
        fp = board.FindFootprintByReference(ref)
        fp.SetPosition(P(x, y)); fp.SetOrientationDegrees(rot)
        missing.remove(ref)
    json.dump({'u4': upad}, open('/tmp/u4pads.json', 'w'))
    print('unplaced:', missing)
    # outline: rounded rectangle r=3
    r = 3.0
    def line(x1, y1, x2, y2):
        s = pcbnew.PCB_SHAPE(board); s.SetShape(pcbnew.SHAPE_T_SEGMENT); s.SetLayer(pcbnew.Edge_Cuts)
        s.SetStart(P(x1, y1)); s.SetEnd(P(x2, y2)); s.SetWidth(FromMM(0.1)); board.Add(s)
    def arc(cx, cy, a0):
        s = pcbnew.PCB_SHAPE(board); s.SetShape(pcbnew.SHAPE_T_ARC); s.SetLayer(pcbnew.Edge_Cuts)
        s.SetCenter(P(cx, cy))
        s.SetStart(P(cx + r * math.cos(math.radians(a0)), cy + r * math.sin(math.radians(a0))))
        s.SetArcAngleAndEnd(pcbnew.EDA_ANGLE(90, pcbnew.DEGREES_T), True)
        s.SetWidth(FromMM(0.1)); board.Add(s)
    x1, y1, x2, y2 = X0, Y0, X0 + W, Y0 + H
    line(x1 + r, y1, x2 - r, y1); line(x2, y1 + r, x2, y2 - r); line(x2 - r, y2, x1 + r, y2); line(x1, y2 - r, x1, y1 + r)
    arc(x1 + r, y1 + r, 180); arc(x2 - r, y1 + r, 270); arc(x2 - r, y2 - r, 0); arc(x1 + r, y2 - r, 90)
    # ---- net classes
    ns = ds.m_NetSettings
    d = ns.GetDefaultNetclass()
    d.SetClearance(FromMM(0.125)); d.SetTrackWidth(FromMM(0.15)); d.SetViaDiameter(FromMM(0.5)); d.SetViaDrill(FromMM(0.3))
    d.SetDiffPairWidth(FromMM(0.15)); d.SetDiffPairGap(FromMM(0.15))
    pw = pcbnew.NETCLASS('Power')
    pw.SetClearance(FromMM(0.15)); pw.SetTrackWidth(FromMM(0.4)); pw.SetViaDiameter(FromMM(0.6)); pw.SetViaDrill(FromMM(0.3))
    ns.SetNetclass('Power', pw)
    for n in NETCLASS_POWER:
        ns.SetNetclassPatternAssignment(n, 'Power')
    # ---- inner planes
    def zone(net, layer, prio=0, pts=None, name=''):
        z = pcbnew.ZONE(board)
        z.SetLayer(layer); z.SetNet(netmap[net]); z.SetAssignedPriority(prio)
        z.SetLocalClearance(FromMM(0.2)); z.SetMinThickness(FromMM(0.2))
        z.SetPadConnection(pcbnew.ZONE_CONNECTION_THERMAL)
        z.SetThermalReliefGap(FromMM(0.25)); z.SetThermalReliefSpokeWidth(FromMM(0.4))
        z.SetIsFilled(False); z.SetZoneName(name)
        o = z.Outline(); o.NewOutline()
        for (x, y) in (pts or [(X0, Y0), (X0 + W, Y0), (X0 + W, Y0 + H), (X0, Y0 + H)]):
            o.Append(FromMM(x), FromMM(y))
        board.Add(z)
        return z
    zone('GND', pcbnew.In1_Cu, name='GND plane')
    zone('+3V3', pcbnew.In2_Cu, name='3V3 plane')
    if os.path.exists('/home/claude/proj/gen/preroute.py'):
        import preroute
        preroute.run(board, netmap, upad)
    import fanout
    fanout.run(board, netmap, (X0, Y0, X0 + W, Y0 + H))
    import power
    power.run(board, netmap)
    pcbnew.SaveBoard(PROJ + '/' + NAME + '.kicad_pcb', board)
    print('saved; footprints:', len(board.GetFootprints()))


if __name__ == '__main__':
    main()
