#!/bin/bash
# Where the time of one file goes, stock GCC and a compiler forked by gccplus. Usage: 08-profile.sh FILE
W=${W:-/root/gccplus}; H=$(dirname "$(readlink -f "$0")"); cd $W/src/rocksdb; f=${1:-db/db_impl/db_impl.cc}
P=$(ls /usr/lib/linux-tools/*/perf | head -1)
cp -p $f /tmp/prof.was; trap 'cp -p /tmp/prof.was $f' EXIT
echo 'static int gccplus_edit() { return 1; } int gccplus_use = gccplus_edit();' >> $f
$P record -e cpu-clock -F 499 -a -g -o /tmp/perf.data -- bash $H/03-rocksdb.sh gccplus 2>&1 | grep files
$P report -i /tmp/perf.data --no-children -g none --sort comm,dso 2> /dev/null | grep -v '^#' | grep -v swapper | grep . | head -12
echo; $P report -i /tmp/perf.data --no-children -g none --comm cc1plus --sort symbol 2> /dev/null | grep -v '^#' | grep . | head -45
