#!/usr/bin/env python3
# Times of GCC, gccplus and FTLC for RocksDB with -O0. The compilers take turns.
# Usage: 16-compare.py builds|edits [rounds]. "edits" needs finished builds of gccplus and GCC. Every edit is taken back.
# ftlc has no state between builds unless FTLC_OPTIONS asks for it, so an edit is a full build there.
import os, re, shutil, statistics, subprocess, sys, time
W = os.environ.get('W', '/root/gccplus'); H = os.path.dirname(os.path.realpath(__file__)); R = W + '/src/rocksdb'; os.chdir(R)
what, rounds = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 3
count = subprocess.run(['bash', H + '/03-rocksdb.sh', 'list'], capture_output=True, text=True, check=True).stdout.strip()
script = open(H + '/03-rocksdb.sh').read(); FL = re.search(r'^FL=\((.*?)\)$', script, re.M | re.S)[1].split()
S = open('/tmp/lib.txt').read().split() + ['examples/simple_example.cc']; LIBS = ['-lpthread', '-ldl']
env = dict(os.environ, PATH=f'{W}/stock/bin:' + os.environ['PATH'], LD_LIBRARY_PATH=f'{W}/stock/lib64', GCCPLUS_CC1=os.environ.get('GCCPLUS_CC1', f'{W}/b-dev/gcc/cc1plus'))
def run(cmd): return subprocess.run(cmd, capture_output=True, text=True, env=env)
def gccplus(f=None, *more): return run([W + '/gccplus', '-v', '-objdir', W + '/o-plus', '-o', W + '/app.gccplus', *more, '--', *FL, *S, *LIBS])
def ftlc(f=None): return run([W + '/ftlc', *os.environ.get('FTLC_OPTIONS', '').split(), *FL, *S, *LIBS, '-o', W + '/app.ftlc'])
def gcc(f):
    r = run(['g++', *FL, '-c', f, '-o', f'{W}/o-stock/{f.replace("/", "_")}.o'])
    return r if r.returncode else run(['bash', '-c', f'g++ -fuse-ld=mold -o {W}/app.gcc {W}/o-stock/*.o ' + ' '.join(LIBS)])
def app(name):
    shutil.rmtree('/tmp/rocksdb_simple_example', ignore_errors=True)
    r = run([f'{W}/app.{name}']); return f'exit {r.returncode}' + (' ' + (r.stdout + r.stderr)[-80:] if r.returncode else '')
T, bad = {}, 0
def timed(case, name, build, *a):
    global bad
    t = time.time(); r = build(*a); T.setdefault((case, name), []).append(time.time() - t)
    if r.returncode: bad += 1; print(f'{name} fails: {case}: {(r.stderr + r.stdout)[-400:]}', flush=True)
    if name == 'gccplus': return 'functions' if 'only functions of' in r.stderr + r.stdout else 'whole files'
print(count, 'files, -O0', flush=True)
if what == 'builds':
    for i in range(rounds):
        timed('full build', 'FTLC', ftlc)
        if i == 0 or rounds < 3: timed('full build', 'gccplus', gccplus, None, '-fresh'); time.sleep(3)
else:
    assert not gcc('port/stack_trace.cc').returncode; assert not gccplus().returncode
    EDITS = [('coding.cc', 'util/coding.cc', 'const char* GetVarint32PtrFallback('), ('memtable.cc', 'db/memtable.cc', 'size_t MemTable::ApproximateMemoryUsage('),
      ('version_set.cc', 'db/version_set.cc', 'void VersionSet::AppendVersion('), ('db_impl.cc', 'db/db_impl/db_impl.cc', 'Status DBImpl::GetImpl('), ('version_set.cc, new function', 'db/version_set.cc', None)]
    keep = {f: open(f, newline='').read() for _, f, _ in EDITS}; how = {}
    try:
        for name, build in (('gccplus', gccplus), ('FTLC', ftlc)): timed('nothing changed', name, build)
        for i in range(rounds):
            for case, f, start in EDITS:
                text = keep[f]
                if start: at = text.index('{\n', text.index('\n' + start)) + 2; text = text[:at] + f'  {{ static volatile int edit_{i} = {i}; (void)edit_{i}; }}\n' + text[at:]
                else: text += f'static int edit_{i}() {{ return {i}; }}\nint edit_use = edit_{i}();\n'
                open(f, 'w', newline='\n').write(text)
                timed(case, 'FTLC', ftlc, f)
                if i == 0: timed(case, 'GCC', gcc, f)
                how.setdefault(case, []).append(timed(case, 'gccplus', gccplus, f)) # last: it works in the background after its answer
                open(f, 'w', newline='').write(keep[f]); gccplus(); time.sleep(1.5) # not timed: takes the edit back, then lets the background work start
        print('gccplus compiled:', how)
    finally:
        for f, text in keep.items(): open(f, 'w', newline='').write(text)
    assert not gccplus().returncode
for (case, name), v in T.items(): print(f'{case:30} {name:8} median {statistics.median(v):6.2f} s  ({" ".join("%.2f" % x for x in v)})')
print('programs:', {n: app(n) for n in ('gccplus', 'FTLC'.lower()) + (('gcc',) if what == 'edits' else ())}, 'failures:', bad)
