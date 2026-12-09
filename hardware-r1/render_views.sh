#!/bin/bash

O="./renders"
R="-w 2000 -h 1300 --quality high --background opaque"
board=$1

KICAD_CLI="kicad-cli"

# if we're on macOS, use the full path to kicad-cli
if [[ "$OSTYPE" == "darwin"* ]]; then
    KICAD_CLI="/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli"
fi

for s in top bottom front back left right; do
    $KICAD_CLI pcb render --side $s $R -o $O/view-$s.png $board >/dev/null 2>&1 &
done
wait || exit 1

$KICAD_CLI pcb render --perspective --rotate '-55,0,-30'  $R -o $O/view-iso-front-left.png  $board >/dev/null 2>&1 &
$KICAD_CLI pcb render --perspective --rotate '-55,0,30'   $R -o $O/view-iso-front-right.png $board >/dev/null 2>&1 &
$KICAD_CLI pcb render --perspective --rotate '-55,0,150'  $R -o $O/view-iso-back-left.png   $board >/dev/null 2>&1 &
$KICAD_CLI pcb render --perspective --rotate '-55,0,-150' $R -o $O/view-iso-back-right.png  $board >/dev/null 2>&1 &
wait || exit 1

python3 - "$O" <<'PY'
import sys
from PIL import Image
O=sys.argv[1]+'/'
names=['top','bottom','front','back','left','right','iso-front-left','iso-front-right','iso-back-left','iso-back-right']
ims=[Image.open(O+'view-%s.png'%n).convert('RGB').resize((1000,650)) for n in names]
sheet=Image.new('RGB',(2000,650*5))
for i,im in enumerate(ims): sheet.paste(im,((i%2)*1000,(i//2)*650))
sheet.save(O+'contact.png')
PY
