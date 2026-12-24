#!/bin/sh
# The SP-16 release ZIP, whose contents are dragged into the stick's Plugins folder: CortexFilter.clap and
# CortexFilter/docs/ (the control guide and its pictures, the plug-in licence and every licence of what the build holds).
# The sp16plugins packager makes it and checks that the .clap is a 32-bit ARM ELF file.
#   tools/package-sp16.sh <sp16plugins checkout> [<unit .clap> [<output.zip>]]
# Without them: build/sp16/CortexFilter.clap, into build/CortexFilter-<version>-SP-16.zip.
set -eu
if [ "$#" -lt 1 ] || [ "$#" -gt 3 ]; then
    echo "Usage: $0 <sp16plugins checkout> [<unit .clap> [<output.zip>]]" >&2
    exit 2
fi
repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
version=$(sed -n 's/^#define CORTEX_VERSION "\(.*\)"$/\1/p' "$repo/src/params.h")
clap=${2:-$repo/build/sp16/CortexFilter.clap}
out=${3:-$repo/build/CortexFilter-$version-SP-16.zip}
if [ "$(basename -- "$out")" != "CortexFilter-$version-SP-16.zip" ]; then
    echo "Name the ZIP CortexFilter-$version-SP-16.zip" >&2
    exit 2
fi
guide=$repo/docs/control-guides/sp16
[ -n "$version" ] && LC_ALL=C grep -aFq "$version" "$clap" || { echo "$clap is not version $version: build it again" >&2; exit 1; }
grep -Fq "$version" "$guide/README.md" || { echo "The SP-16 guide does not say $version" >&2; exit 1; }
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
trap 'exit 1' HUP INT TERM
mkdir -p "$stage/docs/licenses"
cp "$clap" "$stage/CortexFilter.clap"
cp "$guide"/*.webp "$stage/docs/"
sed 's|(../../../README.md)|(https://github.com/hdslave/hdslave-Cortex-Filter)|' "$guide/README.md" > "$stage/docs/README.md"
# The unit's build has no Melodee page: that header's licence and that page's font stay out.
cp "$repo"/licenses/*.txt "$stage/docs/licenses/"
rm "$stage/docs/licenses/MIT-melodee-screen.txt" "$stage/docs/licenses/OFL-departure-mono.txt"
cp "$repo/LICENSE.txt" "$stage/docs/licenses/LICENSE-hdslave-plugin.txt"
cp "$repo/third_party/clap/LICENSE" "$stage/docs/licenses/MIT-CLAP.txt"
cat > "$stage/docs/INSTALL.txt" <<TEXT
hdslave Cortex Filter $version for SP-16

1. Unzip this file on your computer.
2. On the USB stick you start DriftOS from, open the Plugins folder. If the
   stick has none, make it at the root of the stick.
3. Drag these two into the Plugins folder:
     CortexFilter.clap
     CortexFilter   (a folder: this file, the guide and the licenses are in it)
   If the computer asks, replace the older copies of these two.
4. Eject the stick before you pull it out.

Add hdslave Cortex Filter to a track's, a send's or the master's effects. README.md is the guide to its controls.

Older releases kept the guide in PluginDocs/hdslave Cortex Filter-docs on the
stick. You can delete that folder.
TEXT
# Nothing of another device's (SPEC 2.5): not in the binary, not in the text.
if LC_ALL=C grep -aEq 'melodee\.screen|sample\.screen|pad_layout' "$stage/CortexFilter.clap" \
    || LC_ALL=C grep -aiE 'mpc|melodee|akai' "$stage"/docs/*.md "$stage"/docs/*.txt; then
    echo "The SP-16 ZIP would carry another device's screen or text" >&2
    exit 1
fi
sh "$1/template/package.sh" "$stage/CortexFilter.clap" "$stage/docs" "$out"
