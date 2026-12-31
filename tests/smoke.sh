#!/bin/bash
# Tests an installed gccplus: a build, edits, an error, a library and a macro. Usage: smoke.sh [GCCPLUS]
G=$(realpath "${1:-$(command -v gccplus)}"); D=$(mktemp -d); cd "$D" || exit 1; bad=0
trap '"$G" -stop -- a.cc b.cc > /dev/null 2>&1; rm -rf "$D"' EXIT
b() { # expected exit code and output, name, what the messages contain
  timeout "${LIMIT:-60}" "$G" -v -o app -- -std=c++20 -pthread a.cc b.cc > log 2>&1; c=$?; r=$(./app 2>&1)
  if [ "$c $r" = "$1" ] && { [ -z "${3-}" ] || grep -q -- "$3" log; }; then echo "ok: $2"; else bad=1; echo "WRONG: $2: got $c $r, expected $1"; head -c 3000 log; head -c 2000 gccplus.o/*.log; fi
}
cat > h.h <<'H'
#pragma once
#include <string>
#include <vector>
inline std::string twice(const std::string &s) { return s + s; }
struct A { virtual ~A() {} virtual int f() { return 1; } };
template <class T> T sum(const std::vector<T> &v) { T r{}; for (auto &x : v) r += x; return r; }
int use(std::vector<std::string> &);
H
cat > a.cc <<'H'
#include <iostream>
#include <thread>
#include "h.h"
int main() { std::vector<std::string> v{"a", twice("b")}; A a; int t = 0; std::thread([&] { t = sum(std::vector<int>{1, 2}); }).join();
  std::cout << use(v) << a.f() << t << twice("x") << "\n"; }
H
cat > b.cc <<'H'
#include <iostream>
#include <stdexcept>
#include "h.h"
static int n = 5;
static int checked(int x) { if (x > 90) throw std::runtime_error("large"); return x; }
int use(std::vector<std::string> &v) {
  A *a = new A; v.push_back(twice("q"));
  int r = v.size() + n + a->f(); delete a;
  try { checked(100); } catch (std::exception &e) { r += 10; }
  return r;
}
H
b '0 1913xx' build
b '0 1913xx' 'no change'
sed -i 's/r += 10/r += 20/' b.cc; b '0 2913xx' 'function edit' 'only functions of'
sed -i 's/n = 5/n = 7/' b.cc; b '0 3113xx' 'source edit'
sed -i 's/return s + s/return s + "-" + s/' h.h; b '0 3113x-x' 'header edit' 'only functions of'
sed -i 's/int r = /int r = zz + /' b.cc; b '1 3113x-x' error 'zz'
sed -i 's/zz + //' b.cc; b '0 3113x-x' 'after the error'
# Objects of -identical against those of g++
P=${GCCPLUS_CXX:-$(dirname "$G")/../lib/gccwerk/bin/g++}; [ -x "$P" ] || P=g++
same() { # name, flags
  local n=$1 k=0 c f; shift
  timeout "${LIMIT:-60}" "$G" -identical -v -objdir same.o -o same -- -std=c++20 -pthread "$@" a.cc b.cc > log 2>&1; c=$?
  for f in a b; do "$P" -std=c++20 -pthread "$@" -c $f.cc -o plain.o && cmp plain.o same.o/$k.o >> log 2>&1 || c=9; k=$((k+1)); done
  if [ $c = 0 ]; then echo "ok: identical, $n"; else bad=1; echo "WRONG: identical, $n"; head -c 3000 log; fi
}
debug="-O0 -g"; as --gdwarf-5 -o plain.o /dev/null 2> /dev/null || debug=-O0 # binutils before 2.35
for level in "$debug" -O2; do
  same "build $level" $level
  for n in 1 2 3; do echo "int added_${level//[^0-9]/}_$n() { return $n; }" >> b.cc; same "edit $n $level" $level; done
  grep -q '[1-9][0-9]* compilers wait' log || { bad=1; echo "WRONG: no compiler waits"; cat log; }
  sed -i 's/T r{};/T r{}; r += T{};/' h.h; same "header edit $level" $level
  "$G" -stop -objdir same.o -- a.cc > /dev/null 2>&1; rm -rf same.o
done
# A pointer to a member in a header, and a header inside of extern "C"
mkdir more; echo '#pragma once
struct M { int v; };
inline constexpr auto member = &M::v;' > more/m.h; echo '#pragma once
int get();' > more/c.h
echo '#include "m.h"
extern "C" {
#include "c.h"
}
auto pointer = &member; int main() { M m{3}; return get() + m.**pointer; }' > more/a.cc
echo '#include "m.h"
extern "C" {
#include "c.h"
}
int get() { return 4; }' > more/b.cc
(cd more && "$G" -once -fresh -v -o app -- -std=c++20 -I. a.cc b.cc) > log 2>&1; more/app; c=$?
if [ $c = 7 ] && nm more/gccplus.o/1.o | grep -q ' T get$' && ! grep -q 'internal compiler' log; then echo "ok: blocks and members"; else bad=1; echo "WRONG: blocks and members: $c"; head -c 3000 log; fi
# Virtual functions that are consteval: the files evaluate them, and their entries in the tables are empty
mkdir -p imm; cat > imm/v.h <<'H'
#pragma once
struct Base { consteval virtual int f() const { return 1; } virtual int g() const { return 2; } };
struct Derived : Base { consteval int f() const override { return 3; } int g() const override { return 4; } };
template <class T> struct Of : Base { consteval int f() const override { return sizeof(T); } };
consteval int ask(const Base &b) { return b.f(); }
inline Base base; inline Derived derived; inline Of<char[5]> of;
H
cat > imm/w.h <<'H'
#pragma once
#include "v.h"
struct Last : Derived { consteval int f() const override { return 6; } };
inline Last last;
H
printf '#include "v.h"\n#include "w.h"\nint other(const Base &);\nint main() { constexpr Derived d; constexpr Last l; constexpr Of<char[5]> o; static_assert(ask(d) == 3 && ask(l) == 6 && ask(o) == 5); return other(derived) + other(last) + of.g() + ask(d); }\n' > imm/a.cc
printf '#include "v.h"\n#include "w.h"\nint other(const Base &b) { constexpr Last l; return b.g() + ask(l); }\n' > imm/b.cc
printf '#include "v.h"\nint third() { return base.g(); }\n' > imm/c.cc
(cd imm && "$G" -once -fresh -v -o app -- -std=c++20 a.cc b.cc c.cc) > log 2>&1; imm/app; c=$?
if [ $c = 25 ] && ! grep -q 'internal compiler\|[1-9][0-9]* not usable' log imm/gccplus.o/layers.log; then echo "ok: consteval virtual functions"; else bad=1; echo "WRONG: consteval virtual functions: $c"; head -c 3000 log; fi
# Virtual functions of a template with two base classes, which a header calls: the file that has one also has its thunk
mkdir -p thunks; cat > thunks/t.h <<'H'
#pragma once
struct First { virtual ~First() {} int x = 1; };
struct Second { virtual ~Second() {} virtual int f(int) = 0; int y = 2; };
struct Both : First, Second { ~Both() override; int f(int n) override; };
template <class B> struct Tone : B { ~Tone() override { ++count; } int f(int n) override { return B::f(n) + 10; } static inline int count = 0; };
struct Following : Tone<Both> { ~Following() override; virtual void more() {} };
struct Calls : Following { int f(int n) override { return Following::f(n) + 100; } };
struct Ends : Tone<Both> { ~Ends() override {} };
int ask(Second *);
int calls();
int inherits();
H
printf '#include "t.h"\nBoth::~Both() {}\nint Both::f(int n) { return n + y; }\nFollowing::~Following() {}\nint ask(Second *s) { int r = s->f(4); delete s; return r; }\nint main() { return calls() + inherits() + Tone<Both>::count; }\n' > thunks/a.cc
printf '#include "t.h"\nint calls() { return ask(new Calls); }\n' > thunks/b.cc
printf '#include "t.h"\nstruct Plain : Following { int z = 0; };\nint inherits() { return ask(new Plain) + ask(new Ends); }\n' > thunks/c.cc
(cd thunks && "$G" -once -fresh -v -o app -- -std=c++20 a.cc b.cc c.cc) > log 2>&1; thunks/app; c=$?
if [ $c = 151 ] && ! grep -q 'internal compiler\|compile again' log; then echo "ok: thunks of a template"; else bad=1; echo "WRONG: thunks of a template: $c"; head -c 3000 log; fi
# The same with a template that one file instantiates for all
mkdir -p explicit; cat > explicit/t.h <<'H'
#pragma once
struct First { virtual ~First() {} int x = 1; };
struct Second { virtual ~Second() {} virtual int f(int) = 0; int y = 2; };
struct Pair : First, Second { int f(int n) override { return n + 1; } };
template <class B> struct Loud : B { ~Loud() override { ++count; } int f(int n) override { return B::f(n) + 10; } static inline int count = 0; };
extern template struct Loud<Pair>;
inline int early() { Loud<Pair> l; Second *s = &l; return s->f(1); }
int other();
H
printf '#include "t.h"\nint main() { int n = early(); n += other(); return n + Loud<Pair>::count; }\n' > explicit/a.cc
printf '#include "t.h"\ntemplate struct Loud<Pair>;\nint other() { Second *s = new Loud<Pair>; int r = s->f(2); delete s; return r; }\n' > explicit/b.cc
for o in -O0 -O2; do
  (cd explicit && "$G" -once -fresh -v -o app -- -std=c++20 $o a.cc b.cc) > log 2>&1; explicit/app; c=$?
  if [ $c = 27 ] && ! grep -q 'internal compiler' log; then echo "ok: explicit instantiation $o"; else bad=1; echo "WRONG: explicit instantiation $o: $c"; head -c 3000 log; fi
done
# The register costs that the compiler knows from earlier instructions are those that it would find again
cat > costs.cc <<'H'
#include <algorithm>
#include <complex>
#include <iostream>
#include <map>
#include <regex>
#include <string>
#include <vector>
struct V { float x[4]; V operator+(const V &o) const { V r; for (int i = 0; i < 4; ++i) r.x[i] = x[i] + o.x[i]; return r; } };
static long long mix(char a, short b, unsigned c, long long d, float e, double f) { return a * b + c / 3 - (d << 5) % 77 + (long long)(e * f); }
int main() {
  std::map<std::string, std::vector<double>> m; for (int i = 0; i < 9; ++i) m[std::to_string(i % 3)].push_back(i / 2.0);
  std::complex<double> z(1, 2); z *= z; V v{{1, 2, 3, 4}}; v = v + v; long double l = 2; l *= 3;
  std::cout << m["1"].size() << std::regex_match("ab12", std::regex("[a-z]+[0-9]+")) << z.imag() << v.x[3] << (int)l << mix(1, 2, 9, 4, 2, 3) % 10 << "\n";
}
H
GCCPLUS_CHECK_COSTS=1 "$G" -once -fresh -v -objdir costs.o -o costs -- -std=c++20 costs.cc > log 2>&1; c=$?
"$P" -std=c++20 costs.cc -o costs-plain && LD_LIBRARY_PATH=$(dirname "$("$P" -print-file-name=libstdc++.so.6)") ./costs-plain > expected
if [ $c = 0 ] && ./costs | cmp - expected && ! grep -q 'internal compiler\|differ from' log; then echo "ok: known register costs"; else bad=1; echo "WRONG: known register costs: $c"; head -c 3000 log; fi
# Optimized: functions that are as before keep their code, with what it needs: alignment, facts for callers, constants
mkdir -p opt; cat > opt/h.h <<'H'
#pragma once
#include <map>
#include <string>
#include <vector>
struct Counts { long first; long all[9]; int used; };
extern thread_local Counts counts;
void clear();
void fill(float *p, int n, float by);
template <class T> struct Sum { T v{}; __attribute__((noinline)) void add(const std::vector<T> &x) { for (auto &y : x) v += y; } };
inline __attribute__((noinline)) int weight(int x) { return x * 3 + 1; }
struct Part { union { int a; float b; }; union { int c; float d; }; auto more() { return [this](int x) { return a + c + x; }; } };
H
cat > opt/a.cc <<'H'
#include <cstdio>
#include "h.h"
static float line[33];
static int own(int x) { switch (x) { case 0: return 5; case 1: return 9; case 2: return 2; case 3: return 7; default: return 1; } }
int main() {
  clear(); fill(line, 33, 1.5f); Sum<float> s; s.add({line, line + 33}); Sum<int> t; t.add({1, 2, 3});
  std::map<std::string, int> m; for (int i = 0; i < 9; ++i) m[std::to_string(i % 4)] += own(i % 5) + weight(i);
  Part p; p.a = 3; p.c = 4; counts.all[3] += p.more()(1);
  printf("%d %d %d %ld %d\n", int(s.v), t.v, m["2"], counts.first + counts.all[3], weight(counts.used));
}
H
cat > opt/b.cc <<'H'
#include "h.h"
thread_local Counts counts;
void clear() { counts = {}; counts.first = 2; for (int i = 0; i < 8; ++i) counts.all[i] = i; }
void fill(float *p, int n, float by) { for (int i = 0; i < n; ++i) p[i] = i * by + 0.25f; counts.used = weight(n); }
H
# With section anchors, code depends on the other variables of its file, so no function keeps its code (all but x86-64)
if "$P" -O3 -Q --help=optimizers 2> /dev/null | grep -q -- '-fsection-anchors.*enabled'; then anchors=1; echo "with section anchors: edits compile whole files"; else anchors=; fi
o() { # expected output, name, what the messages contain
  (cd opt && timeout "${LIMIT:-60}" "$G" -v -o app -- -std=c++20 -O3 a.cc b.cc) > log 2>&1; c=$?; r=$(opt/app 2>&1)
  if [ "$c $r" = "0 $1" ] && ! grep -q 'internal compiler\|other code\|other object' log && { [ -z "${3-}" ] || [ -n "$anchors" ] || grep -q -- "$3" log; }; then echo "ok: optimized, $2"
  else bad=1; echo "WRONG: optimized, $2: got $c $r, expected 0 $1"; head -c 3000 log; fi
}
export GCCPLUS_TIMES=1 # says how many functions are as before
o '800 6 37 13 301' build
echo '// comment' >> opt/h.h; o '800 6 37 13 301' 'header edit without another function' 'unit: as before'
sed -i 's/return 2; case 3/return 4; case 3/' opt/a.cc; o '800 6 39 13 301' 'function edit' '[1-9][0-9]* as before'
sed -i 's/x \* 3 + 1/x * 3 + 2/' opt/h.h; o '800 6 41 13 305' 'edit of a header function' '[1-9][0-9]* as before'
sed -i 's/counts.first = 2;/counts.first = 3;/' opt/b.cc; o '800 6 41 14 305' 'function edit in another file' '[1-9][0-9]* as before'
(cd opt && "$G" -stop -- a.cc b.cc) > /dev/null 2>&1; export GCCPLUS_CHECK_REUSE=1
echo '// comment' >> opt/h.h; o '800 6 41 14 305' 'all compiled again and compared' '[1-9][0-9]* as before'
(cd opt && "$G" -stop -- a.cc b.cc) > /dev/null 2>&1; unset GCCPLUS_CHECK_REUSE GCCPLUS_TIMES
# What the program does not reach is left out, but not what a library, another file or the linker needs
rm -rf reach && mkdir reach
cat > reach/h.h <<'H'
#include <memory>
struct Base { virtual ~Base() {} virtual int get() const { return 1; } };
std::unique_ptr<Base> make();
int idle(int), from_library(int);
extern "C" int called_from_c(int), c_library(int);
void hook() __attribute__((weak));
template <class T> struct Table { static int size; int get() const { return size + sizeof(T); } };
template <class T> int Table<T>::size = 5;
extern template struct Table<long>;
H
cat > reach/a.cc <<'H'
#include "h.h"
#include <cstdio>
extern int __start_numbers[], __stop_numbers[];
int by_name(int);
asm(".data\n.balign 8\n.weak only_in_asm\n.globl from_asm\nfrom_asm: .quad only_in_asm\n.text");
extern "C" int (*from_asm)(int);
int main() {
  int n = 0, r = 0;
  for (int *p = __start_numbers; p < __stop_numbers; ++p) n += *p;
  if (hook) hook();
#ifdef __x86_64__
  asm("sub $256, %%rsp; call _Z7by_namei; add $256, %%rsp" : "=a"(r) : "D"(4) : "rsi", "rdx", "rcx", "r8", "r9", "r10", "r11", "memory", "cc");
#else
  r = by_name(4);
#endif
  printf("%d %d %d %d %d %d\n", c_library(3), from_library(3), n, r, from_asm(5), Table<long>().get() /*more*/);
}
H
cat > reach/b.cc <<'H'
#include "h.h"
struct Other : Base { int get() const override { return idle(7) + 1; } };
static int twice(int x) { return 2 * x; }
int idle(int x) { return twice(x) + 3; }
std::unique_ptr<Base> make() { return std::make_unique<Other>(); }
int called_from_c(int x) { return x + 100; }
namespace part { int callback(int x) { return x + 200; } }
int by_name(int x) { return x + 300; }
extern "C" int only_in_asm(int x) { return x + 400; }
void hook() { called_from_c(1); puts("hook"); }
static int one __attribute__((section("numbers"), used)) = 11;
static int two __attribute__((section("numbers"), used)) = 22;
template struct Table<long>;
H
sed -i '1i #include <cstdio>' reach/b.cc
echo 'extern "C" int called_from_c(int); extern "C" int c_library(int x) { return called_from_c(x) + 1000; }' > reach/c.cc
echo 'namespace part { int callback(int); } int from_library(int x) { return part::callback(x) + 2000; }' > reach/d.cc
(cd reach && "$P" -O2 -c c.cc && ar rc libc_part.a c.o && "$P" -O2 -shared -fPIC -o libd_part.so d.cc) || bad=1
h() { # expected output, name, a function, 1 if the program has it, options
  (cd reach && LD_LIBRARY_PATH=.:$LD_LIBRARY_PATH timeout "${LIMIT:-60}" "$G" -v -o app -- -std=c++20 -O2 ${5-} a.cc b.cc -L. -lc_part -ld_part -Wl,-rpath,. ) > log 2>&1; c=$?; r=$(cd reach && LD_LIBRARY_PATH=.:$LD_LIBRARY_PATH ./app 2>&1 | tr '\n' ' ')
  s=$(nm reach/app | grep -c " $3\$")
  if [ "$c $r $s" = "0 $1 $4" ]; then echo "ok: what the program reaches, $2"; else bad=1; echo "WRONG: what the program reaches, $2: got $c $r $s, expected 0 $1 $4"; head -c 3000 log; fi
}
h 'hook 1103 2203 33 304 405 13 ' build _Z4idlei 0
sed -i 's|/\*more\*/|+ make()->get()|' reach/a.cc; h 'hook 1103 2203 33 304 405 31 ' 'edit that uses more' _Z4idlei 1
sed -i 's|make()->get()|idle(1)|' reach/a.cc; h 'hook 1103 2203 33 304 405 18 ' 'another function' _Z4idlei 1
sed -i 's|+ idle(1)||' reach/a.cc; h 'hook 1103 2203 33 304 405 13 ' 'all exported' _Z4idlei 1 -rdynamic
(cd reach && "$G" -stop -- a.cc b.cc) > /dev/null 2>&1
# Edits of function bodies one after the other: the compiler stays; and of an inline function in a header
rm -rf stay && mkdir stay
cat > stay/h.h <<'H'
#pragma once
#include <stdexcept>
#include <string>
#include <vector>
inline int scale(int x) { std::vector<int> v(4, x); int r = 0; for (int i : v) r += i; return r; }
inline int unused(int x) { return x - 1; }
int one(int), two(int);
H
cat > stay/a.cc <<'H'
#include "h.h"
#include <cstdio>
int main() { printf("%d %d\n", one(3), two(4)); }
H
cat > stay/b.cc <<'H'
#include "h.h"
static int inner(int x) { if (x > 50) throw std::out_of_range("x"); return x + 1; }
int one(int x) {
  int r = 1; // one
  return r + inner(x) + scale(x);
}
int two(int x) {
  std::string s = "ab"; // two
  try { inner(x + 60); } catch (std::exception &e) { s += e.what(); }
  return int(s.size()) + x;
}
int later(int x) { return x * 2; }
H
echo 'int far(int x) { return x; }' > stay/c.cc
w() { # expected output, name, what the messages contain
  (cd stay && timeout "${LIMIT:-60}" "$G" -v -o app -- -std=c++20 -O3 a.cc b.cc c.cc) > log 2>&1; c=$?; r=$(stay/app 2>&1)
  if [ "$c $r" = "0 $1" ] && { [ -z "${3-}" ] || [ -n "$anchors" ] || grep -q -- "$3" log; }; then echo "ok: edits in a row, $2"; else bad=1; echo "WRONG: edits in a row, $2: got $c $r, expected 0 $1"; head -c 3000 log; fi
}
w '17 7' build
sed -i 's/int r = .*one/int r = 2; \/\/ one/' stay/b.cc; w '18 7' first
sed -i 's/int r = .*one/int r = 3; \/\/ one/' stay/b.cc; w '19 7' second 'compiler that stayed'
sed -i 's/s = "ab"/s = "abcd"/; s/int r = .*one/int r = 4; r += int(std::string("xy").size()); \/\/ one/' stay/b.cc; w '22 9' 'two functions' 'compiler that stayed'
sed -i 's/int r = .*one/int r = 4; r += later(x); \/\/ one/' stay/b.cc; (cd stay && "$G" -o app -- -std=c++20 -O3 a.cc b.cc c.cc) > log 2>&1; grep -q "'later' was not declared" log || { bad=1; echo 'WRONG: edits in a row: it sees a function from below'; head -c 3000 log; }
sed -i 's/int r = .*one/int r = 10;\n  r += 10; \/\/ one/' stay/b.cc; w '36 9' 'more lines'
sed -i 's/x + 1;/x + 2;/' stay/b.cc; w '37 9' 'a function that others copied'
sed -i 's/r += 10; /r += zz; /' stay/b.cc; (cd stay && "$G" -o app -- -std=c++20 -O3 a.cc b.cc c.cc) > log 2>&1 && { bad=1; echo 'WRONG: edits in a row: no error'; }
sed -i 's/r += zz; /r += 20; /' stay/b.cc; w '47 9' 'after an error'
sed -i 's/r += 20; /r += 30; /' stay/b.cc; w '57 9' 'the next one' 'compiler that stayed'
sed -i 's/int r = 0; for/int r = 5; for/' stay/h.h; w '62 9' header
sed -i 's/int r = 5; for/int r = 0; for/' stay/h.h; w '57 9' 'header as before'
sed -i 's/return x - 1/return x - 2/' stay/h.h; w '57 9' 'header function without a use'
(cd stay && "$G" -stop -- a.cc b.cc c.cc) > /dev/null 2>&1
# A header that the file does not include has already used the template that the file specializes
rm -rf special && mkdir special
printf '#pragma once\ntemplate <class T> struct Name { static int get() { return 1; } };\n' > special/first.h
printf '#pragma once\n#include <vector>\n#include "first.h"\ninline int use() { return Name<int>::get(); }\nint special();\n' > special/second.h
printf '#include "second.h"\n#include <cstdio>\nint more();\nint main() { printf("%%d %%d\\n", special(), more()); }\n' > special/a.cc
printf '#include "second.h"\n#include "first.h"\nint more() { return int(std::vector<int>(3).size()); }\n' > special/b.cc
printf '#include "first.h"\ntemplate <> int Name<int>::get() { return 2; }\nint special() { return Name<int>::get(); }\n' > special/c.cc
s() { # expected output, name
  (cd special && timeout "${LIMIT:-60}" "$G" -v -o app -- -std=c++20 -O2 a.cc b.cc c.cc) > log 2>&1; c=$?; r=$(special/app 2>&1)
  if [ "$c $r" = "0 $1" ]; then echo "ok: specialization, $2"; else bad=1; echo "WRONG: specialization, $2: got $c $r, expected 0 $1"; head -c 3000 log; fi
}
s '2 3' build; grep -q 'after instantiation' log || { bad=1; echo 'WRONG: specialization, build: it did not start again'; }
sed -i 's/return 2/return 4/' special/c.cc; s '4 3' edit
(cd special && "$G" -stop -- a.cc b.cc c.cc) > /dev/null 2>&1
# A file that includes itself: the text below its includes counts above them too
cat > s.cc <<'H'
#ifndef INSIDE
#define INSIDE
#include <vector>
#define ITEM(n) int before_##n = n;
#include "s.cc"
#undef ITEM
#include <string>
int last;
#else
ITEM(1)
#endif
H
c=0
for n in 1 2 3; do
  timeout "${LIMIT:-60}" "$G" -identical -v -objdir self.o -o self -- -std=c++20 -shared -fPIC s.cc > log 2>&1 || c=1
  "$P" -std=c++20 -fPIC -c s.cc -o plain.o && cmp plain.o self.o/0.o >> log 2>&1 || c=9
  sed -i "s/^ITEM.*/ITEM(1$n)/" s.cc
done
"$G" -stop -objdir self.o -- s.cc > /dev/null 2>&1
if [ $c = 0 ]; then echo "ok: identical, file that includes itself"; else bad=1; echo "WRONG: identical, file that includes itself"; head -c 3000 log; fi
# The server ends without its object directory, or after some time without a call
servers() { local f all; all=$(for f in /proc/[0-9]*/cmdline; do tr '\0' ' ' < "$f"; echo; done 2> /dev/null); grep -c -- "$1" <<< "$all"; } # containers have no pgrep
for how in directory idle; do
  if [ $how = idle ]; then idle='-idle 0.1'; else idle=; fi
  for level in -O0 -O3; do
    "$G" $idle -objdir "$D/end-$how$level" -o end -- -std=c++20 -pthread $level a.cc b.cc > log 2>&1; before=$(servers "end-$how$level")
    [ $how = directory ] && rm -r "$D/end-$how$level"
    for n in $(seq 30); do left=$(servers "end-$how$level"); [ "$left" = 0 ] && break; sleep 1; done
    if [ "$before" -gt 0 ] && [ "$left" = 0 ]; then echo "ok: the server ends, $how $level"; else bad=1; echo "WRONG: the server ends, $how $level: $before before, $left left"; head -c 1000 log; fi
  done
done
exit $bad
