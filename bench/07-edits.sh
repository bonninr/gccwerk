#!/bin/bash
# Edits of RocksDB, each timed from the call to the linked program, against stock GCC compiling the same files on 8 threads
# Usage: 07-edits.sh [stock]. Needs a finished build of 03-rocksdb.sh. Every edit is taken back.
W=${W:-/root/gccplus}; R=$W/src/rocksdb; cd $R; H=$(dirname "$(readlink -f "$0")")
edit() { # name, file, sed expression or a new text
  cp -p $2 /tmp/edit.was; if [ -n "$4" ]; then cp $4 $2; else sed -i "$3" $2; fi; cmp -s $2 /tmp/edit.was && echo "no change: $1"
  bash $H/03-rocksdb.sh gccplus > /tmp/edit.txt 2>&1
  printf '%-28s %s | %s\n' "$1" "$(sed -n 's/^exit \(.*\)/\1/p' /tmp/edit.txt), $(sed -n 's/^app/app/p' /tmp/edit.txt)" "$(grep -o '^[0-9]* files.*' /tmp/edit.txt | sed 's/ without.*layers/ layers/') $(grep -oE 'whole file: .*|only functions|undefined.*' /tmp/edit.txt | head -2 | tr '\n' ' ' | cut -c1-150)"
  cp /tmp/edit.was $2; bash $H/03-rocksdb.sh gccplus > /tmp/edit.txt 2>&1 || echo "WRONG after $1"
}
bash $H/03-rocksdb.sh gccplus > /tmp/edit.txt 2>&1; echo "unchanged: $(grep ^exit /tmp/edit.txt)"
body() { # name, file, start of a function: adds a statement to its body
  export AT="$3"; awk 'BEGIN{a=ENVIRON["AT"]} {print} !d && index($0,a)==1 {s=1} s && /{$/ {print "  { static volatile int gccplus_edit; gccplus_edit = gccplus_edit + 1; }"; s=0; d=1}' $2 > /tmp/body.new
  edit "$1" $2 'r /dev/null' /tmp/body.new
}
body 'coding.cc, body' util/coding.cc 'const char* GetVarint32PtrFallback('
body 'memtable.cc, body' db/memtable.cc 'size_t MemTable::ApproximateMemoryUsage('
body 'version_set.cc, body' db/version_set.cc 'void VersionSet::AppendVersion('
body 'db_impl.cc, body' db/db_impl/db_impl.cc 'Status DBImpl::GetImpl('
edit 'version_set.cc, new function' db/version_set.cc '$a static int gccplus_edit() { return 1; } int gccplus_use = gccplus_edit();'
[ "$1" = headers ] || exit 0
edit 'comment in coding.h' util/coding.h '1i // comment'
edit 'compaction_job.h' db/compaction/compaction_job.h '$a inline int gccplus_edit() { return 1; }'
