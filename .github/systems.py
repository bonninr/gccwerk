"""Writes the build and test jobs for the systems in the first argument, as outputs of a workflow step"""
import json, sys
x86, arm = 'ubuntu-24.04', 'ubuntu-24.04-arm'
# AlmaLinux 8 has glibc 2.28, so that its packages also run on every newer system
builds = [
    dict(system='x86_64-linux', runner=x86, image='almalinux:8', triplet=''),
    dict(system='aarch64-linux', runner=arm, image='almalinux:9', triplet=''),
    dict(system='x86_64-linux-musl', runner=x86, image='alpine:3.22', triplet=''),
    dict(system='aarch64-linux-musl', runner=arm, image='alpine:3.22', triplet=''),
    dict(system='riscv64-linux', runner=x86, image='ubuntu:24.04', triplet='riscv64-linux-gnu'),
    dict(system='ppc64le-linux', runner=x86, image='ubuntu:24.04', triplet='powerpc64le-linux-gnu'),
    dict(system='s390x-linux', runner=x86, image='ubuntu:24.04', triplet='s390x-linux-gnu'),
    dict(system='loongarch64-linux', runner=x86, image='ubuntu:24.04', triplet='loongarch64-linux-gnu'),
]
emulated = {'riscv64-linux': 'riscv64', 'ppc64le-linux': 'ppc64le', 's390x-linux': 's390x', 'loongarch64-linux': 'loong64'}
wanted = {s.strip() for s in sys.argv[1].split(',')}
names = {b['system'] for b in builds}
if wanted != {'all'} and not wanted <= names:
    sys.exit(f'unknown: {", ".join(sorted(wanted - names))}')
builds = [b for b in builds if wanted == {'all'} or b['system'] in wanted]
tests = [dict(system=b['system'], runner=b['runner'], emulated=emulated.get(b['system'], ''), edits=b['image'].startswith('almalinux')) for b in builds]
print('build=' + json.dumps(builds))
print('test=' + json.dumps(tests))
