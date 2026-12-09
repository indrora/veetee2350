"""Hand-defined routes for nets that should not be left to the autorouter."""
import pcbnew
from pcbnew import FromMM, ToMM, VECTOR2I


def P(x, y):
    return VECTOR2I(FromMM(x), FromMM(y))


def track(board, net, pts, width=0.15, layer=pcbnew.F_Cu, lock=True):
    for a, b in zip(pts, pts[1:]):
        if a == b: continue
        t = pcbnew.PCB_TRACK(board)
        t.SetStart(P(*a)); t.SetEnd(P(*b)); t.SetWidth(FromMM(width)); t.SetLayer(layer); t.SetNet(net)
        if lock: t.SetLocked(True)
        board.Add(t)


def padpos(board, ref, num):
    fp = board.FindFootprintByReference(ref)
    for p in fp.Pads():
        if p.GetNumber() == num:
            return (ToMM(p.GetPosition().x), ToMM(p.GetPosition().y))
    raise KeyError((ref, num))


def run(board, netmap, upad):
    # ---- HSTX: pin -> series resistor -> HDMI pad, lanes in connector order
    lanes = [('12', 'R25', '12', 'CK_N'), ('13', 'R24', '10', 'CK_P'), ('14', 'R23', '9', 'D0_N'), ('15', 'R22', '7', 'D0_P'),
             ('16', 'R21', '6', 'D1_N'), ('17', 'R20', '4', 'D1_P'), ('18', 'R19', '3', 'D2_N'), ('19', 'R18', '1', 'D2_P')]
    gp2pin = {'12': '11', '13': '12', '14': '13', '15': '14', '16': '16', '17': '17', '18': '18', '19': '19'}
    for gpio, r, hpin, nm in lanes:
        px, py = upad[gp2pin[gpio]]
        r1 = padpos(board, r, '1'); r2 = padpos(board, r, '2')
        hx, hy = padpos(board, 'J3', hpin)
        n1 = netmap['HSTX_' + nm]; n2 = netmap['/Peripherals/HDMI_' + nm] if ('/Peripherals/HDMI_' + nm) in netmap else netmap['HDMI_' + nm]
        # upper fan: straight down, 45 degree, straight into the resistor pad
        ys = py + 0.55
        dx = r1[0] - px
        track(board, n1, [(px, py), (px, ys), (r1[0], ys + abs(dx)), r1])
        # lower fan
        y0 = 138.6
        dxl = r2[0] - hx
        track(board, n2, [r2, (r2[0], y0), (hx, y0 + dxl), (hx, hy)])

    regulator(board, netmap)
    core_rail(board, netmap)
    crystal(board, netmap)
    pushbutton(board, netmap)
    hdmi_ddc(board, netmap)
    usb_device(board, netmap)


def via(board, net, xy, dia=0.5, drill=0.3):
    v = pcbnew.PCB_VIA(board)
    v.SetPosition(P(*xy)); v.SetWidth(pcbnew.F_Cu, FromMM(dia)); v.SetDrill(FromMM(drill))
    v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu); v.SetNet(net); v.SetLocked(True)
    board.Add(v)


def regulator(board, nm):
    """RP2350 core SMPS, copied from the Raspberry Pi minimal reference layout (rotated 90 deg):
    VIN cap straight off pins 64/62, LX runs between the cap pads to the inductor, FB sensed at the output cap."""
    lx, avdd, v11, v33, gnd = nm['/MCU/VREG_LX'], nm['/MCU/VREG_AVDD'], nm['+1V1'], nm['+3V3'], nm['GND']
    # LX: pin 63 -> between the pads of C22/C24 -> L1.1
    track(board, lx, [(133.05, 124.0), (130.35, 124.0), (129.85, 123.5), (129.3, 123.0)], 0.14)
    track(board, lx, [(130.35, 124.0), (130.0, 123.65), (129.3, 123.3)], 0.14)
    # VIN: pin 64 -> C22.1, plane via under the package
    track(board, v33, [(133.05, 124.4), (131.89, 124.4)], 0.2)
    track(board, v33, [(133.05, 124.4), (133.95, 124.4)], 0.2)
    via(board, v33, (133.95, 124.4))
    # PGND: pin 62 -> C22.2, tie to C24.2, two vias straight into the ground plane
    track(board, gnd, [(133.05, 123.6), (132.25, 123.6), (131.89, 123.52)], 0.2)
    track(board, gnd, [(131.89, 123.42), (130.95, 123.42)], 0.3)
    track(board, gnd, [(131.89, 123.52), (131.6, 122.9)], 0.3)
    track(board, gnd, [(130.95, 123.52), (131.0, 122.9)], 0.3)
    via(board, gnd, (131.6, 122.9)); via(board, gnd, (131.0, 122.9))
    # AVDD: pin 61 -> C23.1 <- R11.2 ; C23.2 to ground
    track(board, avdd, [(133.05, 123.2), (132.9, 123.2), (132.06, 122.36), (131.53, 122.36), (130.97, 121.8)], 0.15)
    track(board, avdd, [(130.11, 121.8), (130.97, 121.8)], 0.2)
    track(board, gnd, [(131.93, 121.8), (132.3, 121.8), (132.65, 122.15)], 0.3)
    via(board, gnd, (132.65, 122.15))
    # +1V1: L1.2 -> C24.1, FB (pin 65) sensed at C24.1, two vias down to the B.Cu core rail
    track(board, v11, [(129.3, 125.0), (130.95, 125.0)], 0.4)
    track(board, v11, [(130.95, 124.48), (130.95, 125.45)], 0.4)
    track(board, v11, [(130.75, 125.45), (131.35, 125.45)], 0.4)
    track(board, v11, [(133.05, 124.8), (132.45, 124.8), (132.2, 125.05), (131.45, 125.05), (131.15, 124.75), (130.95, 124.48)], 0.15)
    via(board, v11, (130.75, 125.45)); via(board, v11, (131.35, 125.45))


def core_rail(board, nm):
    """+1V1 distribution: 0.5 mm rail on B.Cu under the MCU to a via at each DVDD pin, 100 nF on the top side at each pin."""
    v11 = nm['+1V1']
    B = pcbnew.B_Cu
    # trunk from the regulator vias, between the IOVDD vias, round the exposed-pad via field
    track(board, v11, [(130.75, 125.45), (131.35, 125.45), (131.6, 125.2), (135.3, 125.2), (135.9, 124.6), (141.3, 124.6), (141.9, 125.2), (141.9, 126.4)], 0.5, B)
    # DVDD pin 51 (top)
    track(board, v11, [(137.4, 124.6), (137.4, 123.5)], 0.5, B)
    track(board, v11, [(137.8, 122.05), (137.8, 122.55), (137.4, 122.95), (137.4, 123.5)], 0.2)
    via(board, v11, (137.4, 123.5))
    track(board, v11, [(137.8, 122.05), (137.8, 121.25), (137.45, 120.9), (137.45, 119.28)], 0.2)      # C27
    # DVDD pin 32 (right)
    track(board, v11, [(142.95, 126.4), (141.9, 126.4)], 0.2)
    via(board, v11, (141.9, 126.4))
    track(board, v11, [(142.95, 126.4), (146.02, 126.4)], 0.2)                                          # C26
    # DVDD pin 10 (bottom)
    track(board, v11, [(135.3, 125.2), (135.8, 125.7), (135.8, 129.3), (137.45, 130.95), (137.8, 130.95)], 0.5, B)
    track(board, v11, [(137.8, 131.95), (137.8, 130.95)], 0.2)
    via(board, v11, (137.8, 130.95))
    track(board, v11, [(137.8, 131.95), (137.8, 132.42), (137.0, 133.22), (137.0, 133.4), (136.6, 133.8), (136.35, 133.82)], 0.2)   # C25
    # second bulk cap C28
    track(board, v11, [(144.82, 120.4), (144.2, 120.4)], 0.3)
    via(board, v11, (144.2, 120.4))
    track(board, v11, [(144.2, 120.4), (144.2, 122.0), (141.6, 124.6), (141.3, 124.6)], 0.5, B)


def crystal(board, nm):
    """12 MHz crystal (rotated so nothing has to loop round it): XOUT -> R17 -> pad 3, XIN straight between the pads into pad 1."""
    xin, xout, x3 = nm['/MCU/XIN'], nm['/MCU/XOUT'], nm['Net-(C32-Pad1)']
    track(board, xout, [(142.95, 126.8), (145.0, 126.8), (145.15, 126.95), (148.09, 126.95)], 0.15)
    track(board, x3, [(149.11, 126.95), (150.2, 126.95), (150.55, 126.6)], 0.15)
    track(board, x3, [(150.55, 126.55), (150.55, 124.98)], 0.2)
    track(board, xin, [(142.95, 127.2), (143.5, 127.2), (143.95, 127.65), (151.4, 127.65), (151.85, 128.1), (152.25, 128.75)], 0.15)
    track(board, xin, [(152.25, 128.75), (153.72, 128.75)], 0.2)


def hdmi_ddc(board, nm):
    """The five side-by-side HDMI pads (HPD, +5V, GND, SDA, SCL): fanned by hand so each gets out."""
    track(board, nm['Net-(J3-HPD)'], [(127.5, 146.82), (127.5, 145.3), (127.0, 144.8), (127.0, 144.51)], 0.15)
    track(board, nm['/Peripherals/PERIPH_5V'], [(128.0, 146.82), (128.0, 145.2), (127.7, 144.9), (127.7, 143.3), (128.3, 142.7), (129.0, 142.69)], 0.25)
    track(board, nm['GND'], [(128.5, 146.82), (128.5, 144.4)], 0.2)
    via(board, nm['GND'], (128.5, 144.4))
    track(board, nm['HDMI_SDA'], [(129.0, 146.82), (129.0, 143.71)], 0.15)
    track(board, nm['HDMI_SCL'], [(129.5, 146.82), (129.5, 145.6), (130.7, 144.4), (130.7, 144.11)], 0.15)
    # layer-change points for SDA / SCL (the pads themselves are fenced in by their neighbours)
    track(board, nm['HDMI_SDA'], [(129.0, 143.71), (129.85, 143.71)], 0.15)
    via(board, nm['HDMI_SDA'], (129.85, 143.71))
    track(board, nm['HDMI_SCL'], [(130.7, 144.11), (131.1, 144.11), (131.45, 143.76)], 0.15)
    via(board, nm['HDMI_SCL'], (131.45, 143.7))
    # MCU end: only two of SDA / SCL / HPD fit past the DVDD capacitor on top, so SCL (pin 7) drops under the package
    track(board, nm['HDMI_SCL'], [(136.6, 131.95), (136.6, 131.05)], 0.15)
    via(board, nm['HDMI_SCL'], (136.6, 131.05))
    track(board, nm['HDMI_SDA'], [(136.2, 131.95), (136.2, 132.6), (136.05, 132.75), (135.55, 132.75), (135.4, 132.9), (135.4, 135.9)], 0.15)
    track(board, nm['HDMI_HPD'], [(137.0, 131.95), (137.0, 132.45), (136.35, 133.1), (135.95, 133.1), (135.8, 133.25), (135.8, 135.9)], 0.15)


def pushbutton(board, nm):
    """STM6601: the two tracks that run under the package between its pad rows."""
    # SR (pin 6) tied to PB (pin 2)
    track(board, nm['/Power/PWR_SW_N'], [(107.85, 111.08), (107.85, 110.4), (109.85, 110.4), (109.85, 111.08)], 0.15)
    # EN (pin 9) leaves towards the load switch on the left edge
    track(board, nm['/Power/PWR_EN_N'], [(108.85, 109.32), (108.85, 110.0), (106.6, 110.0)], 0.15)


def usb_device(board, nm):
    """Native USB D-/D+ from pins 66/67 to the 27R series resistors, side by side."""
    dm, dp = nm['Net-(U4-USB_DM)'], nm['Net-(U4-USB_DP)']
    track(board, dm, [(133.05, 125.2), (132.45, 125.2), (131.65, 126.0), (128.11, 126.0)], 0.15)
    track(board, dp, [(133.05, 125.6), (132.55, 125.6), (131.75, 126.4), (129.0, 126.4), (128.4, 127.0), (128.11, 127.2)], 0.15)
