"""Compares object files with those of the unpatched GCC, byte for byte. Usage: 22-identical.py CC1PLUS [every n-th file] [project ...]
The other compiler gets the same command, so that every difference counts, also in debug information and the version text. ONLY=pattern picks files"""
import concurrent.futures, glob, hashlib, os, re, subprocess, sys, tempfile
W = os.environ.get('W', '/root/gccplus')
env = dict(os.environ, PATH=W + '/stock/bin:' + os.environ['PATH'], LD_LIBRARY_PATH=W + '/stock/lib64')
projects = {
    'jolt': (W + '/cand/jolt', '-std=c++17 -I. -IUnitTests -DJPH_OBJECT_STREAM -mavx2 -mbmi -mpopcnt -mlzcnt -mf16c -mfma', ['Jolt/**/*.cpp', 'UnitTests/**/*.cpp']),
    'bullet': (W + '/cand/bullet', '-std=c++17 -Isrc', ['src/LinearMath/**/*.cpp', 'src/BulletCollision/**/*.cpp', 'src/BulletDynamics/**/*.cpp']),
    'rocksdb': (W + '/src/rocksdb', '-std=c++20 -Iinclude -I. -DROCKSDB_PLATFORM_POSIX -DROCKSDB_LIB_IO_POSIX -DOS_LINUX', ['*/**/*.cc'])}
store = W + '/identical'
os.makedirs(store, exist_ok=True)
with open(glob.glob(W + '/stock/libexec/gcc/*/*/cc1plus')[0], 'rb') as f:
    stock = hashlib.sha256(f.read()).hexdigest()
levels = ['-O0', '-O0 -g', '-O2', '-O2 -g']


def same(job):
    project, file, level, number = job
    folder, flags, _ = projects[project]
    out = f'{temporary}/{number}.o'

    def result(*extra):
        r = subprocess.run(['g++', *extra, *flags.split(), *level.split(), '-w', '-c', file, '-o', out], cwd=folder, env=env, capture_output=True, text=True)
        if r.returncode:
            return 'failed'
        with open(out, 'rb') as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        os.unlink(out)
        return digest
    # The result of the unpatched GCC is stored for the text that it compiles, with all headers, and the command
    text = subprocess.run(['g++', *flags.split(), *level.split(), '-w', '-E', file], cwd=folder, env=env, capture_output=True).stdout
    key = hashlib.sha256(repr((folder, file, flags, level, stock)).encode() + text).hexdigest()
    path = f'{store}/{key}'
    if os.path.exists(path):
        plain = open(path).read()
    else:
        plain = result()
        with open(f'{path}.{os.getpid()}.{number}', 'w') as f:
            f.write(plain)
        os.replace(f'{path}.{os.getpid()}.{number}', path)
    return project, level, file, plain == result(f'-B{temporary}/'), plain == 'failed'


if __name__ == '__main__':
    step = int(sys.argv[2]) if len(sys.argv) > 2 else 1
    with tempfile.TemporaryDirectory() as temporary:
        os.symlink(sys.argv[1], temporary + '/cc1plus')
        jobs, count, bad = [], {}, 0
        for project in sys.argv[3:] or projects:
            folder, _, patterns = projects[project]
            files = [f for p in patterns for f in sorted(glob.glob(p, root_dir=folder, recursive=True)) if not re.search('_test|bench|java|port/win|fuzz|third-party', f) and re.search(os.environ.get('ONLY', ''), f)]
            jobs += [(project, f, level, 0) for k, f in enumerate(files) for i, level in enumerate(levels) if (k + i) % step == 0]
        jobs = [(p, f, l, n) for n, (p, f, l, _) in enumerate(jobs)]
        with concurrent.futures.ThreadPoolExecutor(int(os.environ.get('J', 6))) as pool:
            for project, level, file, good, failed in pool.map(same, jobs):
                c = count.setdefault((project, level), [0, 0, 0])
                c[2 if failed and good else 0 if good else 1] += 1
                if not good:
                    bad += 1
                    print('DIFFERS', project, level, file, flush=True)
        for (project, level), (good, wrong, failed) in count.items():
            print(f'{project} {level}: {good} identical, {wrong} differ' + (f', {failed} do not compile with either' if failed else ''))
    sys.exit(bad != 0)
