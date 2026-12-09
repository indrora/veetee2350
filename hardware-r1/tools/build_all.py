import sys, os, json, subprocess, importlib
sys.path.insert(0,'/home/claude/proj/gen')
from common import *
import sheet_power
mods=[sheet_power]
for extra in ['sheet_mcu','sheet_io','sheet_serial']:
    if os.path.exists('/home/claude/proj/gen/%s.py'%extra):
        mods.append(importlib.import_module(extra))
only=sys.argv[1:] 
probs={}
sheets=[]
for m in mods:
    s=m.build(); sheets.append(s)
    probs[s.sheet_name]=s.finish()
# root sheet
root=Schematic(PROJECT,'Root',PROJECT+'.kicad_sch',ROOT_UUID,ROOT_UUID,'1',title='RP2350 Pi-format serial console',paper='A4',is_root=True)
root.text('RP2350B serial console board in a Raspberry Pi 5 / B+ outline',20,24,size=2.5,bold=True)
x=20
for i,s in enumerate(sheets):
    X,Y,W,H=(20+i*50)*U,34*U,40*U,20*U
    root.items.append([S('sheet'),[S('at'),X,Y],[S('size'),W,H],[S('exclude_from_sim'),S('no')],[S('in_bom'),S('yes')],[S('on_board'),S('yes')],[S('dnp'),S('no')],
        [S('fields_autoplaced'),S('yes')],[S('stroke'),[S('width'),0.1524],[S('type'),S('solid')]],[S('fill'),[S('color'),0,0,0,0.0]],
        [S('uuid'),s.sheet_uuid],
        [S('property'),'Sheetname',s.sheet_name,[S('at'),X,Y-0.7,0],[S('effects'),[S('font'),[S('size'),1.27,1.27]],[S('justify'),S('left'),S('bottom')]]],
        [S('property'),'Sheetfile',s.filename,[S('at'),X,Y+H+0.6,0],[S('effects'),[S('font'),[S('size'),1.27,1.27]],[S('justify'),S('left'),S('top')]]],
        [S('instances'),[S('project'),PROJECT,[S('path'),'/'+ROOT_UUID,[S('page'),s.page]]]]])
if os.path.exists('/home/claude/proj/gen/root_notes.txt'):
    lines=open('/home/claude/proj/gen/root_notes.txt').read().rstrip('\n').split('\n')
    body=[l for l in lines[1:14]]
    root.text(lines[0],20,66,size=1.8,bold=True)
    root.text('\n'.join(l[:51].rstrip() for l in body),20,92,size=1.27)
    root.text('\n'.join(l[51:].strip() for l in body),100,92,size=1.27)
    root.text('\n'.join(lines[15:]),20,102,size=1.27)
root.save(OUT)
write_local_lib(OUT+'/local.kicad_sym')
open(OUT+'/sym-lib-table','w').write('(sym_lib_table\n  (version 7)\n  (lib (name "local")(type "KiCad")(uri "${KIPRJMOD}/local.kicad_sym")(options "")(descr "Project-local copies of JLCPCB parts"))\n)\n')
open(OUT+'/fp-lib-table','w').write('(fp_lib_table\n  (version 7)\n  (lib (name "local")(type "KiCad")(uri "${KIPRJMOD}/local.pretty")(options "")(descr "Project-local copies of JLCPCB footprints"))\n)\n')
json.dump(ALL_GOLDEN and {"%s.%s"%k:v for k,v in ALL_GOLDEN.items()}, open('/home/claude/proj/gen/golden.json','w'), indent=0)
for k,v in probs.items():
    print('==',k,len(v))
    for p in sorted(set(v)): print('   ',p)
