#!/bin/bash
# layers4.sh out.png : 2x2 panel of the four copper layers (as saved, zone fills included if present)
cd /home/claude/proj/rp2350-pi-console
for L in F.Cu In1.Cu In2.Cu B.Cu; do
  rm -f /tmp/l4_$L.svg
  kicad-cli pcb export svg --layers "$L,Edge.Cuts" --mode-single --page-size-mode 2 --exclude-drawing-sheet -o /tmp/l4_$L.svg rp2350-pi-console.kicad_pcb >/dev/null 2>&1
  python3 /home/claude/proj/gen/render.py /tmp/l4_$L.svg /tmp/l4_$L.png 1700
done
python3 - "$1" <<'PY'
import sys
from PIL import Image, ImageDraw, ImageFont
names=[('F.Cu','1  F.Cu  (top: parts, signals, GND fill)'),('In1.Cu','2  GND.Cu  (ground plane)'),('In2.Cu','3  PWR.Cu  (3V3 fill, 5 V runs, signals)'),('B.Cu','4  B.Cu  (bottom: signals, 1V1 rail, GND fill)')]
ims=[Image.open('/tmp/l4_%s.png'%n).convert('RGB') for n,_ in names]
w,h=ims[0].size; pad=46
sheet=Image.new('RGB',(2*w+30,2*(h+pad)+10),'white'); d=ImageDraw.Draw(sheet)
try: f=ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf',30)
except Exception: f=None
for i,(im,(n,t)) in enumerate(zip(ims,names)):
    x=(i%2)*(w+30); y=(i//2)*(h+pad+10)
    d.text((x+10,y+6),t,fill=(30,30,30),font=f); sheet.paste(im,(x,y+pad))
sheet.save(sys.argv[1])
PY
