#!/bin/sh
# Inside sp16-toolchain:gcc11-egl, from the repository root (tools/sp16-paint.sh runs it there).
set -eu
MODE=${1:-table}
T=tools/sp16-paint
O=build/sp16-paint
SRC=${SRC:-.}
case "$MODE" in
    table|profile|verify|check|hashes) ;;
    *) echo "usage: tools/sp16-paint.sh [table|profile|verify|check|hashes]" >&2; exit 2 ;;
esac
mkdir -p $O
[ $O/insncount.so -nt $T/insncount.c ] || gcc -O2 -shared -fPIC -o $O/insncount.so $T/insncount.c
if [ "$MODE" = check ]; then
    # The counter on a loop of known length: 6 instructions a turn as this compiler builds it at -O1, so the two
    # windows between the three marks hold 6 N + 10 and 12 N + 10.
    arm-linux-gnueabi-gcc -O1 -march=armv7-a -no-pie -o $O/check $T/check.c
    M=$(arm-linux-gnueabi-nm $O/check | grep " audit_mark$" | cut -d" " -f1)
    for n in 1000 5000; do
        qemu-arm -cpu cortex-a9 -L /opt/sp16/sysroot -plugin $O/insncount.so,mark=0x$M,out=$O/check.txt $O/check $n
        set -- $(grep "^M" $O/check.txt | cut -d" " -f2)
        echo "N = $n: $(($2 - $1)) and $(($3 - $2)) instructions between marks (expected $((6 * n + 10)) and $((12 * n + 10)))"
        if [ $(($2 - $1)) != $((6 * n + 10)) ] || [ $(($3 - $2)) != $((12 * n + 10)) ]; then
            echo "the counter does not count this loop right" >&2
            exit 1
        fi
    done
    exit 0
fi
# The unit's object exactly as the Makefile of the measured tree builds it (SRC, this tree unless given), only kept
# with its symbols for the report: the Makefile's own command with -s swapped for -g.
build=$(cd "$SRC" && make -n -B OUT=sp16-paint-object sp16 | grep "src/cortex.cpp")
case "$build" in
    *" -shared -s "*) ;;
    *) echo "the Makefile's sp16 link line has changed: run.sh no longer knows how to keep its symbols" >&2; exit 1 ;;
esac
(cd "$SRC" && mkdir -p sp16-paint-object/sp16 && eval "$(printf '%s' "$build" | sed 's/ -shared -s / -shared -g /')")
mv "$SRC/sp16-paint-object/sp16/CortexFilter.clap" $O/CortexFilter.clap
rmdir "$SRC/sp16-paint-object/sp16" "$SRC/sp16-paint-object"
arm-linux-gnueabi-g++ -std=c++17 -O2 -Wall -Wextra -Ithird_party/clap/include -Ithird_party/sp16plugins -Wno-psabi \
    -Wno-unused-function $T/paints.cpp -static-libstdc++ -static-libgcc -ldl -no-pie -g -o $O/paints
if [ "$MODE" = verify ]; then
    status=0
    qemu-arm -cpu cortex-a9 -L /opt/sp16/sysroot $O/paints $O/CortexFilter.clap $O verify > $O/verify.txt || status=$?
    grep -E "^(verify|UNEQUAL|OUTSIDE|paints|FAIL)" $O/verify.txt || true
    exit $status
fi
M=$(arm-linux-gnueabi-nm $O/paints | grep " audit_mark$" | cut -d" " -f1)
qemu-arm -cpu cortex-a9 -L /opt/sp16/sysroot -plugin $O/insncount.so,mark=0x$M,out=$O/prof.txt \
    $O/paints $O/CortexFilter.clap $O shots > $O/log.txt
if [ "$MODE" = hashes ]; then
    # Every measured paint and every picture with the hash of its pixels: two trees paint alike when these match.
    grep -E "^(FRAME|PNG)" $O/log.txt
    exit 0
fi
arm-linux-gnueabi-nm -n --defined-only -C $O/CortexFilter.clap > $O/clap.nm
arm-linux-gnueabi-nm -n --defined-only -C $O/paints > $O/audit.nm
for lib in libm libc; do
    f=$(grep "^BASE $lib " $O/log.txt | cut -d" " -f4)
    [ -f "$f" ] || f=/opt/sp16/sysroot$f
    arm-linux-gnueabi-nm -n -S -D --defined-only $f > $O/$lib.nm
done
if [ "$MODE" = profile ]; then
    python3 $T/report.py $O 14
    echo
    echo "C library calls per paint (the marks' own printing taken off):"
    python3 $T/calls.py $O
else
    python3 $T/report.py $O
fi
