"""JLCPCB manufacturing outputs: Gerbers + drill (zipped), BOM and CPL in JLC's column format."""
import csv, collections, os, re, shutil, subprocess
import pcbnew

PRJ = '/home/claude/proj/rp2350-pi-console'
PCB = PRJ + '/rp2350-pi-console.kicad_pcb'
FAB = PRJ + '/fab'
N = 'rp2350-pi-console'


def run(*a):
    subprocess.run(list(a), cwd=PRJ, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)


def key(r):
    m = re.match(r'([A-Z]+)(\d+)', r)
    return (m.group(1), int(m.group(2)))


def main():
    shutil.rmtree(FAB, ignore_errors=True)
    os.makedirs(FAB + '/gerbers')
    run('kicad-cli', 'pcb', 'export', 'gerbers', '--layers', 'F.Cu,In1.Cu,In2.Cu,B.Cu,F.Paste,B.Paste,F.SilkS,B.SilkS,F.Mask,B.Mask,Edge.Cuts',
        '--subtract-soldermask', '--no-x2', '--no-netlist', '-o', 'fab/gerbers/', PCB)
    run('kicad-cli', 'pcb', 'export', 'drill', '--format', 'excellon', '--drill-origin', 'absolute', '--excellon-units', 'mm',
        '--excellon-zeros-format', 'decimal', '--excellon-separate-th', '--generate-map', '--map-format', 'pdf', '-o', 'fab/gerbers/', PCB)
    run('kicad-cli', 'pcb', 'export', 'pos', '--format', 'csv', '--units', 'mm', '--side', 'front', '--exclude-dnp', '-o', '/tmp/pos.csv', PCB)
    b = pcbnew.LoadBoard(PCB)
    rows = {}
    for fp in b.GetFootprints():
        a = fp.GetAttributes()
        if a & pcbnew.FP_EXCLUDE_FROM_BOM or a & pcbnew.FP_DNP:
            continue
        rows[fp.GetReference()] = dict(val=fp.GetValue(), fpn=fp.GetFPID().GetUniStringLibItemName(),
                                       lcsc=fp.GetFieldText('LCSC') if fp.HasField('LCSC') else '',
                                       mpn=fp.GetFieldText('MPN') if fp.HasField('MPN') else '',
                                       th=bool(a & pcbnew.FP_THROUGH_HOLE))
    groups = collections.OrderedDict()
    for r in sorted(rows, key=key):
        d = rows[r]
        groups.setdefault((d['lcsc'], d['val'], d['fpn'], d['mpn']), []).append(r)
    with open('%s/%s-BOM-JLCPCB.csv' % (FAB, N), 'w', newline='') as f:
        w = csv.writer(f); w.writerow(['Comment', 'Designator', 'Footprint', 'LCSC Part #', 'MPN', 'Quantity'])
        for (lc, val, fpn, mpn), refs in groups.items():
            w.writerow([val, ','.join(refs), fpn, lc, mpn, len(refs)])
    pos = list(csv.DictReader(open('/tmp/pos.csv')))
    n = 0
    with open('%s/%s-CPL-JLCPCB.csv' % (FAB, N), 'w', newline='') as f:
        w = csv.writer(f); w.writerow(['Designator', 'Mid X', 'Mid Y', 'Layer', 'Rotation'])
        for p in sorted(pos, key=lambda p: key(p['Ref'])):
            if p['Ref'] in rows:
                w.writerow([p['Ref'], '%.4fmm' % float(p['PosX']), '%.4fmm' % float(p['PosY']), 'Top', '%g' % (float(p['Rot']) % 360)]); n += 1
    files = [x for x in sorted(os.listdir(FAB + '/gerbers')) if not x.endswith('.pdf') and not x.endswith('.gbrjob')]
    subprocess.run(['zip', '-q', '../%s-gerbers.zip' % N] + files, cwd=FAB + '/gerbers', check=True)
    miss = [r for r, d in rows.items() if not d['lcsc']]
    print('fab: %d gerber/drill files, BOM %d lines / %d parts, CPL %d rows, parts without LCSC: %s' % (len(files), len(groups), len(rows), n, miss))
    print('through-hole parts:', sorted(r for r, d in rows.items() if d['th']))


if __name__ == '__main__':
    main()
