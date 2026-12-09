#!/bin/bash
# build + render sheets:  rs.sh
set -e
cd /home/claude/proj/gen && python3 build_all.py
cd /home/claude/proj/rp2350-pi-console && rm -rf /tmp/svg && kicad-cli sch export svg -o /tmp/svg rp2350-pi-console.kicad_sch >/dev/null 2>&1
cd /tmp/svg && for f in *.svg; do python3 /home/claude/proj/gen/render.py "$f" "${f%.svg}.png" 4200; done; ls /tmp/svg/*.png
