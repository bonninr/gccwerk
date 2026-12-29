#!/bin/bash
# The patched cc1plus, from a copy of the stock build so that only changed files compile
set -e
W=${W:-/root/gccplus}; H=$(cd "$(dirname "$0")/.." && pwd); cd $W
if [ ! -d b-dev ]; then
  mkdir -p b-dev.new; for d in b-stock/*; do case $d in */x86_64*) ;; *) cp -a $d b-dev.new/ ;; esac; done # without the target libraries
  grep -rlI --include=Makefile --include='*.Po' --include=config.status --include='*.mk' 'gcc\.orig' b-dev.new/gcc b-dev.new/lib* 2> /dev/null | xargs -r sed -i 's|src/gcc\.orig|src/gcc|g; s|/b-stock|/b-dev|g'
  mv b-dev.new b-dev
  (cd src/gcc && diff -rq ../gcc.orig . | sed -n 's/^Files .* and \(.*\) differ$/\1/p' | xargs touch) # newer than the stock objects
  rm -f b-dev/gcc/cp/resident.o
fi
for f in resident.cc resident.h resident-memory.cc; do cmp -s $H/src/gcc/$f src/gcc/gcc/cp/$f || cp $H/src/gcc/$f src/gcc/gcc/cp/$f; done
make -C b-dev/libcpp -j${J:-8} CFLAGS='-O2 -march=x86-64-v3' CXXFLAGS='-O2 -march=x86-64-v3' all > log/dev-cpp 2>&1 || { tail -20 log/dev-cpp; exit 1; }
make -C b-dev/gcc -j${J:-8} CFLAGS='-O2 -march=x86-64-v3' CXXFLAGS='-O2 -march=x86-64-v3' cc1plus > log/dev 2>&1 || { grep -E -m8 'error:|undefined reference' log/dev | cut -c1-300 || tail -20 log/dev; exit 1; }
mkdir -p plus; ls -la b-dev/gcc/cc1plus
