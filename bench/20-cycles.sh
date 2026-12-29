#!/bin/bash
# Processor cycles of a full build, which depend less on other work of the machine than times do.
# Usage: 20-cycles.sh PROJECT cc1plus ... (jolt, bullet or rocksdb; ROUNDS=2)
W=${W:-/root/gccplus}; export PATH=$W/stock/bin:$PATH LD_LIBRARY_PATH=$W/stock/lib64; p=$1; shift; H=$(dirname "$(readlink -f "$0")")
[ $p = rocksdb ] && cd $W/src/rocksdb || cd $W/cand/$p || exit 1
P=$(ls /usr/lib/linux-tools/*/perf | head -1)
case $p in
  jolt) F="-std=c++17 -I. -IUnitTests -DJPH_OBJECT_STREAM -mavx2 -mbmi -mpopcnt -mlzcnt -mf16c -mfma -O0 -w"; S=$(find Jolt UnitTests -name '*.cpp' | sort) ;;
  bullet) F="-std=c++17 -Isrc -O0 -w"; S=$(find src/LinearMath src/BulletCollision src/BulletDynamics -name '*.cpp' | sort) ;;
  rocksdb) S="$(bash $H/03-rocksdb.sh files)"; F="$(bash $H/03-rocksdb.sh flags)" ;;
esac
for r in $(seq ${ROUNDS:-2}); do for c in "$@"; do
  rm -rf $W/o-cycles
  GCCPLUS_CC1=$c $P stat -x, -e cycles:u,cycles:k,instructions:u,iTLB-load-misses,dTLB-load-misses,page-faults -o /tmp/stat -- $W/gccplus -once -v -objdir $W/o-cycles -o $W/o-cycles.so -- $F -fPIC -shared $S > /tmp/cycles.log 2>&1 || tail -5 /tmp/cycles.log
  awk -F, -v n="$(basename "$(dirname "$(dirname "$c")")")/$(basename $c)" '{v[$3]=$1} END {printf "%-24s user %6.1f  kernel %5.1f  sum %6.1f Gcycles; %6.1f Ginstr; iTLB %5.0f M, dTLB %5.0f M; faults %.2f M\n", n, v["cycles:u"]/1e9, v["cycles:k"]/1e9, (v["cycles:u"]+v["cycles:k"])/1e9, v["instructions:u"]/1e9, v["iTLB-load-misses"]/1e6, v["dTLB-load-misses"]/1e6, v["page-faults"]/1e6}' /tmp/stat
  grep -oE 'layers .*' /tmp/cycles.log | tail -1
  grep -c 'internal compiler error' /tmp/cycles.log | sed 's/^0$//; s/^[1-9].*/CRASHES: &/' | grep .
done; done
