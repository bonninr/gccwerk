#!/bin/bash
# Samples of the call stacks of one small compile with gdb-free tooling: perf with frame data. Usage: 09-phases.sh FILE
W=${W:-/root/gccplus}; H=$(dirname "$(readlink -f "$0")"); cd $W/src/rocksdb; f=${1:-util/coding.cc}
P=$(ls /usr/lib/linux-tools/*/perf | head -1); export GCCPLUS_TIMES=1
cp -p $f /tmp/prof.was; trap 'cp -p /tmp/prof.was $f' EXIT
sed -i "0,/^const char\* GetVarint32PtrFallback(/b;0,/{$/s/{$/{ { static volatile int e; e = e + 1; }/" $f
$P record -e cpu-clock -F 999 -a --call-graph dwarf,16384 -o /tmp/perf.data -- bash $H/03-rocksdb.sh gccplus 2>&1 | grep -E 'files|^times'
timeout 60 $P report -i /tmp/perf.data --children -g none --comm cc1plus --sort symbol 2> /dev/null | grep -v '^#' | grep . | sed 's/  *-  *-  *$//' | cut -c1-130 | head -${N:-60}
