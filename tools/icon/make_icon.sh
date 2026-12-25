#!/usr/bin/env bash
# Regenera cia/icon.png (48x48) desde icon.svg. Requiere rsvg-convert e ImageMagick o GraphicsMagick.
set -e
cd "$(dirname "${BASH_SOURCE[0]}")"
TMP="$(mktemp --suffix=.png)"
trap 'rm -f "$TMP"' EXIT
rsvg-convert -w 768 -h 768 icon.svg -o "$TMP"
convert "$TMP" -filter Lanczos -resize 48x48 +matte PNG24:../../cia/icon.png
