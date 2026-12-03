#!/bin/sh
set -eu

if [ "$#" -ne 3 ]; then
    echo "Usage: $0 <sp16plugins checkout> <built SP-16 CLAP> <output ZIP>" >&2
    exit 2
fi
case "$3" in
    *.zip) ;;
    *) echo "Output must have a .zip extension" >&2; exit 2 ;;
esac

repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
trap 'exit 1' HUP INT TERM
mkdir -p "$stage/docs/licenses"

cp "$2" "$stage/CortexFilter.clap"
cp "$repo/README.md" "$stage/docs/"
cp "$repo"/licenses/*.txt "$stage/docs/licenses/"
cp "$repo/LICENSE.txt" "$stage/docs/licenses/LICENSE-hdslave-plugin.txt"
cp "$repo/third_party/clap/LICENSE" "$stage/docs/licenses/MIT-CLAP.txt"

cat > "$stage/docs/INSTALL.txt" <<'EOF'
Unzip this archive at the root of the USB stick you use to start the SP-16 app.
The shared plug-in file is Plugins/CortexFilter.clap.
EOF

sh "$1/template/package.sh" --name "hdslave Cortex Filter" "$stage/CortexFilter.clap" "$stage/docs" "$3"
