#!/bin/bash
# render board layers to PNG: pcbview.sh out.png [layers] [width]
cd /home/claude/proj/rp2350-pi-console
L=${2:-F.Cu,F.SilkS,Edge.Cuts,F.Courtyard,F.Fab}
rm -f /tmp/pcbview.svg
kicad-cli pcb export svg --layers "$L" --mode-single --page-size-mode 2 --exclude-drawing-sheet -o /tmp/pcbview.svg rp2350-pi-console.kicad_pcb >/dev/null 2>&1
python3 /home/claude/proj/gen/render.py /tmp/pcbview.svg "$1" ${3:-2600}
