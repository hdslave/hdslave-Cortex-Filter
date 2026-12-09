#!/bin/sh
# Inside sp16-toolchain:gcc11-egl, from the repository root (tools/sp16-audio.sh runs it there). SP16_SYSROOT names
# another root for the guest's C library than the toolchain's, SP16_AUDIO_OUT another folder than build/sp16-audio.
set -eu
MODE=${1:-table}
[ $# -gt 0 ] && shift
T=tools/sp16-audio
O=${SP16_AUDIO_OUT:-build/sp16-audio}
SECONDS_RUN=${SECONDS_RUN:-2}
FP_MODE=${FP_MODE:-ftz}
QEMU="$(command -v qemu-arm) -cpu cortex-a9 -L ${SP16_SYSROOT:-/opt/sp16/sysroot}"
case "$MODE" in
    table|quick|profile|check) ;;
    *) echo "usage: tools/sp16-audio.sh [table|quick|profile|check] ..." >&2; exit 2 ;;
esac
mkdir -p $O/run
[ $O/probe.so -nt $T/probe.c ] || gcc -O2 -Wall -Wextra -shared -fPIC -o $O/probe.so $T/probe.c
marks () {
    arm-linux-gnueabi-nm "$1" | awk '$3 == "bench_begin" { b = $1 } $3 == "bench_end" { e = $1 } END { if (! b || ! e) exit 1; print "begin=" b ",end=" e }'
}

if [ "$MODE" = check ]; then
    arm-linux-gnueabi-gcc -O1 -march=armv7-a -no-pie -o $O/check $T/check.c
    for mode in count model; do
        for n in 100 300; do
            $QEMU -plugin $O/probe.so,mode=$mode,$(marks $O/check),out=$O/check-$mode-$n.txt $O/check $n
        done
    done
    python3 $T/report.py check $O
    exit 0
fi

arm-linux-gnueabi-g++ -std=c++17 -O2 -Wall -Wextra -Wno-psabi -march=armv7-a -Ithird_party/clap/include -Ithird_party/sp16plugins -Isrc \
    $T/callbacks.cpp -static-libstdc++ -static-libgcc -ldl -no-pie -o $O/callbacks
[ -f $O/run/signal.f32 ] || $QEMU $O/callbacks --signal $O/run/signal.f32 4
MARKS=$(marks $O/callbacks)

# One object through one scene: its rows in $O/<label>/<layout>-<scene>.txt. Every object is run from the same guest
# path, with nothing in the guest's environment but the padding that makes the layout.
play () { # label clap scene mode layout [extra plug-in arguments]
    label=$1 clap=$2 scene=$3 mode=$4 layout=$5 extra=${6:-}
    mkdir -p $O/$label
    cp -- "$clap" $O/run/CortexFilter.clap
    case "$layout" in
        short) pad=cortex ;;
        long) pad=cortex-with-a-second-guest-stack-alignment-for-the-matched-callback-comparison ;;
    esac
    (cd $O/run && env -i LAYOUT="$pad" $QEMU -plugin ../probe.so,mode=$mode,$MARKS,out=../$label/$layout-$scene.txt$extra \
        ../callbacks ./CortexFilter.clap "$scene" "$SECONDS_RUN" "$FP_MODE") > $O/$label/$layout-$scene.log
}

if [ "$MODE" = profile ]; then
    # The unit's object as the Makefile builds it, only kept with its symbols: the Makefile's own command with -s
    # swapped for -g.
    scene=${1:-distort}
    build=$(make -n -B OUT=sp16-audio-object sp16 | grep "src/cortex.cpp")
    case "$build" in
        *" -shared -s "*) ;;
        *) echo "the Makefile's sp16 link line has changed: run.sh no longer knows how to keep its symbols" >&2; exit 1 ;;
    esac
    mkdir -p sp16-audio-object/sp16 && eval "$(printf '%s' "$build" | sed 's/ -shared -s / -shared -g /')"
    mv sp16-audio-object/sp16/CortexFilter.clap $O/symbols.clap
    rmdir sp16-audio-object/sp16 sp16-audio-object
    play symbols $O/symbols.clap "$scene" model short ",at=${AT:-1000}"
    arm-linux-gnueabi-nm -n --defined-only -C -S $O/symbols.clap > $O/symbols.nm
    python3 $T/report.py profile $O/symbols "$scene" $O/symbols.clap $O/symbols.nm
    exit 0
fi

# The objects: those given (the first is the one the others are compared with), else this tree's, built here.
if [ $# -eq 0 ] || [ "${1#*.clap}" = "$1" ]; then
    make -s sp16
    set -- build/sp16/CortexFilter.clap "$@"
fi
claps=
while [ $# -gt 0 ] && [ "${1#*.clap}" != "$1" ]; do
    claps="$claps $1"
    shift
done
scenes=${*:-$($QEMU $O/callbacks x --list)}
labels=
for clap in $claps; do
    label=$(sha256sum "$clap" | cut -c1-12)
    labels="$labels $label"
    for scene in $scenes; do
        if [ "$MODE" = quick ]; then
            play $label "$clap" "$scene" count short
        else
            play $label "$clap" "$scene" model short
            play $label "$clap" "$scene" model long
        fi
    done
done
python3 $T/report.py $MODE $O $labels -- $scenes
