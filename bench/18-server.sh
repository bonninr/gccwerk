#!/bin/bash
# Everything on a rented server: sources, stock GCC, patched compiler, server program, then the comparison.
# Usage: 18-server.sh build|compare. Takes the lock of the machine for each step, and lets it go in between.
set -eo pipefail
export W=${W:-/root/gccplus} J=${J:-42}; H=$(dirname "$(readlink -f "$0")"); mkdir -p $W/log $W/cand
locked() { echo "$(date +%T) $*"; flock /root/w/busy "$@"; }
get() { [ -d $W/cand/$1 ] || { git init -q $W/cand/$1; git -C $W/cand/$1 fetch -q --depth 1 https://github.com/$2 $3; git -C $W/cand/$1 checkout -q FETCH_HEAD; }; }
case $1 in
  build) bash $H/01-setup.sh; get jolt jrouwe/JoltPhysics ${JOLT:-master}; get bullet bulletphysics/bullet3 ${BULLET:-master}; bash $H/15-get-ftlc.sh
    [ -x $W/stock/bin/g++ ] || locked bash $H/02-build-gcc.sh stock
    bash $H/06-apply.sh; locked bash $H/04-build-dev.sh
    g++-14 -std=c++20 -O2 -o $W/gccplus $H/../src/gccplus.cc ;;
  compare) for p in bullet jolt; do locked python3 $H/17-projects.py $p 3 -O0; done
    locked bash $H/03-rocksdb.sh stock; locked bash $H/03-rocksdb.sh gccplus -fresh ;;
esac
