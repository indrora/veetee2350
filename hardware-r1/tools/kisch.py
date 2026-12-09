"""Small KiCad schematic generator used to build the rp2350-pi-console project.

Coordinates are given in grid units U = 1.27 mm unless noted.
"""
import copy, uuid, math, os, sys
sys.path.insert(0, os.path.dirname(__file__))
from sx import parse, dump, find, first, Sym

U = 1.27
KSYM = '/usr/share/kicad/symbols/'
_libcache = {}
NS = uuid.UUID('7d0c4a1e-2350-4b10-9f10-0a0b0c0d0e0f')


def uid(*key):
    return str(uuid.uuid5(NS, '/'.join(str(k) for k in key)))


def S(x):
    return Sym(x)


def load_lib(lib):
    if lib not in _libcache:
        path = lib if lib.endswith('.kicad_sym') else KSYM + lib + '.kicad_sym'
        _libcache[lib] = parse(open(path).read())
    return _libcache[lib]


def _get(libtree, name):
    for s in find(libtree, 'symbol'):
        if s[1] == name:
            return s
    raise KeyError(name)


def flatten_symbol(lib, name, libtree=None):
    """Return a lib_symbols entry '(symbol "lib:name" ...)' with extends resolved."""
    t = libtree or load_lib(lib)
    s = copy.deepcopy(_get(t, name))
    ext = first(s, 'extends')
    if ext:
        base = copy.deepcopy(_get(t, ext[1]))
        if first(base, 'extends'):
            raise ValueError('nested extends')
        # override properties
        props = {p[1]: p for p in find(s, 'property')}
        out = []
        for e in base:
            if isinstance(e, list) and e and e[0] == 'property' and e[1] in props:
                out.append(props.pop(e[1]))
            elif isinstance(e, list) and e and e[0] == 'symbol':
                e[1] = name + e[1][len(ext[1]):]
                out.append(e)
            else:
                out.append(e)
        for p in props.values():
            out.insert(len([x for x in out if not (isinstance(x, list) and x and x[0] == 'symbol')]), p)
        s = out
    libnick = os.path.basename(lib).replace('.kicad_sym', '')
    s[1] = libnick + ':' + name
    return s


def sym_pins(flat):
    """[(number, name, x, y, angle, unit, hidden)] from a flattened symbol."""
    base = flat[1].split(':', 1)[1]
    out = []
    for sub in find(flat, 'symbol'):
        unit = int(sub[1][len(base) + 1:].split('_')[0])
        for p in find(sub, 'pin'):
            at = first(p, 'at')
            out.append((first(p, 'number')[1], first(p, 'name')[1], float(at[1]), float(at[2]),
                        int(float(at[3])) if len(at) > 3 else 0, unit, first(p, 'hide') is not None))
    return out


# ---------------------------------------------------------------- custom symbols
def make_box_symbol(name, ref, left=(), right=(), top=(), bottom=(), footprint='', datasheet='',
                    desc='', width=None, pinlen=2.54, extra_props=None, pitch=2.54, title=None):
    """Build a rectangular symbol.  Each pin: (number, name, etype) or None for a gap.
    Returns a library '(symbol "name" ...)' sexpr (un-prefixed)."""
    nl, nr = len(left), len(right)
    rows = max(nl, nr, 1)
    h = (rows + 1) * pitch
    if width is None:
        longest = max([len(p[1]) for p in left if p] + [0]) + max([len(p[1]) for p in right if p] + [0])
        width = max(10.16, math.ceil((longest * 1.1 + 6) / 5.08) * 5.08)
        width = max(width, (max(len(top), len(bottom)) + 1) * pitch)
        width = math.ceil(width / 5.08) * 5.08
    x0, x1 = -width / 2, width / 2
    y1 = math.ceil(h / 2 / 2.54) * 2.54
    y0 = -y1
    body = [S('symbol'), name + '_0_1',
            [S('rectangle'), [S('start'), x0, y1], [S('end'), x1, y0],
             [S('stroke'), [S('width'), 0.254], [S('type'), S('default')]],
             [S('fill'), [S('type'), S('background')]]]]
    pins = [S('symbol'), name + '_1_1']

    def pin(p, x, y, ang):
        nums, nm, et = p
        if isinstance(nums, str): nums = (nums,)
        for i, num in enumerate(nums):
            e = [S('pin'), S(et if i == 0 else 'passive'), S('line'), [S('at'), x, y, ang], [S('length'), pinlen]]
            if i > 0: e.append([S('hide'), S('yes')])
            e += [[S('name'), nm, [S('effects'), [S('font'), [S('size'), 1.27, 1.27]]]],
                  [S('number'), num, [S('effects'), [S('font'), [S('size'), 1.27, 1.27]]]]]
            pins.append(e)
    ytop = y1 - pitch
    for i, p in enumerate(left):
        if p: pin(p, x0 - pinlen, ytop - i * pitch, 0)
    for i, p in enumerate(right):
        if p: pin(p, x1 + pinlen, ytop - i * pitch, 180)
    for i, p in enumerate(top):
        if p: pin(p, -((len(top) - 1) * pitch) / 2 + i * pitch, y1 + pinlen, 270)
    for i, p in enumerate(bottom):
        if p: pin(p, -((len(bottom) - 1) * pitch) / 2 + i * pitch, y0 - pinlen, 90)

    def prop(k, v, x, y, hide=False):
        e = [S('effects'), [S('font'), [S('size'), 1.27, 1.27]]]
        if hide: e.append([S('hide'), S('yes')])
        return [S('property'), k, v, [S('at'), x, y, 0], e]
    sym = [S('symbol'), name, [S('exclude_from_sim'), S('no')], [S('in_bom'), S('yes')], [S('on_board'), S('yes')],
           prop('Reference', ref, x0, y1 + 1.27), prop('Value', title or name, x0, y0 - 1.27),
           prop('Footprint', footprint, 0, 0, True), prop('Datasheet', datasheet, 0, 0, True),
           prop('Description', desc, 0, 0, True)]
    for k, v in (extra_props or {}).items():
        sym.append(prop(k, v, 0, 0, True))
    sym += [body, pins]
    return sym


class Pin:
    def __init__(self, part, number, name, x, y, dx, dy):
        self.part, self.number, self.name = part, number, name
        self.x, self.y, self.dx, self.dy = x, y, dx, dy   # mm, direction outward (unit vector)

    @property
    def pt(self):
        return (self.x, self.y)

    @property
    def ux(self):
        return round(self.x / U, 3)

    @property
    def uy(self):
        return round(self.y / U, 3)

    def out(self, n=2):
        """Point n grid units outward from pin end."""
        return (round(self.x + self.dx * n * U, 4), round(self.y + self.dy * n * U, 4))


class Part:
    def __init__(self, sch, lib_id, ref, value, x, y, rot, mirror, unit, flat):
        self.sch, self.lib_id, self.ref, self.value = sch, lib_id, ref, value
        self.x, self.y, self.rot, self.mirror, self.unit = x, y, rot, mirror, unit
        self.pins = {}
        self.byname = {}
        for (num, name, px, py, ang, u, hidden) in sym_pins(flat):
            if u not in (0, unit):
                continue
            ox, oy = self._tf(px, py)
            a = math.radians(ang)
            bx, by = self._tf(math.cos(a), math.sin(a))
            p = Pin(self, num, name, round(x + ox, 4), round(y + oy, 4), -round(bx), -round(by))
            self.pins[num] = p
            self.byname.setdefault(name, p)

    def _tf(self, px, py):
        sx, sy = px, -py
        r = self.rot % 360
        if r == 90: sx, sy = sy, -sx
        elif r == 180: sx, sy = -sx, -sy
        elif r == 270: sx, sy = -sy, sx
        if self.mirror == 'y': sx = -sx
        if self.mirror == 'x': sy = -sy
        return sx, sy

    def __getitem__(self, k):
        k = str(k)
        return self.pins[k] if k in self.pins else self.byname[k]


class Schematic:
    def __init__(self, project, sheet_name, filename, sheet_uuid, root_uuid, page, title='', paper='A3', is_root=False, rev='A', date='2026-11-25'):
        self.project, self.sheet_name, self.filename = project, sheet_name, filename
        self.sheet_uuid, self.root_uuid, self.page = sheet_uuid, root_uuid, page
        self.is_root = is_root
        self.paper, self.title, self.rev, self.date = paper, title, rev, date
        self.libsyms = {}
        self.items = []
        self.wires = []       # ((x1,y1),(x2,y2))
        self.pin_pts = []     # (x,y)
        self.junctions = set()
        self.parts = {}
        self.golden = {}      # (ref,pin) -> net
        self.pwr_n = 0
        self.nc_pts = []
        self.label_pts = []
        self.texts = []       # (x0,y0,x1,y1,what) approx boxes for overlap check
        self._n = 0

    # -- helpers
    def _uid(self, kind, *k):
        self._n += 1
        return uid(self.filename, kind, self._n, *k)

    def path(self):
        return '/' + self.root_uuid if self.is_root else '/' + self.root_uuid + '/' + self.sheet_uuid

    def use_symbol(self, lib, name, flat=None):
        nick = os.path.basename(lib).replace('.kicad_sym', '')
        lid = nick + ':' + name
        if lid not in self.libsyms:
            self.libsyms[lid] = flat if flat is not None else flatten_symbol(lib, name)
        return lid

    def _tbox(self, x, y, text, just='left', size=1.27, what=''):
        w = len(text) * size * 0.85
        if just == 'left': x0, x1 = x, x + w
        elif just == 'right': x0, x1 = x - w, x
        else: x0, x1 = x - w / 2, x + w / 2
        self.texts.append((x0, y - size * 0.7, x1, y + size * 0.7, what or text))

    # -- symbols
    def place(self, lib, name, ref, value, x, y, rot=0, mirror=None, unit=1, nets=None, fp=None,
              lcsc=None, mpn=None, ref_at=None, val_at=None, flat=None, dnp=False, hide_value=False,
              extra=None, in_bom=True, hide_ref=False):
        """x,y in grid units. ref_at/val_at: (dx_u, dy_u, justify) offsets from the symbol origin."""
        lid = self.use_symbol(lib, name, flat)
        flatsym = self.libsyms[lid]
        X, Y = round(x * U, 4), round(y * U, 4)
        part = Part(self, lid, ref, value, X, Y, rot, mirror, unit, flatsym)
        key = ref if unit == 1 or ref not in self.parts else ref + '_u%d' % unit
        if ref in self.parts and unit != 1 or (ref in self.parts and self.parts[ref].unit != unit):
            key = ref + '_u%d' % unit
        self.parts[key] = part
        libprops = {p[1]: p[2] for p in find(flatsym, 'property')}
        fpv = fp if fp is not None else libprops.get('Footprint', '')
        part.footprint = fpv
        fang = 90 if rot in (90, 270) else 0

        def prop(k, v, px, py, hide=False, just=None, ang=None):
            e = [S('effects'), [S('font'), [S('size'), 1.27, 1.27]]]
            if just and just != 'center':
                e.append([S('justify'), S(just)])
            if hide: e.append([S('hide'), S('yes')])
            return [S('property'), k, v, [S('at'), round(px, 4), round(py, 4), fang if ang is None else ang], e]
        if ref_at is None:
            ref_at = (2, -1, 'left') if rot in (0, 180) else (0, -2, 'center')
        if val_at is None:
            val_at = (2, 1, 'left') if rot in (0, 180) else (0, 2, 'center')
        # justification is stored relative to the symbol; for rot 180 / 90 KiCad flips it
        def fix_just(j):
            flip = rot in (90, 180)
            if mirror == 'y': flip = not flip
            if flip:
                return {'left': 'right', 'right': 'left'}.get(j, j)
            return j
        s = [S('symbol'), [S('lib_id'), lid], [S('at'), X, Y, rot]]
        if mirror: s.append([S('mirror'), S(mirror)])
        s += [[S('unit'), unit], [S('exclude_from_sim'), S('no')], [S('in_bom'), S('yes' if in_bom else 'no')],
              [S('on_board'), S('yes')], [S('dnp'), S('yes' if dnp else 'no')],
              [S('uuid'), uid(self.filename, 'sym', ref, unit)]]
        rx, ry = X + ref_at[0] * U, Y + ref_at[1] * U
        vx, vy = X + val_at[0] * U, Y + val_at[1] * U
        s.append(prop('Reference', ref, rx, ry, hide=hide_ref or ref.startswith('#'), just=fix_just(ref_at[2])))
        s.append(prop('Value', value, vx, vy, hide=hide_value, just=fix_just(val_at[2])))
        if not (hide_ref or ref.startswith('#')): self._tbox(rx, ry, ref, ref_at[2], what=ref)
        if not hide_value: self._tbox(vx, vy, value, val_at[2], what=ref + '.val')
        s.append(prop('Footprint', fpv, X, Y, hide=True))
        s.append(prop('Datasheet', libprops.get('Datasheet', ''), X, Y, hide=True))
        s.append(prop('Description', libprops.get('Description', ''), X, Y, hide=True))
        if lcsc: s.append(prop('LCSC', lcsc, X, Y, hide=True))
        if mpn: s.append(prop('MPN', mpn, X, Y, hide=True))
        for k, v in (extra or {}).items():
            s.append(prop(k, v, X, Y, hide=True))
        for num in part.pins:
            s.append([S('pin'), num, [S('uuid'), uid(self.filename, 'pin', ref, unit, num)]])
        s.append([S('instances'), [S('project'), self.project,
                                   [S('path'), self.path(), [S('reference'), ref], [S('unit'), unit]]]])
        self.items.append(s)
        for p in part.pins.values():
            self.pin_pts.append((p.x, p.y, ref, p.number))
        if nets:
            for k, v in nets.items():
                pn = part[k].number
                self.golden[(ref, pn)] = v
        return part

    def power(self, name, x, y, rot=0, mm=False):
        """Power symbol with its pin at (x,y) grid units (or mm if mm=True)."""
        self.pwr_n += 1
        lid = self.use_symbol('power', name)
        X, Y = (x, y) if mm else (round(x * U, 4), round(y * U, 4))
        ref = '#PWR%s%02d' % (self.page, self.pwr_n)
        flat = self.libsyms[lid]
        up = name != 'GND'
        s = [S('symbol'), [S('lib_id'), lid], [S('at'), X, Y, rot], [S('unit'), 1], [S('exclude_from_sim'), S('no')],
             [S('in_bom'), S('yes')], [S('on_board'), S('yes')], [S('dnp'), S('no')],
             [S('uuid'), uid(self.filename, 'pwr', self.pwr_n)]]
        eff_h = [S('effects'), [S('font'), [S('size'), 1.27, 1.27]], [S('hide'), S('yes')]]
        s.append([S('property'), 'Reference', ref, [S('at'), X, Y, 0], eff_h])
        if name == 'PWR_FLAG':
            vy = Y - 5.08 if rot == 0 else Y + 5.08
            vis = False
        elif up:
            vy = Y - 3.556 if rot == 0 else Y + 3.556
            vis = True
        else:
            vy = Y + 3.81 if rot == 0 else Y - 3.81
            vis = False
        eff = [S('effects'), [S('font'), [S('size'), 1.27, 1.27]]]
        if not vis: eff.append([S('hide'), S('yes')])
        s.append([S('property'), 'Value', name, [S('at'), X, vy, 0], eff])
        if vis: self._tbox(X, vy, name, 'center', what='pwr ' + name)
        s.append([S('property'), 'Footprint', '', [S('at'), X, Y, 0], eff_h])
        s.append([S('property'), 'Datasheet', '', [S('at'), X, Y, 0], eff_h])
        s.append([S('property'), 'Description', '', [S('at'), X, Y, 0], eff_h])
        s.append([S('pin'), '1', [S('uuid'), uid(self.filename, 'pwrpin', self.pwr_n)]])
        s.append([S('instances'), [S('project'), self.project, [S('path'), self.path(), [S('reference'), ref], [S('unit'), 1]]]])
        self.items.append(s)
        self.pin_pts.append((X, Y, ref, '1'))
        return (X, Y)

    # -- wiring (all in mm tuples)
    def wire(self, *pts):
        pts = [(round(p[0], 4), round(p[1], 4)) for p in pts]
        for a, b in zip(pts, pts[1:]):
            if a == b: continue
            if a[0] != b[0] and a[1] != b[1]:
                raise ValueError('non-orthogonal wire %s %s' % (a, b))
            self.wires.append((a, b))
        return pts[-1]

    def hv(self, a, b):
        return self.wire(a, (b[0], a[1]), b)

    def vh(self, a, b):
        return self.wire(a, (a[0], b[1]), b)

    def label(self, net, pt, right_just=False):
        x, y = round(pt[0], 4), round(pt[1], 4)
        j = [S('justify'), S('left'), S('bottom')]
        self.items.append([S('label'), net, [S('at'), x, y, 0],
                           [S('effects'), [S('font'), [S('size'), 1.27, 1.27]], j],
                           [S('uuid'), self._uid('label', net)]])
        self.label_pts.append((x, y, net))
        self._tbox(x, y - 1.0, net, 'left', what='label ' + net)

    def glabel(self, net, pt, direction='left', shape='bidirectional'):
        """direction: side the text extends towards from the connection point."""
        x, y = round(pt[0], 4), round(pt[1], 4)
        ang, just = {'left': (180, 'right'), 'right': (0, 'left'), 'up': (90, 'left'), 'down': (270, 'right')}[direction]
        self.items.append([S('global_label'), net, [S('shape'), S(shape)], [S('at'), x, y, ang],
                           [S('fields_autoplaced'), S('yes')],
                           [S('effects'), [S('font'), [S('size'), 1.27, 1.27]], [S('justify'), S(just)]],
                           [S('uuid'), self._uid('glabel', net)],
                           [S('property'), 'Intersheetrefs', '${INTERSHEET_REFS}', [S('at'), x, y, 0],
                            [S('effects'), [S('font'), [S('size'), 1.27, 1.27]], [S('hide'), S('yes')]]]])
        self.label_pts.append((x, y, net))
        w = (len(net) + 3) * 1.27 * 0.85
        if direction == 'left': self.texts.append((x - w, y - 1.2, x, y + 1.2, 'glabel ' + net))
        elif direction == 'right': self.texts.append((x, y - 1.2, x + w, y + 1.2, 'glabel ' + net))

    def nc(self, pt):
        self.items.append([S('no_connect'), [S('at'), round(pt[0], 4), round(pt[1], 4)], [S('uuid'), self._uid('nc')]])
        self.nc_pts.append(pt)

    def text(self, s, x, y, size=1.27, bold=False, mm=False, just='left'):
        X, Y = (x, y) if mm else (x * U, y * U)
        f = [S('font'), [S('size'), size, size]]
        if bold: f.append([S('bold'), S('yes')])
        self.items.append([S('text'), s, [S('exclude_from_sim'), S('no')], [S('at'), round(X, 4), round(Y, 4), 0],
                           [S('effects'), f, [S('justify'), S(just), S('bottom')]], [S('uuid'), self._uid('text')]])
        lines = s.split('\n')
        w = max(len(l) for l in lines) * size * 0.85
        self.texts.append((X, Y - size * 1.6 * len(lines), X + w, Y, 'text ' + lines[0][:20]))

    def rect(self, x0, y0, x1, y1, title=None):
        self.items.append([S('rectangle'), [S('start'), x0 * U, y0 * U], [S('end'), x1 * U, y1 * U],
                           [S('stroke'), [S('width'), 0.1524], [S('type'), S('dash')]],
                           [S('fill'), [S('type'), S('none')]], [S('uuid'), self._uid('rect')]])
        if title:
            self.text(title, x0 + 1, y0 + 3.2, size=2.0, bold=True)

    # -- composite helpers
    def stub(self, pin, n=2):
        """Wire from pin end n units outward; returns the end point."""
        return self.wire(pin.pt, pin.out(n))

    def pin_label(self, pin, net, n=None):
        """Stub + local label, always left/bottom justified."""
        if n is None:
            n = max(4, int(math.ceil(len(net) * 0.9)) + 2)
            n += n % 2
        end = self.stub(pin, n)
        if pin.dx > 0:      # stub goes right: label one unit from the pin
            self.label(net, (pin.x + U, pin.y))
        elif pin.dx < 0:    # stub goes left: label starts at far end
            self.label(net, end)
        else:
            self.label(net, end)
        return end

    def pin_glabel(self, pin, net, n=2, shape='bidirectional'):
        end = self.stub(pin, n)
        d = 'right' if pin.dx > 0 else 'left' if pin.dx < 0 else ('down' if pin.dy > 0 else 'up')
        self.glabel(net, end, d, shape)
        return end

    def pin_power(self, pin, name, n=2):
        end = self.stub(pin, n)
        if name == 'GND':
            if pin.dy > 0: self.power('GND', end[0], end[1], 0, mm=True)
            elif pin.dy < 0: self.power('GND', end[0], end[1], 180, mm=True)
            elif pin.dx > 0: self.power('GND', end[0], end[1], 90, mm=True)
            else: self.power('GND', end[0], end[1], 270, mm=True)
        else:
            if pin.dy < 0: self.power(name, end[0], end[1], 0, mm=True)
            elif pin.dy > 0: self.power(name, end[0], end[1], 180, mm=True)
            elif pin.dx > 0: self.power(name, end[0], end[1], 270, mm=True)
            else: self.power(name, end[0], end[1], 90, mm=True)
        return end

    def gnd(self, pt):
        return self.power('GND', pt[0], pt[1], 0, mm=True)

    def pwr(self, name, pt):
        return self.power(name, pt[0], pt[1], 0, mm=True)

    # -- output
    def compute_junctions(self):
        from collections import Counter
        ends = Counter()
        for a, b in self.wires:
            ends[a] += 1; ends[b] += 1
        pins = Counter(set((round(p[0], 4), round(p[1], 4)) for p in self.pin_pts))
        js = set()
        pts = set(ends) | set(pins)
        for p in pts:
            cnt = ends[p] + pins[p]
            # endpoint in the interior of another wire
            for a, b in self.wires:
                if p == a or p == b: continue
                if a[0] == b[0] == p[0] and min(a[1], b[1]) < p[1] < max(a[1], b[1]): cnt += 2
                elif a[1] == b[1] == p[1] and min(a[0], b[0]) < p[0] < max(a[0], b[0]): cnt += 2
            if cnt >= 3:
                js.add(p)
        self.junctions = js
        return js

    def tree(self):
        self.compute_junctions()
        t = [S('kicad_sch'), [S('version'), 20250114], [S('generator'), 'eeschema'], [S('generator_version'), '9.0'],
             [S('uuid'), self.root_uuid if self.is_root else uid(self.filename, 'file')], [S('paper'), self.paper],
             [S('title_block'), [S('title'), self.title], [S('date'), self.date], [S('rev'), self.rev],
              [S('company'), 'RP2350 Pi-format serial console'], [S('comment'), 1, self.sheet_name]]]
        t.append([S('lib_symbols')] + [self.libsyms[k] for k in sorted(self.libsyms)])
        for p in sorted(self.junctions):
            t.append([S('junction'), [S('at'), p[0], p[1]], [S('diameter'), 0], [S('color'), 0, 0, 0, 0],
                      [S('uuid'), uid(self.filename, 'j', p)]])
        for i, (a, b) in enumerate(self.wires):
            t.append([S('wire'), [S('pts'), [S('xy'), a[0], a[1]], [S('xy'), b[0], b[1]]],
                      [S('stroke'), [S('width'), 0], [S('type'), S('default')]], [S('uuid'), uid(self.filename, 'w', i)]])
        t += self.items
        if self.is_root:
            t.append([S('sheet_instances'), [S('path'), '/', [S('page'), '1']]])
        t.append([S('embedded_fonts'), S('no')])
        return t

    def save(self, outdir):
        open(os.path.join(outdir, self.filename), 'w').write(dump(self.tree()) + '\n')

    # -- style checks
    def check(self):
        """Return list of style problems: stub rule, overlapping texts."""
        probs = []
        # every pin that has a wire must have >= 1 U straight along its axis before a corner/junction/pin
        ends = {}
        for a, b in self.wires:
            ends.setdefault(a, []).append(b); ends.setdefault(b, []).append(a)
        pinset = {(round(p[0], 4), round(p[1], 4)): (p[2], p[3]) for p in self.pin_pts}
        for key, part in self.parts.items():
            for p in part.pins.values():
                pt = (p.x, p.y)
                if pt not in ends:
                    continue
                for other in ends[pt]:
                    dx, dy = other[0] - pt[0], other[1] - pt[1]
                    L = abs(dx) + abs(dy)
                    ok_dir = (abs(dx) > 0 and (dx > 0) == (p.dx > 0) and p.dx != 0 and dy == 0) or \
                             (abs(dy) > 0 and (dy > 0) == (p.dy > 0) and p.dy != 0 and dx == 0)
                    if not ok_dir:
                        probs.append('pin %s.%s wire leaves off-axis' % (part.ref, p.number))
                    if L < U - 1e-6:
                        probs.append('pin %s.%s stub shorter than 1 unit' % (part.ref, p.number))
                # something else within 1U along axis?
                near = (round(pt[0] + p.dx * U / 2, 4), round(pt[1] + p.dy * U / 2, 4))
                for q in list(self.junctions) + list(pinset):
                    if q != pt and abs(q[0] - pt[0]) + abs(q[1] - pt[1]) < U - 1e-6:
                        probs.append('pin %s.%s has pin/junction closer than 1 unit' % (part.ref, p.number))
        # overlapping text boxes
        T = self.texts
        for i in range(len(T)):
            for j in range(i + 1, len(T)):
                a, b = T[i], T[j]
                if a[0] < b[2] - 0.2 and b[0] < a[2] - 0.2 and a[1] < b[3] - 0.2 and b[1] < a[3] - 0.2:
                    probs.append('text overlap: %s  <->  %s' % (a[4], b[4]))
        return probs
