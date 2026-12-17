#!/bin/bash
set -e
find android -name "strings.xml" -exec sed -i 's/>PPSSPP</>Shiny PSP</g; s/>PPSSPP Gold</>Shiny PSP</g' {} +
if [ -f shiny_psp_icon.png ]; then
  for d in android/app/src/main/res/mipmap-*; do
    [ -d "$d" ] && cp shiny_psp_icon.png "$d/ic_launcher.png" || true
  done
fi
echo "Rebranded to Shiny PSP"
