"""Compares the machine code of every function with that of plain GCC. Usage: 21-same-code.py PLAIN_DIR GCCWERK_DIR (folders with .o files)"""
import collections, concurrent.futures, pathlib, re, subprocess, sys


def functions(path):
    text = subprocess.run(['objdump', '-dr', '--no-show-raw-insn', '-j', '.text', '-w', str(path)], capture_output=True, text=True).stdout
    sections = subprocess.run(['objdump', '-dr', '--no-show-raw-insn', '-w', str(path)], capture_output=True, text=True).stdout
    found, name, start, body = {}, None, 0, []
    for line in (sections or text).split('\n') + ['0 <>:']:
        m = re.match(r'([0-9a-f]+) <(.*)>:$', line)
        if m:
            if name:
                while body and re.match(r'(nop|xchg +%ax,%ax|data16|cs nop)', body[-1]):
                    body.pop()  # padding between functions
                found[name] = '\n'.join(body)
            start, name, body = int(m[1], 16), m[2], []
            continue
        m = re.match(r' *([0-9a-f]+):\t(.*)', line)
        if not m:
            continue
        code = m[2]
        # places in the function count from its start. Places of constants and names of local data depend on the rest of the file
        code = re.sub(r'\b([0-9a-f]+) <([^>+]*)(\+0x[0-9a-f]+)?>', lambda t: '<%s>' % ('+%x' % (int(t[1], 16) - start) if t[2] == name else ''), code)
        code = re.sub(r'#.*?(?=\t|$)', '', code)
        code = re.sub(r'(R_X86_64_\w+)\t(\.[\w.]+)([+-]0x[0-9a-f]+)?', lambda t: t[1] + '\t' + re.sub(r'\..*', '', t[2][1:]), code)
        code = re.sub(r'\t[0-9a-f]+: (R_X86)', r'\t\1', code)
        body.append(re.sub(r'\s+', ' ', code).strip())
    return found


def load(folder):
    all_of = collections.defaultdict(set)
    files = sorted(pathlib.Path(folder).glob('*.o'))
    with concurrent.futures.ProcessPoolExecutor(6) as pool:
        for found in pool.map(functions, files):
            for name, body in found.items():
                all_of[name].add(body)
    return len(files), all_of


if __name__ == '__main__':
    (n, plain), (m, ours) = load(sys.argv[1]), load(sys.argv[2])
    both = plain.keys() & ours.keys()
    differ = [f for f in sorted(both) if not ours[f] <= plain[f]]
    print(f'{n} and {m} objects, {len(plain)} and {len(ours)} functions, {len(both)} in both: {len(both) - len(differ)} identical, {len(differ)} differ')
    print(f'only in plain GCC: {len(plain.keys() - ours.keys())}, only here: {len(ours.keys() - plain.keys())}')
    for f in sorted(ours.keys() - plain.keys())[:5]:
        print('only here:', f[:140])
    for f in differ[:int(sys.argv[3]) if len(sys.argv) > 3 else 6]:
        a, b = min(plain[f], key=len).split('\n'), min(ours[f] - plain[f], key=len).split('\n')
        k = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
        print(f'{f[:110]}: {len(a)} and {len(b)} instructions, first at {k}:\n    plain {a[k:k + 2]}\n    here  {b[k:k + 2]}')
