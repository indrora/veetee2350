#!/bin/bash
# drc.sh : run KiCad DRC and summarise
cd /home/claude/proj/rp2350-pi-console
kicad-cli pcb drc --format json --severity-all --refill-zones --units mm -o /tmp/drc.json rp2350-pi-console.kicad_pcb >/dev/null 2>&1
python3 - "$@" <<'PY'
import json,collections,sys
d=json.load(open('/tmp/drc.json'))
v=d.get('violations',[]); u=d.get('unconnected_items',[])
c=collections.Counter((x['type'],x['severity']) for x in v)
print('violations',len(v),'unconnected',len(u))
for k,n in c.most_common(): print('  ',n,k)
show=sys.argv[1:] 
for x in v:
    if x['type'] in show or (show and show[0]=='all'):
        print(x['type'],'|',x['description'][:90],'|',' ; '.join('%s@(%.2f,%.2f)'%(i['description'][:50],i['pos']['x'],i['pos']['y']) for i in x['items']))
PY
