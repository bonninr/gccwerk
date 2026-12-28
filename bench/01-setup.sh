#!/bin/bash
# Packages, GCC 16.2.0 and RocksDB 10.10.1 sources in /root/gccplus
set -eo pipefail
export DEBIAN_FRONTEND=noninteractive; W=${W:-/root/gccplus}; mkdir -p $W/src $W/log; cd $W
apt-get update -qq
apt-get install -y -qq build-essential g++-14 flex bison texinfo libgmp-dev libmpfr-dev libmpc-dev libisl-dev zlib1g-dev libzstd-dev \
  mold ninja-build cmake git curl ca-certificates xz-utils python3 gdb time libgflags-dev > log/apt 2>&1
cd src
[ -d gcc ] || { curl -sSfLO https://ftp.gnu.org/gnu/gcc/gcc-16.2.0/gcc-16.2.0.tar.xz; tar xf gcc-16.2.0.tar.xz; mv gcc-16.2.0 gcc; }
[ -d gcc.orig ] || cp -r --reflink=auto gcc gcc.orig
[ -d rocksdb ] || git clone -q --depth 1 -b v10.10.1 https://github.com/facebook/rocksdb
g++-14 --version | head -1; mold --version; du -sh gcc rocksdb
