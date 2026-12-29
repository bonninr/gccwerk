#!/bin/bash
# Three small files: build, no change, edit, header edit, error, fix
W=${W:-/root/gccplus}
if [ -z "$PACKAGE" ]; then export PATH=$W/stock/bin:$PATH LD_LIBRARY_PATH=$W/stock/lib64 GCCPLUS_CC1=${GCCPLUS_CC1:-$W/b-dev/gcc/cc1plus}
else W=$PACKAGE/bin; export PATH=$PACKAGE/lib/gccwerk/bin:$PATH LD_LIBRARY_PATH=$PACKAGE/lib/gccwerk/lib64; fi # an installed package
D=$(mktemp -d); cd $D
printf '#pragma once\n#include <string>\n#include <vector>\ninline std::string twice(const std::string &s) { return s + s; }\nstruct A { virtual ~A() {} virtual int f() { return 1; } };\nint use(std::vector<std::string> &);\n' > h.h
printf '#include <iostream>\n#include "h.h"\nint main() { std::vector<std::string> v{"a", twice("b")}; A a; std::cout << use(v) << a.f() << twice("x") << __LINE__ << "\\n"; }\n' > a.cc
printf '#include <iostream>\n#include "h.h"\nstatic int n = 5;\nint use(std::vector<std::string> &v) { A *a = new A; v.push_back(twice("q")); int r = v.size() + n + a->f(); delete a; return r; }\n' > b.cc
b() { timeout 40 $W/gccplus -v -o app -- -std=c++20 a.cc b.cc; c=$?; r=$(./app 2>&1); [ "$c$r" = "$1" ] && echo "ok: $2" || { echo "WRONG: $2: got $c$r, expected $1"; cat gccplus.o/*.log | head -20; }; }
b 091xx3 clean; b 091xx3 unchanged
sed -i 's/n = 5/n = 7/' b.cc; b 0111xx3 'source edit'
sed -i 's/return 1/return 2/' h.h; b 0122xx3 'header edit'
sed -i 's/int r = /int r = zz + /' b.cc; b 1122xx3 'error'
sed -i 's/zz + //' b.cc; b 0122xx3 'fixed'
timeout 5 $W/gccplus -stop; rm -rf "$D"
