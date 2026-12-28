#!/bin/bash
# Usage: 02-build-gcc.sh NAME [SOURCE] - release build of cc1plus and libstdc++, no bootstrap, installed in /root/gccplus/NAME
set -eo pipefail
W=${W:-/root/gccplus}; n=$1 s=${2:-$W/src/gcc.orig}; mkdir -p $W/b-$n; cd $W/b-$n
[ -f Makefile ] || CC=gcc-14 CXX=g++-14 CFLAGS="-O2 -march=x86-64-v3" CXXFLAGS="-O2 -march=x86-64-v3" $s/configure --prefix=$W/$n --enable-languages=c,c++ \
  --disable-bootstrap --disable-multilib --enable-checking=release --disable-nls --disable-libsanitizer --disable-libvtv --with-system-zlib > $W/log/conf-$n 2>&1
make -j${J:-7} > $W/log/make-$n 2>&1 || { grep -m5 -B2 -A5 'error' $W/log/make-$n; exit 1; }
make install-strip > $W/log/inst-$n 2>&1; $W/$n/bin/g++ --version | head -1
