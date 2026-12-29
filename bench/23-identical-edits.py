"""Edits files at random and compiles them with a waiting compiler. Each object must be the same as that of the unpatched GCC, byte for byte.
Usage: 23-identical-edits.py CC1PLUS FILES EDITS SEED [project ...]"""
import concurrent.futures, glob, hashlib, importlib.util, os, random, re, shlex, shutil, signal, socket, subprocess, sys, tempfile, time
here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('identical', here + '/22-identical.py')
identical = importlib.util.module_from_spec(spec)
spec.loader.exec_module(identical)
env, projects = identical.env, identical.projects
levels = os.environ['LEVELS'].split(',') if 'LEVELS' in os.environ else identical.levels
cc1, count, edits, seed = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4])


def last_include(text):
    place = 0
    for m in re.finditer(rb'^[ \t]*#[ \t]*include\b[^\n]*\n', text, re.M):
        place = m.end()
    return place


def edit(text, place, r, n):
    head, lines = text[:place], text[place:].split(b'\n')
    kind = r.choice(['number', 'statement', 'function', 'blank', 'delete', 'comment'])
    inside = [i for i, l in enumerate(lines) if re.match(rb'^[ \t]+[\w:>.()\[\]*& =,-]+;$', l) and not re.match(rb'^\s*(using|typedef|friend|template|virtual|static|return|break|public|private|case|goto)\b', l)]
    numbers = [i for i, l in enumerate(lines) if re.search(rb'[=<>(,] ?\d+\b', l) and not l.lstrip().startswith((b'#', b'//', b'*', b'case'))]
    if kind == 'number' and numbers:
        i = r.choice(numbers)
        lines[i] = re.sub(rb'([=<>(,] ?)(\d+)\b', lambda m: m[1] + str(r.randrange(1, 99)).encode(), lines[i], count=1)
    elif kind == 'statement' and inside:
        i = r.choice(inside)
        lines[i] += b' { static volatile int edited_%d = %d; edited_%d = edited_%d + 1; }' % (n, n, n, n)
    elif kind == 'delete' and inside:
        del lines[r.choice(inside)]
    elif kind == 'blank':
        lines[r.randrange(len(lines)):0] = [b''] if not any(l.endswith(b'\\') for l in lines) else []
    elif kind == 'comment':
        lines[-1:-1] = [b'// edit %d' % n]
    else:
        lines.append(b'template <class T> static T edited_%d(T x) { auto f = [&] { return x * %d; }; return f(); }\nint edit_%d(int x) { return edited_%d(x) + (int) edited_%d(1.5); }\n' % (n, n, n, n, n))
        kind = 'function'
    return head + b'\n'.join(lines), kind


def one(job):
    project, file, level, number = job
    folder, flags, _ = projects[project]
    r, bad, done, times, plain_times, failed, kinds = random.Random(f'{seed} {file} {level}'), [], 0, [], [], 0, {}
    path = f'{os.path.dirname(folder + "/" + file)}/edited{os.getpid()}_{number}.cc'  # next to the file, for its headers
    out = f'{temporary}/{number}.o'
    text = open(folder + '/' + file, 'rb').read()
    place = last_include(text)
    command = ['g++', *flags.split(), *level.split(), '-w', '-c', path, '-o', out]
    waiting = None
    try:
        open(path, 'wb').write(text)
        dry = subprocess.run(command + ['-###'], cwd=folder, env=env, capture_output=True, text=True).stderr
        lines = [shlex.split(l) for l in dry.split('\n') if l.startswith(' ')]
        compiler, assembler = (next(l for l in lines if os.path.basename(l[0]) == n) for n in ('cc1plus', 'as'))
        compiler[0], compiler[compiler.index('-o') + 1] = cc1, f'{temporary}/{number}.s'
        k = assembler.index('-o')
        del assembler[k:k + 2]
        assembler = assembler[:-1]
        ours, theirs = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        started = time.time()
        waiting = subprocess.Popen(compiler, cwd=folder, env=dict(env, GCCPLUS_SPLIT=f'{theirs.fileno()} {place}', GCCPLUS_AS='\n'.join(assembler)), pass_fds=[theirs.fileno()], stderr=subprocess.DEVNULL)
        theirs.close()
        answer = ours.recv(5000).decode().strip('\0') if place else 'N'
        if not answer.startswith('W'):
            return project, level, file, 'does not split', [], [], 0, {}
        place = int(answer.split()[1])
        first = time.time() - started
        for n in range(edits + 1):
            if n:
                new, kind = edit(text, place, r, n)
                open(path, 'wb').write(new)
                kinds[kind] = kinds.get(kind, 0) + 1
            t = time.time()
            ours.send(out.encode() + b'\0')
            status = int(ours.recv(5000).decode().strip('\0').split()[1])
            times.append(time.time() - t)
            mine = hashlib.sha256(open(out, 'rb').read()).hexdigest() if not status else 'failed'
            t = time.time()
            plain = subprocess.run(command, cwd=folder, env=env, capture_output=True)
            plain_times.append(time.time() - t)
            theirs_is = hashlib.sha256(open(out, 'rb').read()).hexdigest() if not plain.returncode else 'failed'
            if mine != theirs_is:
                bad.append(f'edit {n}: {status} {plain.returncode}')
                shutil.copy(path, f'{keep}/{number}_{n}.cc')
            elif plain.returncode:
                failed += 1
            else:
                text = open(path, 'rb').read()
            done += 1
        return project, level, file, bad or 'good', times, plain_times, failed, kinds
    except Exception as e:
        return project, level, file, [repr(e)], times, plain_times, failed, kinds
    finally:
        if waiting:
            waiting.kill()
            waiting.wait()
        os.path.exists(path) and os.unlink(path)


if __name__ == '__main__':
    keep = '/tmp/identical-bad'
    shutil.rmtree(keep, ignore_errors=True)
    os.makedirs(keep)
    with tempfile.TemporaryDirectory() as temporary:
        jobs = []
        for project in sys.argv[5:] or projects:
            folder, _, patterns = projects[project]
            files = [f for p in patterns for f in sorted(glob.glob(p, root_dir=folder, recursive=True)) if not re.search('_test|bench|java|port/win|fuzz|third-party|/edited', f)]
            for f in random.Random(seed).sample(files, count):
                jobs.append((project, f, levels[len(jobs) % len(levels)], len(jobs)))
        total, wrong, ours, plain, refused, broken = 0, 0, {}, {}, 0, 0
        with concurrent.futures.ThreadPoolExecutor(int(os.environ.get('J', 5))) as pool:
            for project, level, file, result, times, plain_times, failed, kinds in pool.map(one, jobs):
                total, broken = total + len(times), broken + failed
                ours.setdefault(project, []).extend(times)
                plain.setdefault(project, []).extend(plain_times)
                refused += result == 'does not split'
                if isinstance(result, list):
                    wrong += len(result)
                    print('WRONG', project, level, file, result[:3], flush=True)
                elif times:
                    print(f'{project} {level} {file}: {len(times)} identical ({failed} with errors in both), {sorted(times)[len(times) // 2]:.2f} s, plain GCC {sorted(plain_times)[len(times) // 2]:.2f} s', flush=True)
        print(f'{total} objects, {wrong} wrong, {broken} with errors in both, {refused} files do not split')
        for p in ours:
            if ours[p]:
                a, b = sorted(ours[p]), sorted(plain[p])
                print(f'{p}: median {a[len(a) // 2]:.2f} s, plain GCC {b[len(b) // 2]:.2f} s')
    sys.exit(wrong != 0)
