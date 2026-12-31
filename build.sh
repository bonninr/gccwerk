#!/bin/bash
# Builds gccplus with its own GCC and linker, as a folder that can move
#
# Usage: ./build.sh [--prefix DIR] [--work DIR] [--host TRIPLET] [--package DIR] [--quick] [-j N]
#
# --prefix   Install folder (~/.local)
# --work     Build folder (./work)
# --host     Builds for another processor, such as riscv64-linux-gnu (docs/platforms.md)
# --package  Writes an archive with the install folder to DIR
# --quick    Leaves out the second and third build of the compiler, which make it about 10 % faster
set -euo pipefail
gcc=16.2.0 gcc_sum=c51c30ca7422d0cbecf504b2e0f33c3aca31e0f90a76b65217f465163fa6fa17b3f5de39e145c47e5bab90ac0ce7fff3b03c8d553ae36e01faaea5a50f8648d1
mold=3.1.0
mold_sums="aarch64-linux-musl a39868648870d046d0c1c4805c8003b5b6494e7c36bbf1dc2aa89408100e9240
aarch64-linux 0d909d590c4e4bdba49722cf7a6c5afabc1475823d27e5af677eb58bb8f4118e
loongarch64-linux 2dc07ccb3499a4ec874d5863a59387ee60ee4c5f913838b9798fd0728777727a
ppc64le-linux 0e25ecf5ec64f6345a27e14d208e3c673a49fcb683fa8d134bdbebb08f93cfc6
riscv64-linux 94b4cafd3ea84bce8a6012c6b26bf4194f6410ba43efe9b64d6a4e85a7566e5d
s390x-linux abc1fb25a820c33a69aaadfd57f14194ef4bf248333ac799fee5b3b06ecf6639
x86_64-linux-musl b94bd7ad9c89919b6831064a9f219ae3e8c2d8eb6f931382b70a28c941674661
x86_64-linux 9254744b9abdc64614d3a1fdd9b651344f5e41d2519e1a17dc41ff65a37bd76d"
here=$(cd "$(dirname "$0")" && pwd); prefix=$HOME/.local work=$here/work jobs=$(nproc) host= package= quick=
abseil=20260817.0 abseil_sum=f7e05179df39c45434cad433f5783840bb3788ef322976f9138bc6b72b3a107d
while [ $# -gt 0 ]; do
  case $1 in
    --prefix) prefix=$2; shift 2 ;;
    --work) work=$2; shift 2 ;;
    --host) host=$2; shift 2 ;;
    --package) package=$2; shift 2 ;;
    --quick) quick=1; shift ;;
    -j) jobs=$2; shift 2 ;;
    *) sed -n 2,10p "$0"; exit 2 ;;
  esac
done
version=$(cat "$here/VERSION")
say() { printf '\n== %s  %s\n' "$(date +%T)" "$*"; }
[ "$(uname -s)" = Linux ] || { echo "gccplus runs on Linux. See docs/platforms.md for other systems."; exit 1; }
for t in curl tar xz bzip2 make m4 python3; do command -v $t > /dev/null || { echo "missing: $t (docs/platforms.md lists the packages)"; exit 1; }; done
CC=${CC:-gcc} CXX=${CXX:-g++}
echo '#include <format>' | $CXX -std=c++20 -x c++ -fsyntax-only - 2> /dev/null || { echo "$CXX has no <format>: GCC 13 or newer is needed (set CC and CXX)"; exit 1; }
build=$($CXX -dumpmachine)
musl=; case ${host:-$build} in *musl*) musl=-musl ;; esac
cpu=${host:-$build}; cpu=${cpu%%-*}; case $cpu in powerpc64le) cpu=ppc64le ;; esac
name=$cpu-linux$musl
mold_sum=$(echo "$mold_sums" | awk -v n="$name" '$1 == n {print $2}')
[ -n "$mold_sum" ] || { echo "gccplus does not support $name"; exit 1; }
mkdir -p "$work" "$prefix"; work=$(cd "$work" && pwd) prefix=$(cd "$prefix" && pwd); own=$prefix/lib/gccwerk
[ -z "$package" ] || { mkdir -p "$package"; package=$(cd "$package" && pwd); }
cache=; ! command -v ccache > /dev/null || cache="ccache "

say "Sources"
cd "$work"
sum=$(cat "$here"/src/gcc/* | sha256sum | cut -d' ' -f1)
if [ "$(cat patched 2> /dev/null)" != "$sum" ]; then
  [ -f gcc-$gcc.tar.xz ] || { curl -sSfL --retry 3 -o gcc.part https://ftp.gnu.org/gnu/gcc/gcc-$gcc/gcc-$gcc.tar.xz && mv gcc.part gcc-$gcc.tar.xz; }
  echo "$gcc_sum  gcc-$gcc.tar.xz" | sha512sum -c - > /dev/null
  rm -rf gcc-$gcc; tar xf gcc-$gcc.tar.xz
  (cd gcc-$gcc && ./contrib/download_prerequisites --no-isl > "$work/prerequisites.log" 2>&1) || { tail "$work/prerequisites.log"; exit 1; }
  python3 "$here/src/gcc/apply.py" gcc-$gcc
  echo "$sum" > patched
fi

common=(--enable-languages=c,c++ --disable-bootstrap --disable-multilib --enable-checking=release --disable-nls --disable-lto --disable-plugin
  --disable-libsanitizer --disable-libcc1 --disable-libvtv --disable-libitm --disable-libquadmath --disable-libquadmath-support --disable-fixincludes
  --without-isl --without-zstd)
[ -n "$musl" ] || common+=(--enable-multiarch)
case $cpu in
  ppc64le) common+=(--with-cpu=power8 --with-long-double-128) ;;
  s390x) common+=(--with-arch=z13 --with-long-double-128) ;;
  riscv64) common+=(--with-arch=rv64gc --with-abi=lp64d) ;;
esac
configure() { # directory, options
  local d=$work/$1; shift
  mkdir -p "$d"; cd "$d"
  [ -f Makefile ] || "$work/gcc-$gcc/configure" "${common[@]}" "$@" CFLAGS=-O2 CXXFLAGS=-O2 LDFLAGS="-static-libstdc++ -static-libgcc" \
    > "$d.log" 2>&1 || { tail -20 "$d.log"; exit 1; }
}
build() { # directory, targets
  local d=$work/$1; shift
  make -C "$d" -j "$jobs" "$@" >> "$d.log" 2>&1 || { grep -m6 -B2 -A6 -E 'error:|\*\*\*|cannot find' "$d.log" || tail -30 "$d.log"; exit 1; }
}

rm -rf "$own"; mkdir -p "$own" "$prefix/bin"
if [ -z "$host" ]; then
  say "GCC"
  configure gcc-build --prefix="$own" CC="$cache$CC" CXX="$cache$CXX"
  build gcc-build
  build gcc-build install-strip
else
  # The Ubuntu packages have the C library of the other system in /usr/TRIPLET. The compiler looks for it in a system root.
  root=$work/root-$host cross=$work/cross-$host
  mkdir -p "$root/usr"; for d in include lib; do ln -sfn "/usr/$host/$d" "$root/usr/$d"; done
  ln -sfn "/usr/$host/lib" "$root/lib"; ln -sfn "/usr/$host/lib" "$root/lib64"; ln -sfn "/usr/$host/lib" "$root/usr/lib64"; ln -sfn "/usr/$host" "$root/usr/$host"
  say "GCC 1 of 2: from here to $host, for the libraries"
  configure cross-build-$host --prefix="$cross" --target="$host" --with-sysroot="$root" CC="$cache$CC" CXX="$cache$CXX"
  build cross-build-$host
  build cross-build-$host install-strip
  say "GCC 2 of 2: for $host"
  configure host-build-$host --prefix="$own" --build="$build" --host="$host" --target="$host" \
    CC="$cache$host-gcc${CROSS_VERSION-}" CXX="$cache$host-g++${CROSS_VERSION-}" CC_FOR_BUILD="$cache$CC" CXX_FOR_BUILD="$cache$CXX" \
    CC_FOR_TARGET="$cross/bin/$host-gcc" CXX_FOR_TARGET="$cross/bin/$host-g++"
  build host-build-$host all-gcc
  build host-build-$host install-strip-gcc
  cp -a "$cross/$host/include/." "$own/include/"
  for d in lib lib64; do [ ! -d "$cross/$host/$d" ] || [ -L "$cross/$host/$d" ] || { mkdir -p "$own/$d"; cp -a "$cross/$host/$d/." "$own/$d/"; }; done
  cp -a -n "$cross/lib/gcc/." "$own/lib/gcc/"
  # For RISC-V this GCC looks for libraries only in the folder of the target, and the one from here writes them to lib.
  [ $cpu != riscv64 ] || [ -e "$own/$host/lib" ] || { mkdir -p "$own/$host"; ln -s ../lib "$own/$host/lib"; }
  CXX=$host-g++${CROSS_VERSION-}
fi
rm -rf "$own"/share "$own"/libexec/gcc/*/*/install-tools "$own"/lib/gcc/*/*/install-tools; find "$own" -name '*.la' -delete

say "mold"
cd "$work"
archive=mold-$mold-$name.tar.gz
[ -f "$archive" ] || { curl -sSfL --retry 3 -o mold.part "https://github.com/rui314/mold/releases/download/v$mold/$archive" && mv mold.part "$archive"; }
echo "$mold_sum  $archive" | sha256sum -c - > /dev/null
tar xzf "$archive"; install -m 755 "mold-$mold-$name/bin/mold" "$own/bin/mold"

say "gccplus"
$CXX -std=c++20 -O2 -pthread -static-libstdc++ -static-libgcc -DGCCPLUS_VERSION="\"$version\"" -o "$prefix/bin/gccplus.new" "$here/src/gccplus.cc"
mv "$prefix/bin/gccplus.new" "$prefix/bin/gccplus"
# The compiler once more, optimised for what it does most: one that records, C++ sources to compile, and one that uses the record
again() { # flags
  local d=$work/gcc-build
  find "$d/gcc" -name '*.o' ! -path '*/build/*' -delete; rm -f "$d"/gcc/*.a "$d/gcc/cc1plus"; find "$d/libcpp" -name '*.[oa]' -delete
  local v=(CFLAGS="-O2 $*" CXXFLAGS="-O2 $*" LDFLAGS="-O2 $* -static-libstdc++ -static-libgcc" AR="${CC/%gcc*/gcc-ar${CC##*gcc}}" RANLIB="${CC/%gcc*/gcc-ranlib${CC##*gcc}}")
  build gcc-build/libcpp "${v[@]}" all
  build gcc-build/gcc "${v[@]}" cc1plus
}
if [ -z "$host$quick" ] && [ "$(cat "$work/profiled" 2> /dev/null)" != "$sum" ]; then
  say "GCC with a profile 1 of 2"
  cd "$work"; archive=abseil-cpp-$abseil.tar.gz
  [ -f "$archive" ] || { curl -sSfL --retry 3 -o abseil.part "https://github.com/abseil/abseil-cpp/releases/download/$abseil/$archive" && mv abseil.part "$archive"; }
  echo "$abseil_sum  $archive" | sha256sum -c - > /dev/null
  rm -rf "abseil-cpp-$abseil" train; tar xzf "$archive"; mkdir train
  find gcc-build -name '*.gcda' -delete
  again -fprofile-generate -fprofile-update=single
  cd "abseil-cpp-$abseil"
  mapfile -t sources < <(find absl/{strings,container,time,base,synchronization,hash,log,flags} -name '*.cc' | grep -vE 'test|benchmark|mock|main|_win' | sort)
  GCCPLUS_CC1=$work/gcc-build/gcc/cc1plus "$prefix/bin/gccplus" -once -j "$jobs" -objdir "$work/train" -o "$work/train/absl.so" -- -std=c++20 -O0 -fPIC -shared -w -I. "${sources[@]}" > "$work/train.log" 2>&1 \
    || { tail -20 "$work/train.log"; exit 1; }
  # Optimized code takes other paths, and most of the time.
  for level in -O2 -O3; do
    if [ $level = -O2 ]; then some=("${sources[@]}"); else mapfile -t some < <(printf '%s\n' "${sources[@]}" | awk 'NR % 3 == 1'); fi
    GCCPLUS_CC1=$work/gcc-build/gcc/cc1plus "$prefix/bin/gccplus" -once -j "$jobs" -objdir "$work/train/$level" -o "$work/train/absl$level.so" -- -std=c++20 $level -fPIC -shared -w -I. "${some[@]}" >> "$work/train.log" 2>&1 \
      || { tail -20 "$work/train.log"; exit 1; }
  done
  cd "$work"; n=$(find gcc-build -name '*.gcda' | wc -l); [ "$n" -gt 300 ] || { echo "only $n profiles"; exit 1; }
  say "GCC with a profile 2 of 2"
  again "-flto=$jobs" -fno-fat-lto-objects -fprofile-use -fprofile-correction -Wno-missing-profile -Wno-coverage-mismatch -Wno-error
  target=$(echo "$own"/libexec/gcc/*/*/cc1plus); install -s -m 755 gcc-build/gcc/cc1plus "$target.new"; mv "$target.new" "$target"
  echo "$sum" > profiled; rm -rf train "abseil-cpp-$abseil"
fi
if [ -z "$host" ]; then
  say "Test"
  bash "$here/tests/smoke.sh" "$prefix/bin/gccplus"
  echo "installed: $prefix/bin/gccplus"
fi
if [ -n "$package" ]; then
  say "Package"
  folder=gccwerk-$version-$name; stage=$(mktemp -d)
  mkdir -p "$stage/$folder/bin" "$stage/$folder/lib"
  cp -a "$prefix/bin/gccplus" "$stage/$folder/bin/"; cp -a "$own" "$stage/$folder/lib/"; cp "$here/LICENSE" "$here/README.md" "$stage/$folder/"
  tar -C "$stage" -c "$folder" | xz -T0 -6 > "$package/$folder.tar.xz"; rm -rf "$stage"
  (cd "$package" && sha256sum "$folder.tar.xz" > "$folder.tar.xz.sha256"); ls -la "$package/$folder.tar.xz"
fi
