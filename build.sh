#!/bin/sh
# build recompiled game runtime: ./build.sh  (needs gen/ from tools/armrecomp.py)
cd "$(dirname "$0")"
B=build; EXTRA=""
if [ "$TRACE" = 1 ]; then B=build_trace; EXTRA="-DRT_TRACE"; fi
mkdir -p $B
J=4
for f in gen/code_*.c gen/functab.c rt/*.c; do
  o=$B/$(basename $f .c).o
  if [ ! -f $o ] || [ $f -nt $o ] || [ rt/rt.h -nt $o ] || [ rt/hle.h -nt $o ] || [ rt/hle_names.h -nt $o ]; then
    echo "gcc $f"; gcc -O1 -g0 $EXTRA -c -Igen -Irt $f -o $o &
    while [ $(jobs -r | wc -l) -ge $J ]; do sleep 0.2; done
  fi
done
wait
windres res/icon.rc -O coff -o $B/icon.res && gcc $B/*.o $B/icon.res -o $B/sewershark.exe -mwindows -lgdi32 -luser32 -lwinmm -lcomdlg32 -lole32 -luuid -ldwmapi && echo built
