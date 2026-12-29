#!/bin/sh
# Installs what build.sh needs in a container and runs it. With TRIPLET, for another processor
set -eu
if command -v dnf > /dev/null; then
  dnf install -y -q epel-release > /dev/null
  dnf install -y -q gcc-toolset-14-gcc-c++ gcc-toolset-14-binutils ccache tar xz bzip2 make m4 python3 diffutils findutils file > /dev/null
  command -v curl > /dev/null || dnf install -y -q curl > /dev/null # some images have a small one that excludes it
  PATH=/opt/rh/gcc-toolset-14/root/usr/bin:$PATH
elif command -v apk > /dev/null; then
  apk add -q bash g++ binutils ccache curl tar xz bzip2 make m4 python3 coreutils diffutils findutils file linux-headers
else
  export DEBIAN_FRONTEND=noninteractive CROSS_VERSION=-14 CC=gcc-14 CXX=g++-14
  apt-get update -qq
  apt-get install -y -qq g++-14 "g++-14-$(echo "$TRIPLET" | tr _ -)" ccache curl ca-certificates xz-utils bzip2 make m4 python3 file > /dev/null
fi
exec bash build.sh --prefix /opt/gccwerk --work /tmp/work --package out ${TRIPLET:+--host "$TRIPLET"}
