"""Random edits of two files with every kind of function. After each, the program must print what the one from GCC prints.
Usage: 11-random-edits.py [edits] [seed] [level, such as -O3]"""
import os, random, re, subprocess, sys, tempfile, time
W = os.environ.get('W', '/root/gccplus')
package = os.environ.get('PACKAGE') # the folder of an installed package
if package:
    W = package + '/bin'
    env = dict(os.environ, PATH=package + '/lib/gccwerk/bin:' + os.environ['PATH'], LD_LIBRARY_PATH=package + '/lib/gccwerk/lib64')
else:
    env = dict(os.environ, PATH=W + '/stock/bin:' + os.environ['PATH'], LD_LIBRARY_PATH=W + '/stock/lib64', GCCPLUS_CC1=os.environ.get('GCCPLUS_CC1', W + '/b-dev/gcc/cc1plus'))
count, seed = int(sys.argv[1]) if len(sys.argv) > 1 else 25, int(sys.argv[2]) if len(sys.argv) > 2 else 1
level = sys.argv[3] if len(sys.argv) > 3 else '-O0'
crashes = reused = 0
if level != '-O0':
    env['GCCPLUS_TIMES'] = '1'
rnd = random.Random(seed)
H = '''#pragma once
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
struct Shape { virtual ~Shape() {} virtual int area() const = 0; virtual int twice() const { return 2 * area() + 11; } };
template <class T> struct Box { T v; Box(T x) : v(x) {} ~Box() {} int size() const { return sizeof(T); } T get() const { return v; } static int made; };
template <class T> int Box<T>::made = 5;
inline int counter() { static int n = 100; return ++n; }
template <class T> int total(const std::vector<T> &v) { int r = 0; for (auto &x : v) r += int(x); return r; }
template <class F> int apply(F f, int x) { return f(x) + 7; }
template <class T> struct Trait { static int id() { return 1; } };
inline int shared = counter();
std::unique_ptr<Shape> make(int), other(int);
int first(), second(), idle_a(int), idle_b(int);
std::unique_ptr<Shape> idle_shape(int);
inline int idle_in_header(int x) { static int n = 751; return x + n++; }
template <class T> struct Idle { static int kept; int get(T x) { return int(x) + kept++ + 761; } };
template <class T> int Idle<T>::kept = 771;
struct Value { std::string s; int n = 401; Value(int k) : s(std::to_string(k)), n(k + 411) {} int len() const { return int(s.size()) + 421; }
  int sum(Value o) const { return n + o.n + 431; } Value next() const { Value v(n + 441); return v; } static int none() { return 451; }
  int operator()(int x) const { return x + 461; } Value &operator+=(int x) { n += x + 471; return *this; } virtual ~Value() {} virtual int kind() { return 481; }
  struct Inner { int deep(int x) { return x + 491; } }; int later(); };
inline int Value::later() { return n + 495 + 1; }
namespace deep { namespace er { struct Tag { int id; }; inline int named(Tag t) { return t.id + 501; }
  inline int lam(int x) { auto f = [x](int y) { return x + y + 511; }; static int calls = 521; return f(calls++); } } }
inline int calm(int x) { /*t*/ return x + 531; }
inline int calls_calm(int x) { std::string s = "abc"; return calm(x) + 541; }
inline int pick(long x) { return int(x) + 551; }
inline int uses_pick() { return pick(3) + 561; }
inline int pick(int x) { return x + 571; }
#define FORCED __attribute__((always_inline)) inline
FORCED int forced(int x) { return x + 671; }
FORCED int forced_twice(int x) { int r = forced(x); r += 681; return r; }
FORCED int forced_static(int x) { static int k = 691; return x + k++; }
struct Fast { int v; FORCED int get() const { return v + 701; } FORCED Fast plus(const Fast &o) const { return Fast{v + o.v + 711}; } };
inline int calls_forced(int x) { return forced_twice(x) + Fast{x}.plus(Fast{2}).get() + 721; }
template <class T> int forced_in_template(T x) { return forced(int(x)) + 731; }
inline int by_ref(const std::vector<int> &v) { int r = 581; for (int x : v) r += x; return r; }
constexpr int fixed(int x) { return x + 591; }
template <class T> int temp(T x) { return int(x) + 601; }
static inline int each(int x) { static int k = 611; return x + k++; }
inline auto guess(int x) { return x + 621; }
inline int local_type(int x) { struct L { int v; int get() { return v + 631; } }; std::vector<L> l{{x}, {641}}; return l[1].get() + l[0].get(); }
inline int all() {
  Value v(3); v += 2; Value::Inner i; int r = v.len() + v.sum(v) + v.next().n + Value::none() + v(4) + v.kind() + i.deep(5) + v.later();
  r += deep::er::named({6}) + deep::er::lam(7) + uses_pick() + pick(8) + calls_forced(2) + forced_static(1) + forced_in_template(3L) + by_ref({1, 2, 3}) + fixed(9) + temp(10L) + each(11) + guess(12) + local_type(13);
  try { r += calls_calm(5); } catch (int e) { r += e + 1000; }
  return r;
}
'''
A = '''#include "h.h"
namespace { struct Local { int a[4]; int f() const { return a[1] + 21; } operator int() const { return a[0] * 31; } }; int hidden = 41; }
struct Named { short s[2]; int k() const { return s[0] + 51; } operator int() const { return s[1] + 61; } };
struct Square : Shape { int n; Square(int x) : n(x + 71) {} ~Square() { hidden += 81; } int area() const override { return n * 3; } };
struct Error : std::runtime_error { int code; Error(int c) : std::runtime_error("e91"), code(c + 101) {} };
static int start = counter() + 111;
// What nothing reaches, until an edit does.
struct Idler : Shape { int area() const override { return 781 + Idle<short>().get(2); } };
static int idle_static(int x) { /*b*//*d*/ return idle_in_header(x) + 791; }
int idle_a(int x) { return idle_static(x) + idle_b(x + 1) + 801; }
std::unique_ptr<Shape> idle_shape(int) { return std::make_unique<Idler>(); }
int table[] = {121, 131, 141};
inline int in_source(int x) { static int calls = 151; return x + calls++; }
template <class T> static int local_template(T x) { return int(x) + 161; }
template <> struct Trait<Named> { static int id() { return 171; } };
static int own_forced(int x) { return forced(x) + forced_static(x) + Fast{x}.get() + 741; }
static int helper(int x) { /*b*//*d*/ switch (x % 4) { case 0: return 181; case 1: return 191; case 2: return 201; default: return x + 211; } }
static int still(int x) { /*t*/ return x + 651; }
static int guarded(int x) { /*b*//*d*/ try { std::string s = "xyz"; return still(x) + 661; } catch (int e) { return e + 2000; } }
std::unique_ptr<Shape> make(int n) { shared += n; return std::make_unique<Square>(n); }
int first() {
  /*b*//*d*/
  std::vector<Local> l(3, Local{{1, 2, 3, 4}}); std::vector<Named> n(2, Named{{221, 231}});
  int r = total(l) + total(n) + l[0].f() + n[0].k() + start + table[1] + in_source(1) + in_source(2);
  try { if (r > 0) throw Error(r); } catch (const Error &e) { r += e.code + e.what()[1]; }
  std::function<int(int)> f = [r](int x) { return x * 3 + r + 241; };
  std::map<std::string, Named> m; m["a251"] = n[0]; for (auto &[k, v] : m) r += k[1] + v.k();
  std::sort(n.begin(), n.end(), [](const Named &a, const Named &b) { return a.s[0] > b.s[0]; });
  thread_local int t = 261; t += 1;
  r += guarded(3) + own_forced(4) + all() + Value(6).kind();
  return /*u*/r + f(5) + apply([](int x) { return x + 271; }, 4) + helper(r) + local_template(2.5) + Box<Named>(n[0]).size() + Trait<Named>::id() + t + hidden + Box<int>::made++;
}
'''
B = '''#include "h.h"
struct Circle : Shape { int r = 301; int area() const override { return r + 311; } int twice() const override { return 321; } };
static int idle_data[] = {811, 821};
int idle_b(int x) { /*b*//*d*/ return idle_data[x & 1]++ + Idle<long>().get(x) + 831; }
static std::string text = "b331" + std::to_string(counter());
std::unique_ptr<Shape> other(int n) { auto c = std::make_unique<Circle>(); c->r += n; return c; }
int second() { /*b*//*d*/ std::vector<long> v{341, 351}; return /*u*/total(v) + int(text.size()) + text[2] + apply([](int x) { return x - 361; }, 9) + Box<int>::made + shared + Trait<int>::id() + forced_twice(5) + all() + pick(4) + deep::er::lam(3); }
'''
M = '''#include "h.h"
#include <cstdio>
int main() { int a = first(), b = second(), c = first(); auto s = make(3), o = other(4); printf("%d %d %d %d %d %d %d %d\\n", a, b, c, s->area(), s->twice(), o->area(), o->twice(), counter()); s.reset(); printf("%d\\n", first()); }
'''
extra = ['static int more{n}(int x) {{ std::vector<short> v(x, 2); return total(v) + {k}; }}\nint use{n} = more{n}(3);\n', 'int plain{n}() {{ return {k}; }}\n', 'struct New{n} {{ long a[{n} + 1]; operator int() const {{ return {k}; }} }};\nint nu{n} = total(std::vector<New{n}>(2));\n']


def write(name, text):
    with open(name, 'w', newline='\n') as f:
        f.write(text)


os.chdir(tempfile.mkdtemp())
text = {'h.h': H, 'a.cc': A, 'b.cc': B, 'main.cc': M}
for n, t in text.items():
    write(n, t)
body = ['static int s{n} = {k}; shared += s{n}++;', 'shared += [](int q) {{ return q + {k}; }}({n});', 'std::vector<int> v{n}(3, {k}); shared += v{n}[1] + int(v{n}.size());',
        'std::string t{n} = "k{k}"; t{n} += "x"; shared += t{n}[1];', 'shared += make({n})->area();', 'shared += pick({n}) + apply([](int q) {{ return q * {k}; }}, 2);', '\n\n  shared += {k};\n',
        'try {{ if (shared > {k}) throw {n}; }} catch (int e) {{ shared -= e; }}', 'shared ^= {k};', 'if (shared == {k}) return {n};', 'for (int i = 0; i < {n}; i++) shared += i * {k};',
        'struct L{n} {{ int v = {k}; int get() const {{ return v + 1; }} }}; shared += L{n}{{}}.get();', 'thread_local int l{n} = {k}; shared += l{n}++;', 'static const std::string c{n} = "c{k}"; shared += c{n}[2];', '']
last = 'a.cc'
bad = parts = headers = stays = 0
for step in range(count + 1):
    what = 'start'
    if step:
        name = last if rnd.random() < 0.6 else rnd.choice(['a.cc', 'a.cc', 'b.cc'] + ['h.h'] * 3) # often the same file again
        if name != 'h.h':
            last = name
        kind = rnd.random()
        numbers = [m for m in re.finditer(r'(?<![\w.])\d*1(?![\w.])|(?<=[abe])\d\d\d?(?=")', text[name]) if m.group() not in '10' and int(m.group()) > 10]
        if '/*t' in text[name] and rnd.random() < 0.15: # a function starts to throw, or stops
            k = rnd.randrange(1, 9)
            text[name] = text[name].replace('/*t*/', f'/*t{k}*/ if (x > 0) throw {k}; /*f*/') if '/*t*/' in text[name] else re.sub(r'/\*t\d.*?/\*f\*/', '/*t*/', text[name])
            what = f'{name}: throws or not'
        elif '/*u' in text[name] and kind < 0.15: # a function that nothing reached is used, or not any more
            k = rnd.choice(['idle_a(3)', 'idle_b(4)', 'idle_shape(1)->twice()', 'idle_in_header(5)', 'Idle<char>().get(6)'])
            text[name] = text[name].replace('/*u*/', f'/*u*/{k} + /*e*/') if '/*e*/' not in text[name] else re.sub(r'/\*u\*/.*?/\*e\*/', '/*u*/', text[name])
            what = f'{name}: uses something else'
        elif name != 'h.h' and rnd.random() < 0.6: # a function gets other code
            m = rnd.choice(list(re.finditer(r'/\*b\*/.*?/\*d\*/', text[name], re.S)))
            new = ' '.join(rnd.sample(body, rnd.randrange(1, 3))).format(n=step, k=step * 10 + 1)
            text[name] = text[name][:m.start()] + '/*b*/' + new + '/*d*/' + text[name][m.end():]
            what = f'{name}: other code in line {text[name][:m.start()].count(chr(10)) + 1}'
        elif kind < 0.75 or name == 'h.h':
            m = rnd.choice(numbers)
            text[name] = text[name][:m.start()] + str(rnd.randrange(1, 90) * 10 + 1) + text[name][m.end():]
            what = f'{name}: a number in line {text[name][:m.start()].count(chr(10)) + 1}'
        elif kind < 0.9:
            text[name] = text[name].replace('\nint ' + ('first' if name == 'a.cc' else 'second'), '\n' + rnd.choice(extra).format(n=step, k=step * 10 + 1) + 'int ' + ('first' if name == 'a.cc' else 'second'), 1)
            what = f'{name}: a new declaration'
        else:
            text[name] = text[name].replace('[4]', '[5]', 1) if '[4]' in text[name] else text[name].replace('short s[2]', 'int s[2]').replace('return 321', 'return 322')
            what = f'{name}: another layout'
        if rnd.random() < 0.5: # some saves come while the server compiles in the background
            time.sleep(rnd.random() * 0.2)
        write(name, text[name])
    # both compile at the same time, as the time does not matter here
    g = subprocess.Popen(f'for f in a b main; do g++ -std=c++20 {level} -c $f.cc & done; wait; g++ -o want a.o b.o main.o', shell=True, env=env, stderr=subprocess.PIPE)
    r = subprocess.run([W + '/gccplus', '-v', '-o', 'got', '--', '-std=c++20', level, 'main.cc', 'a.cc', 'b.cc'], env=env, capture_output=True, text=True, timeout=60)
    crashes += (r.stdout + r.stderr).count('internal compiler error') # the file compiled again without shared headers
    e = g.communicate()[1].decode()
    if g.returncode:
        sys.exit(f'the test program does not compile: {what}\n{e[:600]}')
    want, got = (subprocess.run(['./' + p], env=env, capture_output=True, text=True).stdout if os.path.exists(p) else '' for p in ('want', 'got'))
    parts += 'only functions of' in r.stderr and 'headers' not in r.stderr.split('only functions of')[1][:12]
    reused += sum(map(int, re.findall(r'functions: (\d+) as before', r.stderr)))
    headers += bool(re.search(r'only functions of \d+ headers', r.stderr))
    stays += 'from the compiler that stayed' in r.stderr
    if 'WHY' in os.environ:
        print(what, re.findall(r'whole file: .*|only functions.*|error: .*|new here: .*|from the compiler that stayed: .*', r.stderr), flush=True)
    if r.returncode or want != got:
        bad += 1
        print(f'WRONG after edit {step}, {what}: exit {r.returncode}\n want {want.split()}\n got  {got.split()}\n{r.stderr[:500]}')
        if bad > 3:
            break
subprocess.run([W + '/gccplus', '-stop'], env=env)
print(f'seed {seed}: {step} edits, {parts} in function mode, {headers} in header mode, {stays} from a compiler that stayed, {bad} wrong' + (f', {reused} functions as before' if reused else '') + (f', {crashes} CRASHES' if crashes else ''))
