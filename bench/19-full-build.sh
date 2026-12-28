#!/bin/bash
# Where the time of a full build of Jolt Physics goes. Usage: 19-full-build.sh [cc1plus ...]
W=${W:-/root/gccplus}; export PATH=$W/stock/bin:$PATH LD_LIBRARY_PATH=$W/stock/lib64 GCCPLUS_TIMES=1; cd $W/cand/jolt || exit 1
F="-std=c++17 -I. -IUnitTests -DJPH_OBJECT_STREAM -mavx2 -mbmi -mpopcnt -mlzcnt -mf16c -mfma -O0 -w"
for c in "${@:-$W/b-dev/gcc/cc1plus}"; do
  export GCCPLUS_CC1=$c; G() { $W/gccplus -v "$@" -objdir $W/oj -o $W/appj -- $F $(find Jolt UnitTests -name '*.cpp' | sort) -lpthread; }
  G -fresh > /tmp/full 2>&1; echo "== $c"; grep -E '^layer|^[0-9]+ files' /tmp/full
  grep '^times' /tmp/full | awk '{p+=$3; t+=$7; c+=$9; w+=$11; k+=$14; g+=$17} END {printf "CPU: parse %.1f, templates and analysis %.1f, code %.1f s; %d functions written, %d shared kept, %d left to others\n", p/1000, t/1000, c/1000, w, k, g}'
  G -stop > /dev/null 2>&1; $W/appj "-tc=*Vec*,*Mat44*" | tail -1
done
