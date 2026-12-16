#!/bin/sh
# Draws the documentation's pictures again from the plug-in as it is now: the SP-16 animations at the top of the README
# and the annotated control guides for both devices. Run it after a change to either page, and after a version change.
#   tools/docs-pictures.sh
# The pages are drawn by the built plug-in itself in Melodee's build image (tools/docs-pictures/pages.cpp). The guides'
# words are read from their own README tables, and their version from src/params.h (tools/docs-pictures/sheets.py, which
# says what it needs on the Mac). The MPC and desktop animations are screen captures: this does not make those.
set -eu
cd "$(dirname "$0")/.."
CONTEXT=${DOCKER_CONTEXT:-colima-melodee}
O=build/docs-pictures
mkdir -p "$O"
rm -f "$O"/*.png
docker --context "$CONTEXT" run --rm --platform linux/arm64 -v "$PWD:/work" -w /work melodee-builder sh -ec "
    make -s build/CortexFilter.clap
    g++ -std=c++17 -O2 -Wall -Wextra -Wno-unused-function -Ithird_party/clap/include -Ithird_party/sp16plugins tools/docs-pictures/pages.cpp -ldl -o $O/pages
    $O/pages build/CortexFilter.clap $O"
img2webp -loop 0 -min_size -lossless -q 100 -m 6 -d 50 "$O"/sp16-long-*.png -o docs/cortex-sp16.webp >/dev/null
img2webp -loop 0 -min_size -lossless -q 100 -m 6 -d 50 "$O"/sp16-short-*.png -o docs/cortex-sp16-loop.webp >/dev/null
python3 tools/docs-pictures/sheets.py "$O"
ls -l docs/cortex-sp16.webp docs/cortex-sp16-loop.webp
