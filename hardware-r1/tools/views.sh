#!/bin/bash
# views.sh <outdir> : render the board from 6 sides + 4 corners, silkscreen hidden
set -e
P=/home/claude/proj/rp2350-pi-console; O=${1:-/home/claude/proj/wip/views}; mkdir -p $O
cd $P; python3 /home/claude/proj/gen/nosilk.py rp2350-pi-console.kicad_pcb _nosilk.kicad_pcb
R="-w 2000 -h 1300 --quality high --background opaque"
for s in top bottom front back left right; do kicad-cli pcb render --side $s $R -o $O/view-$s.png _nosilk.kicad_pcb >/dev/null 2>&1 & done
kicad-cli pcb render --perspective --rotate '-55,0,-30'  $R -o $O/view-iso-front-left.png  _nosilk.kicad_pcb >/dev/null 2>&1 &
kicad-cli pcb render --perspective --rotate '-55,0,30'   $R -o $O/view-iso-front-right.png _nosilk.kicad_pcb >/dev/null 2>&1 &
kicad-cli pcb render --perspective --rotate '-55,0,150'  $R -o $O/view-iso-back-left.png   _nosilk.kicad_pcb >/dev/null 2>&1 &
kicad-cli pcb render --perspective --rotate '-55,0,-150' $R -o $O/view-iso-back-right.png  _nosilk.kicad_pcb >/dev/null 2>&1 &
wait
python3 - "$O" <<'PY'
import sys
from PIL import Image
O=sys.argv[1]+'/'
names=['top','bottom','front','back','left','right','iso-front-left','iso-front-right','iso-back-left','iso-back-right']
ims=[Image.open(O+'view-%s.png'%n).convert('RGB').resize((1000,650)) for n in names]
sheet=Image.new('RGB',(2000,650*5))
for i,im in enumerate(ims): sheet.paste(im,((i%2)*1000,(i//2)*650))
sheet.save('/tmp/contact.png')
PY
