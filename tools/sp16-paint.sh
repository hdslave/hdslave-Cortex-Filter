#!/bin/sh
# What the SP-16 editor's paints cost, counted rather than timed: guest instructions of the ARMv7 object under qemu-arm
# as a Cortex-A9, in the SP-16 toolchain image and against its glibc 2.13 sysroot. That sysroot's libm does its
# arithmetic in software, so C library calls weigh more here than they may on a unit; `profile` shows how much of a
# paint is inside the library. Nothing here is a time on a unit.
#   tools/sp16-paint.sh           instructions and pixels per paint, by scenario; pictures in build/sp16-paint/
#   tools/sp16-paint.sh profile   the same with each scenario's costliest functions and its C library calls
#   tools/sp16-paint.sh verify    every partial paint against its dirty rectangles and against a twin painted whole
#   tools/sp16-paint.sh check     the counter itself, on a loop of known length
#   tools/sp16-paint.sh hashes    a hash of every measured paint and picture, to compare two trees
# SRC=other/tree measures that tree's source with this tree's driver. CORTEX_FP_MODE=ftz plays the sound in the
# thread mode DriftOS's audio thread runs in.
set -eu
cd "$(dirname "$0")/.."
CONTEXT=${DOCKER_CONTEXT:-colima-melodee}
IMAGE=${SP16_IMAGE:-sp16-toolchain:gcc11-egl}
exec docker --context "$CONTEXT" run --rm -e SRC -e CORTEX_FP_MODE -v "$PWD:/work" -w /work "$IMAGE" sh tools/sp16-paint/run.sh "${1:-table}"
