#!/bin/bash
# cc1plus with profile-guided and link-time optimisation, trained on Abseil with -O0. Result: /root/gccplus/b-pgo/gcc/cc1plus
set -e
W=${W:-/root/gccplus}; J=${J:-7}; cd $W; say() { echo "$(date +%T) $*"; }
[ -d src/abseil ] || git clone -q --depth 1 https://github.com/abseil/abseil-cpp src/abseil
say copy; rm -rf b-pgo src/gcc-pgo; cp -a b-dev b-pgo; cp -a src/gcc src/gcc-pgo # so that work on src/gcc can go on
grep -rlI --include=Makefile --include='*.Po' --include=config.status -E 'b-dev|src/gcc' b-pgo/gcc b-pgo/lib* 2> /dev/null | xargs -r perl -pi -e 's|/b-dev|/b-pgo|g; s|src/gcc(?![\w.-])|src/gcc-pgo|g'
clean() { find b-pgo/gcc -name '*.o' ! -path '*/build/*' -delete; rm -f b-pgo/gcc/*.a b-pgo/gcc/cc1plus; find b-pgo/libcpp -name '*.[oa]' -delete; }
compile() { # flags
  F="-O2 -march=x86-64-v3 $*"
  T=(AR=gcc-ar-14 RANLIB=gcc-ranlib-14) # these know the objects of -flto
  make -C b-pgo/libcpp -j$J "${T[@]}" CFLAGS="$F" CXXFLAGS="$F" all > log/pgo 2>&1 && make -C b-pgo/gcc -j$J "${T[@]}" CFLAGS="$F" CXXFLAGS="$F" LDFLAGS="$F" cc1plus >> log/pgo 2>&1 || { grep -E -m8 'error|undefined' log/pgo | cut -c1-300; exit 1; }
}
clean; say 'build that records'; compile -fprofile-generate -fprofile-update=single
say train; cd src/abseil; export PATH=$W/stock/bin:$PATH LD_LIBRARY_PATH=$W/stock/lib64 GCCPLUS_CC1=$W/b-pgo/gcc/cc1plus
mapfile -t S < <(find absl/strings absl/container absl/time absl/base absl/synchronization absl/status absl/hash absl/log absl/flags -name '*.cc' | grep -vE 'test|benchmark|mock|main' | sort)
rm -rf $W/o-train; $W/gccplus -once -v -objdir $W/o-train -o $W/o-train.so -- -std=c++20 -O0 -fPIC -shared -w -I. "${S[@]}" 2>&1 | grep -E 'files|error' | tail -5
cd $W; echo "$(find b-pgo -name '*.gcda' | wc -l) profiles"
clean; say 'build with the profile'; compile -flto=$J -fno-fat-lto-objects -fprofile-use -fprofile-correction -Wno-missing-profile -Wno-coverage-mismatch -Wno-error
say "$(ls -la b-pgo/gcc/cc1plus)"
