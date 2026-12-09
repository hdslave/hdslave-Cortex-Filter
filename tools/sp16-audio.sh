#!/bin/sh
# What the unit's object costs to play, counted rather than timed: guest instructions of every process call, and a
# model of the Cortex-A9's two L1 caches, under qemu-arm in the SP-16 toolchain image, the plug-in called the way
# DriftOS calls an insert effect (44.1 kHz, 64 frames). Nothing here is a time on a unit, and a unit's caches also
# hold whatever else the sampler runs.
#   tools/sp16-audio.sh [table] [A.clap [B.clap]] [SCENE...]   instructions and cache lines per callback, by scene
#   tools/sp16-audio.sh quick [A.clap [B.clap]] [SCENE...]     instructions only (fast)
#   tools/sp16-audio.sh profile [SCENE]                        this tree's costliest functions and the lines it touches
#   tools/sp16-audio.sh check                                  the probe itself, on code of known cost
# With no object named, this tree's is built and measured. With two, the second is compared with the first, and the
# run fails unless both give the same sound in every scene. SECONDS_RUN=4 plays each scene for longer than 2 s.
# FP_MODE sets the thread's floating-point mode: ftz (the default) as DriftOS sets its audio thread, in which the
# engine takes its NEON step; plain as a thread starts, in which it keeps to the scalar one. (rz rounds towards zero,
# to see that the scalar step is kept there too; the sysroot's C library does its arithmetic in software and does not
# follow that mode, so two objects are not to be compared in it.)
set -eu
cd "$(dirname "$0")/.."
CONTEXT=${DOCKER_CONTEXT:-colima}
IMAGE=${SP16_IMAGE:-sp16-toolchain:gcc11-egl}
exec docker --context "$CONTEXT" run --rm -e SECONDS_RUN -e FP_MODE -e AT -e LINES -v "$PWD:/work" -w /work "$IMAGE" sh tools/sp16-audio/run.sh "$@"
