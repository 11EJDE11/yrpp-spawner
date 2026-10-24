#!/bin/bash
# Removes SYNC dumps from both game folders once trial.sh has copied them into runs/<name>.
cd "$(dirname "$0")"; out=runs/$1
G="/e/Red Alert 2/game - Copy - Copy - Copy/Game"; R='//desktop-9k4ghj3/Users/SMALL/Desktop/RA3'
for f in "$G"/SYNC*.TXT; do [ -f "$f" ] && cmp -s "$f" "$out/$(basename "$f")" && rm "$f"; done
for f in "$R"/SYNC*.TXT; do [ -f "$f" ] && cmp -s "$f" "$out/remote.$(basename "$f")" && rm "$f"; done
echo "left here: $(ls "$G"/SYNC*.TXT 2>/dev/null | wc -l), there: $(ls "$R"/SYNC*.TXT 2>/dev/null | wc -l)"
