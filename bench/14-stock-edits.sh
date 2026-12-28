#!/bin/bash
# The files of 07-edits.sh with stock GCC: compile and link, as after an edit. Needs 03-rocksdb.sh stock
W=${W:-/root/gccplus}; cd $W/src/rocksdb; eval "$(sed -n '/^FL=/,/)$/p' $(dirname "$(readlink -f "$0")")/03-rocksdb.sh)"; export PATH=$W/stock/bin:$PATH
for f in util/coding.cc db/memtable.cc db/version_set.cc db/db_impl/db_impl.cc; do
  s=$(date +%s%N); g++ "${FL[@]}" -c $f -o $W/o-stock/$(echo $f | tr / _).o && g++ -fuse-ld=mold -o $W/o-stock/app $W/o-stock/*.o -lpthread -ldl; echo "stock $f $((($(date +%s%N)-s)/1000000)) ms"
done
