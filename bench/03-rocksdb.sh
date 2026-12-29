#!/bin/bash
# RocksDB with -O0. Usage: 03-rocksdb.sh stock|gccplus|edits [options of gccplus]
W=${W:-/root/gccplus}; R=$W/src/rocksdb; cd $R; J=${J:-8}
export PATH=$W/stock/bin:$PATH LD_LIBRARY_PATH=$W/stock/lib64; GCCPLUS_CC1=${GCCPLUS_CC1:-$W/b-dev/gcc/cc1plus}; export GCCPLUS_CC1; what=$1; shift
[ -f util/build_version.cc ] || sed -e 's/@GIT_MOD@/0/; s/@[A-Z_]*@//g' util/build_version.cc.in > util/build_version.cc
FL=(-std=c++20 -O0 -w -Iinclude -I. -DROCKSDB_PLATFORM_POSIX -DROCKSDB_LIB_IO_POSIX -DOS_LINUX -DROCKSDB_FALLOCATE_PRESENT -DROCKSDB_MALLOC_USABLE_SIZE
  -DROCKSDB_PTHREAD_ADAPTIVE_MUTEX -DROCKSDB_BACKTRACE -DROCKSDB_SCHED_GETCPU_PRESENT -DROCKSDB_AUXV_GETAUXVAL_PRESENT -DHAVE_SSE42 -DHAVE_PCLMUL -march=x86-64-v3 -faligned-new)
make -pn -f src.mk 2> /dev/null | sed -n 's/^LIB_SOURCES = //p' | tr ' ' '\n' | grep '\.cc$' | grep -v '^$' | sort -u > /tmp/lib.txt
mapfile -t S < /tmp/lib.txt; S+=(examples/simple_example.cc); ms() { echo $((($(date +%s%N) - $1) / 1000000)) ms; }
case $what in
  list) printf '%s\n' "${S[@]}" | wc -l ;;
  files) echo "${S[@]}" ;;
  flags) echo "${FL[@]}" ;;
  stock) O=$W/o-stock; mkdir -p $O; t=$(date +%s%N)
    printf '%s\n' "${S[@]}" | xargs -P$J -I{} sh -c 'f={}; g++ "$@" -c $f -o '$O'/$(echo $f | tr / _).o || echo failed $f' _ "${FL[@]}"
    echo "compile $(ms $t)"; t=$(date +%s%N); g++ -fuse-ld=mold -o $O/app $O/*.o -lpthread -ldl; echo "link $(ms $t)"; $O/app; echo "exit $?" ;;
  gccplus) t=$(date +%s%N); $W/gccplus -objdir $W/o-plus -o $W/o-plus-app -v "$@" -- "${FL[@]}" "${S[@]}" -lpthread -ldl; c=$?; echo "exit $c, $(ms $t)"; [ $c = 0 ] && $W/o-plus-app; echo "app $?" ;;
esac
