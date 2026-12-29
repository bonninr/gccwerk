"""Times gccplus -identical and the unpatched GCC on whole projects, full builds and edits of one file, both with mold, and compares all objects.
Usage: 25-identical-projects.py GCCPLUS CC1PLUS LEVEL project... (J: jobs, RECENT: the edited files changed before the build)"""
import concurrent.futures, glob, importlib.util, os, random, re, shutil, signal, statistics, subprocess, sys, time
here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('identical', here + '/22-identical.py')
identical = importlib.util.module_from_spec(spec)
spec.loader.exec_module(identical)
gccplus, cc1, level = sys.argv[1], sys.argv[2], sys.argv[3]
env = dict(identical.env, GCCPLUS_CC1=cc1)
PAUSE = 4
threads = int(os.environ.get('J', os.cpu_count()))
signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))  # puts the edited file back


def run(cmd, folder):
    t = time.time()
    p = subprocess.run(cmd, cwd=folder, env=env, capture_output=True, text=True)
    return time.time() - t, p


for project in sys.argv[4:]:
    folder, flags, patterns = identical.projects[project]
    flags = [*flags.split(), *level.split(), '-w', '-fPIC']
    files = [f for p in patterns for f in sorted(glob.glob(p, root_dir=folder, recursive=True)) if not re.search('_test|bench|java|port/win|fuzz|third-party|edited_|tools/|db_stress', f)]
    if project == 'rocksdb':  # the library and one program
        files = subprocess.run(['bash', here + '/03-rocksdb.sh', 'files'], env=env, capture_output=True, text=True).stdout.split()
        flags = subprocess.run(['bash', here + '/03-rocksdb.sh', 'flags'], env=env, capture_output=True, text=True).stdout.split() + ['-fPIC']
    out = f'/tmp/identical-{project}'
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out + '/plain')
    failed = set()

    def plain(f):
        if run(['g++', *flags, '-c', f, '-o', f'{out}/plain/{f.replace("/", "_")}.o'], folder)[1].returncode:
            failed.add(f)

    def link():
        return run(['g++', '-shared', '-fuse-ld=mold', '-o', out + '/plain.so', *(f'{out}/plain/{f.replace("/", "_")}.o' for f in files if f not in failed)], folder)[0]

    def compare(i):
        with open(f'{out}/plain/{files[i].replace("/", "_")}.o', 'rb') as a, open(f'{out}/o/{i}.o', 'rb') as b:
            return a.read() == b.read()
    t = time.time()
    with concurrent.futures.ThreadPoolExecutor(threads) as pool:
        list(pool.map(plain, files))
    link()
    theirs = time.time() - t
    if failed:
        print('do not compile with GCC:', sorted(failed)[:9])
        files = [f for f in files if f not in failed]
    chosen = random.Random(5).sample(range(len(files)), 5)
    if os.environ.get('RECENT'):  # as if they were edited before the server started
        for i in chosen:
            os.utime(f'{folder}/{files[i]}')
    ours = [gccplus, '-identical', '-v', '-j', str(threads), '-objdir', out + '/o', '-o', out + '/ours.so', '--', *flags, '-shared', *files]
    mine, p = run(ours, folder)
    wrong = [files[i] for i in range(len(files)) if not compare(i)]
    print(f'{project} {level}: {len(files)} files, full build {mine:.1f} s, plain GCC {theirs:.1f} s, exit {p.returncode}, {len(wrong)} objects differ {wrong[:5]}', flush=True)
    if p.returncode:
        print(p.stderr[-800:])
    times = {'first edit': [], 'later edits': [], 'plain GCC': []}
    try:
        time.sleep(PAUSE)
        for i in chosen:
            path = f'{folder}/{files[i]}'
            with open(path) as f:
                text = f.read()
            try:
                for n in range(3):
                    with open(path, 'w') as f:
                        f.write(text + f'\nint gccplus_edit_{n}(int x) {{ return x * {n + 3}; }}\n')
                    a, p = run(ours, folder)
                    time.sleep(PAUSE)  # compilers that start ahead do not slow down plain GCC
                    t = time.time()
                    plain(files[i])
                    link()
                    times['plain GCC'].append(time.time() - t)
                    times['later edits' if n else 'first edit'].append(a)
                    if p.returncode or not compare(i):
                        print('WRONG', files[i], p.stderr[-500:])
            finally:
                with open(path, 'w') as f:
                    f.write(text)
        print('  ' + ', '.join(f'{k}: median {statistics.median(v):.2f} s ({min(v):.2f} to {max(v):.2f})' for k, v in times.items()), p.stderr.strip()[-160:])
    finally:
        run([gccplus, '-stop', '-objdir', out + '/o'], folder)
        shutil.rmtree(out)
