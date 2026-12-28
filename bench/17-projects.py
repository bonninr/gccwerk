# Full builds and edits of Jolt Physics and Bullet with GCC, FTLC and gccplus: the files, flags and edits that Clangwerk is timed with
# Usage: 17-projects.py jolt|bullet ROUNDS LEVEL. The compilers take turns. The sources are in CAND (/root/gccplus/cand).
# Environment: J (jobs), SKIP=full (edits only), ONLY=header.of.all (edits with this name), EDITORS='GCC FTLC gccplus'
import glob, os, re, shutil, statistics, subprocess, sys, time
B = os.environ.get('W', '/root/gccplus'); os.environ.update(PATH=f'{B}/stock/bin:' + os.environ['PATH'], LD_LIBRARY_PATH=f'{B}/stock/lib64'); os.environ.setdefault('GCCPLUS_CC1', f'{B}/b-dev/gcc/cc1plus')
project, rounds, level = sys.argv[1], int(sys.argv[2]), sys.argv[3]
E = os.environ.get; gcc, ftlc, gccplus, J = 'g++', E('FTLC', f'{B}/ftlc'), E('GCCPLUS', f'{B}/gccplus'), E('J', '8')
W = f'{B}/work/{project}{level}'; shutil.rmtree(W, ignore_errors=True); os.makedirs(W); shutil.copytree(E('CAND', B + '/cand') + '/' + project, W + '/src', ignore=shutil.ignore_patterns('.git', 'data')); os.chdir(W + '/src')
P = {
 'jolt': dict(flags='-std=c++17 -I. -IUnitTests -DJPH_OBJECT_STREAM -mavx2 -mbmi -mpopcnt -mlzcnt -mf16c -mfma', dirs=['Jolt', 'UnitTests'], run=['-tc=*Vec*,*Mat44*,*Shape*,*Physics*'], extra='',
   edits=[('source file', 'Jolt/Physics/PhysicsSystem.cpp', r'(void PhysicsSystem::OptimizeBroadPhase\(\)\n\{)'), ('header of few files', 'Jolt/Physics/Collision/Shape/TaperedCapsuleShape.h', r'(GetTopRadius\(\) const\s*\{)'), ('header of all files', 'Jolt/Math/Vec3.inl', r'(float Vec3::Dot\(Vec3Arg inV2\) const\n\{)')]),
 'bullet': dict(flags='-std=c++17 -Isrc', dirs=['src/LinearMath', 'src/BulletCollision', 'src/BulletDynamics', 'src/BulletSoftBody'], run=[], extra='examples/HelloWorld/HelloWorld.cpp',
   edits=[('source file', 'src/BulletDynamics/Dynamics/btDiscreteDynamicsWorld.cpp', r'(void btDiscreteDynamicsWorld::updateActions\([^)]*\)\n\{)'), ('header of few files', 'src/BulletCollision/CollisionShapes/btCapsuleShape.h', r'(btScalar getHalfHeight\(\) const\n\t\{)'), ('header of all files', 'src/LinearMath/btVector3.h', r'(btScalar length2\(\) const\n\t\{)')]),
}[project]
files = sorted(f for d in P['dirs'] for f in glob.glob(d + '/**/*.cpp', recursive=True) if 'OpenCL' not in f) + P['extra'].split()
flags = P['flags'].split() + [level, '-w']
def gcc_build(out, edited=None): # after an edit as Ninja would: the files that depend on it, then the link
    os.makedirs('oc', exist_ok=True)
    def needs(f):
        try: return edited in open(f'oc/{f.replace("/", "_")}.d').read().replace('\\\n', ' ').replace(' ./', ' ').split()
        except FileNotFoundError: return True
    some = [f for f in files if not edited or needs(f)]; C_FILES.append(len(some))
    r = subprocess.run(['xargs', '-P', J, '-I{}', 'sh', '-c', f'{gcc} {" ".join(flags)} -MD -MF oc/$(echo {{}} | tr / _).d -c {{}} -o oc/$(echo {{}} | tr / _).o'], input='\n'.join(some), text=True, capture_output=True)
    return r if r.returncode else subprocess.run([gcc, '-fuse-ld=mold', '-o', out, *glob.glob('oc/*.o'), '-lpthread'], capture_output=True, text=True)
C_FILES = []
BUILD = {'GCC': gcc_build,
 'FTLC': lambda out: subprocess.run([ftlc, '-j', J, *flags, *files, '-o', out], capture_output=True, text=True),
 'gccplus': lambda out: subprocess.run([gccplus, '-v', '-j', J, '-objdir', 'ow', '-o', out, '--', *flags, *files, '-lpthread'], capture_output=True, text=True)}
def clean():
    if os.path.exists(gccplus): subprocess.run([gccplus, '-stop', '-objdir', 'ow'], capture_output=True)
    shutil.rmtree('ow', ignore_errors=True); shutil.rmtree('oc', ignore_errors=True)
def result(app):
    try: r = subprocess.run(['./' + app, *P['run']], capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.TimeoutExpired) as e: return repr(e)[:80]
    text = '\n'.join(l for l in r.stdout.splitlines() if 'assertions' in l or 'test cases' in l) if project == 'jolt' else str(hash(r.stdout)) + ' ' + r.stdout[-60:]
    return f'exit {r.returncode}, {" ".join(text.split())}'
print(f'{project}: {len(files)} files, {level}', flush=True); T, results, last = {}, {}, {}
for turn in range(0 if E('SKIP') == 'full' else rounds):
    for name, build in BUILD.items():
        if name == 'GCC' and (E('SKIP') == 'gcc' or turn): continue
        clean(); out = 'app-' + name; time.sleep(.5); t = time.time(); r = build(out); T.setdefault(name, []).append(time.time() - t)
        if r.returncode: print(f'{name} fails: exit {r.returncode}, {(r.stderr + r.stdout)[-600:]}', flush=True)
        elif not turn: results[name] = result(out)
for name, v in T.items(): print(f'full build   {name:10} median {statistics.median(v):6.2f} s  ({" ".join("%.2f" % x for x in v)})  {results.get(name)}', flush=True)
clean(); EDITORS = E('EDITORS', 'GCC FTLC gccplus').split()
if 'gccplus' in EDITORS: BUILD['gccplus']('app-gccplus')
if 'GCC' in EDITORS: gcc_build('app-GCC')
time.sleep(4); n = 0; U = {}; C = {} # gccplus is last in each turn: it works in the background after its answer
for turn in range(rounds):
    for what, path, new in P['edits']:
        if not re.search(E('ONLY', ''), what): continue
        n += 1; text = open(path, newline='').read(); text = re.sub(r' static volatile int gccplus_\d+ = \d+; \(void\)gccplus_\d+;', '', text) # a function that the project uses gets other code
        text, found = re.subn(new, lambda m: f'{m[1]} static volatile int gccplus_{n} = {n}; (void)gccplus_{n};', text.replace('\r\n', '\n'), count=1); assert found == 1, path
        open(path, 'w', newline='\n').write(text)
        for name in EDITORS:
            t = time.time(); r = gcc_build('app-GCC', path) if name == 'GCC' else BUILD[name]('app-' + name); U.setdefault((what, name), []).append(time.time() - t)
            if name == 'gccplus': open(f'../log.{n}', 'w').write(r.stderr + r.stdout); compiled = re.findall(r'^(\d+) files \(', r.stderr + r.stdout, re.M); C.setdefault(what, []).append(compiled[-1] if compiled else '0')
            if r.returncode: print(f'{name} fails after an edit: {what}: {(r.stderr + r.stdout)[-300:]}', flush=True)
        time.sleep(3)
for (what, name), v in U.items(): print(f'{what:20} {name:10} median {statistics.median(v):6.2f} s  ({" ".join("%.2f" % x for x in v)})' + (f'  files compiled: {" ".join(C[what])}' if name == 'gccplus' else ''), flush=True)
again = {name: result('app-' + name) for name in EDITORS}; print('after the edits:', again); clean()
