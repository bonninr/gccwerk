"""Builds a part of Bullet with gccplus -identical, edits it at random, and compares every object with that of the unpatched GCC, byte for byte.
Usage: 24-identical-builds.py GCCPLUS CC1PLUS FILES EDITS SEED [flags]"""
import concurrent.futures, importlib.util, os, random, re, shutil, subprocess, sys, threading, time
here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('identical', here + '/22-identical.py')
identical = importlib.util.module_from_spec(spec)
spec.loader.exec_module(identical)
gccplus, cc1, count, edits, seed = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
level = sys.argv[6] if len(sys.argv) > 6 else '-O0'
r = random.Random(seed)
top = f'/tmp/identical-build-{seed}-{os.getpid()}'
shutil.copytree(identical.W + '/cand/bullet/src', top + '/src')
os.makedirs(top + '/first')  # searched before src, empty at first
flags = '-std=c++17 -Inew -Ifirst -Isrc -fPIC'
identical.projects['build'] = (top, flags, [])
files = sorted(r.sample([os.path.relpath(os.path.join(d, f), top) for d, _, fs in os.walk(top + '/src') for f in fs if f.endswith('.cpp') and re.search('LinearMath|BulletCollision|BulletDynamics', d)], count))
env = dict(identical.env, GCCPLUS_CC1=cc1)
command = [gccplus, '-identical', '-v', '-objdir', top + '/o', '-o', top + '/app.so', '--', *flags.split(), *level.split(), '-w', '-shared', *files]


def build():
    t = time.time()
    p = subprocess.run(command, cwd=top, env=env, capture_output=True, text=True)
    return p.returncode, time.time() - t, p.stderr


def check(i):
    file = files[i]
    r = subprocess.run(['g++', *flags.split(), *level.split(), '-w', '-c', file, '-o', f'{top}/plain{i}.o'], cwd=top, env=identical.env, capture_output=True)
    if r.returncode:
        return 'error'
    with open(f'{top}/plain{i}.o', 'rb') as a, open(f'{top}/o/{i}.o', 'rb') as b:
        return 'same' if a.read() == b.read() else 'DIFFERS'


def change(n):
    kind = r.choice(['source', 'source', 'source', 'source', 'header', 'include', 'shadow', 'unshadow', 'error', 'again', 'touch', 'folder', 'during'])
    path = f'{top}/{r.choice(files if r.random() < .5 else files[:3])}'
    text = open(path).read()
    headers = re.findall(r'#include "([^"]+\.h)"', text)
    if kind == 'source':
        open(path, 'a').write(r.choice([f'\nint added_{n}(int x) {{ return x * {n}; }}\n', '\n\n// comment\n', f'\ntemplate <class T> T t_{n}(T x) {{ return x + {n}; }}\nfloat u_{n}() {{ return t_{n}(1.5f); }}\n']))
    elif kind == 'include':
        open(path, 'w').write(r.choice(['#include <vector>\n', '\n', '// first\n', f'#define FIRST_{n} 1\n']) + text)
    elif kind == 'error':
        open(path, 'a').write('\nint wrong = undeclared;\n')
        return kind, lambda: open(path, 'w').write(text)
    elif kind == 'touch':
        os.utime(path)
    elif kind in ('header', 'shadow') and headers:
        name = r.choice(headers)
        found = next((p for p in (f'{os.path.dirname(path)}/{name}', f'{top}/first/{name}', f'{top}/src/{name}') if os.path.exists(p)), None)
        if found and kind == 'header':
            h = open(found).read()
            k = h.rfind('#endif')
            open(found, 'w').write(h[:k] + f'inline int in_header_{n}(int x) {{ return x + {n}; }}\nstatic int each_{n} = {n};\n' + h[k:])
        elif found and found.startswith(top + '/src/' + name):
            os.makedirs(os.path.dirname(f'{top}/first/{name}'), exist_ok=True)
            h = open(found).read()
            k = h.rfind('#endif')
            open(f'{top}/first/{name}', 'w').write(h[:k] + f'static int shadow_{n} = {n};\n' + h[k:])
    elif kind == 'folder':  # that the flags name, but that is not there at first
        if os.path.exists(top + '/new'):
            shutil.rmtree(top + '/new')
        elif headers and os.path.exists(f'{top}/src/{headers[0]}'):
            os.makedirs(os.path.dirname(f'{top}/new/{headers[0]}'))
            shutil.copy(f'{top}/src/{headers[0]}', f'{top}/new/{headers[0]}')
            open(f'{top}/new/{headers[0]}', 'a').write(f'\nstatic int in_new_{n} = {n};\n')
    elif kind == 'during':  # another text while the first one compiles, and back
        open(path, 'a').write(f'\nint added_{n}(int x) {{ return x - {n}; }}\n')
        after = open(path).read()
        def other():
            for _ in range(8):
                time.sleep(r.random() * .05)
                open(path, 'w').write(after + '\nint for_a_moment() { return 1; }\n')
                time.sleep(r.random() * .03)
                open(path, 'w').write(after)
        t = threading.Thread(target=other)
        t.start()
        build()
        t.join()
    elif kind == 'unshadow':
        for d, _, fs in os.walk(top + '/first'):
            for f in fs:
                os.unlink(os.path.join(d, f))
                return kind, None
    return kind, None


bad, objects, own, waited, chances = 0, 0, [], 0, 0
try:
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        for n in range(edits + 1):
            kind, undo = change(n) if n else ('full build', None)
            time.sleep(.02)
            code, seconds, said = build()
            results = list(pool.map(check, range(count)))
            objects += results.count('same')
            compiled = re.search(r'identical: (\d+) files, compile ([\d.]+) s .*?(\d+) compilers wait', said)
            wrong = results.count('DIFFERS') and (code == 0 or 'error' not in results) or (code != 0) != ('error' in results)
            waited += bool(compiled and int(compiled[3]))
            chances += kind == 'source' and code == 0
            if kind == 'source' and compiled and compiled[1] == '1':
                own.append(float(compiled[2]))
            print(f'{n} {kind}: exit {code}, {seconds:.2f} s, ' + (f'{compiled[1]} compiled, {compiled[3]} wait, ' if compiled else '') + ', '.join(f'{results.count(x)} {x}' for x in sorted(set(results))) + (' WRONG' if wrong else ''), flush=True)
            if wrong:
                bad += 1
                print([files[i] for i, x in enumerate(results) if x == 'DIFFERS'][:3], said[-600:])
            if undo:
                undo()
finally:
    subprocess.run([gccplus, '-stop', '-objdir', top + '/o'], env=env, cwd=top)
    if not bad:
        shutil.rmtree(top)
if chances > 1 and not waited:
    bad += 1
    print('no compiler ever waited: WRONG')
print(f'seed {seed} {level}: {objects} identical objects, {bad} wrong, a compiler waits after {waited} builds; one edited file: {sorted(own)}')
sys.exit(bad != 0)
