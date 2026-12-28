#!/bin/bash
# Wall-clock steps of one function edit. Usage: 13-timeline.sh FILE FUNCTION-START
W=${W:-/root/gccplus}; H=$(dirname "$(readlink -f "$0")"); cd $W/src/rocksdb; export GCCPLUS_TIMES=1; f=${1:-util/coding.cc}; export AT="${2:-const char* GetVarint32PtrFallback(}"
cp -p $f /tmp/tl.was; trap 'cp -p /tmp/tl.was $f' EXIT
awk 'BEGIN{a=ENVIRON["AT"]} {print} !d && index($0,a)==1 {s=1} s && /{$/ {print "  { static volatile int gccplus_edit; gccplus_edit = gccplus_edit + 1; }"; s=0; d=1}' /tmp/tl.was > $f
s=$(cut -d' ' -f1 /proc/uptime); bash $H/03-rocksdb.sh gccplus > /tmp/tl 2>&1
grep '^at' /tmp/tl | sort -k2n | awk '{if(p) printf "%6.0f ms  ", ($2-p)*1000; else printf "           "; p=$2; $1=$2=""; print}'; grep -E '^times|^exit|files' /tmp/tl
