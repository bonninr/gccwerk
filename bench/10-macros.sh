#!/bin/bash
# Files that change macros around shared headers must behave as with plain GCC
W=${W:-/root/gccplus}
if [ -z "$PACKAGE" ]; then export PATH=$W/stock/bin:$PATH LD_LIBRARY_PATH=$W/stock/lib64 GCCPLUS_CC1=${GCCPLUS_CC1:-$W/b-dev/gcc/cc1plus}
else W=$PACKAGE/bin; export PATH=$PACKAGE/lib/gccwerk/bin:$PATH LD_LIBRARY_PATH=$PACKAGE/lib/gccwerk/lib64; fi # an installed package
D=$(mktemp -d); cd $D
printf '#ifndef H\n#define H\n#ifdef MODE\nconst int mode = 1;\n#else\nconst int mode = 0;\n#endif\ntemplate <class T> int size_of(T) { return sizeof(T); }\n#endif\n' > h.h
printf '#pragma once\n#include "h.h"\n#include <cassert>\n' > outer.h
printf 'int K(KIND)() { return mode * 10 + KIND; }\n' > body.h
printf '#include <cstdio>\n#include "outer.h"\nint a(), b(), c1(), c2(), d();\nint main() { printf("%%d %%d %%d %%d %%d %%d\\n", mode, a(), b(), c1(), c2(), d()); }\n' > main.cc
printf '#define MODE\n#include "outer.h"\nint a() { return mode; }\n' > a.cc                          # before: must not share
printf '#include "outer.h"\n#define MODE\n#include "h.h"\nint b() { return mode; }\n' > b.cc         # after: may share
printf '#include "outer.h"\n#define MODE\n#define KK(x) c##x\n#define K(x) KK(x)\n#define KIND 1\n#include "body.h"\n#undef KIND\n#define KIND 2\n#include "body.h"\n' > c.cc
printf '#define NDEBUG\n#include "outer.h"\nint d() { int r = 7; assert(r++ == 0); return r; }\n' > d.cc # system header
g++ -o want *.cc && $W/gccplus -once -v -o got -- main.cc a.cc b.cc c.cc d.cc 2>&1 | grep -E 'macro|files|error'; ./want > w; ./got > g; cmp w g && echo "ok: macros: $(cat g)" || cat w g
# A file that specialises a template which the shared headers have used compiles alone. The others must not count on it
mkdir s; cd s
printf '#pragma once\n#include <vector>\nstruct T { template <class X> static int f(X) { return 1; } template <class X> static int g(X x) { return f(x); } };\ninline int early() { return T::g(1L); }\ntemplate <class X> int many(X x) { std::vector<X> v; for (int i = 0; i < 3; i++) v.push_back(x); return v.size(); }\nstruct Own { int a[5]; };\n' > h.h
{ printf '#include "h.h"\ntemplate <> int T::f<long>(long) { return 2; }\nint one() { return many(Own()) + early(); }\n'; for i in $(seq 300); do echo "int pad$i() { return $i; }"; done; } > one.cc
printf '#include "h.h"\nint two() { return many(Own()); }\n' > two.cc
printf '#include <cstdio>\n#include "h.h"\nint one(), two();\nint main() { printf("%%d %%d\\n", one(), two()); }\n' > main.cc
g++ -c two.cc main.cc one.cc && $W/gccplus -once -v -j 1 -o got -- main.cc one.cc two.cc > log 2>&1; r=$(./got); [ "$r" = "5 3" ] && echo "ok: specialisation" || { echo "WRONG: got $r"; cat log; }
grep -E 'without shared|again' log
rm -rf "$D"
