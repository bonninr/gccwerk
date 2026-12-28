# gccwerk: fast edits and builds for GCC

gccwerk keeps GCC in memory with the headers of a program already parsed. It compiles only the functions that an edit changes, and links with [mold](https://github.com/rui314/mold). It applies the ideas of [Clangwerk](https://github.com/bonninr/clangwerk) to GCC 16.2.

With `-O0`, an edited function in the largest source files of RocksDB gives a new program in **0.45 to 0.66 s**, **18 to 29 times faster** than GCC. A full build of its 337 files is **5 times faster**.

It consists of a patch to the C++ front end of GCC and a server. You call the server like a compiler, with your flags and all your source files. The program is called `gccplus`.

## Performance

The times run from the command to the linked program, with `-O0` on 8 threads of an i7-9700.

| | GCC 16.2 | FTLC 0.5.3 | gccwerk |
|---|---:|---:|---:|
| RocksDB, function edit in `db_impl.cc` | 13.5 s | – | **0.46 s** |
| RocksDB, function edit in `version_set.cc` | 11.8 s | – | **0.65 s** |
| RocksDB, full build | 336 s | – | **62.4 s** |
| Jolt Physics, source file | 2.83 s | 4.24 s | **0.15 s** |
| Jolt Physics, header that few files use | 4.57 s | 4.23 s | **0.14 s** |
| Jolt Physics, header that all files use | 82.8 s | **4.14 s** | 21.9 s |
| Jolt Physics, full build | 81.0 s | **4.24 s** | 40.3 s |
| Bullet, source file | 0.99 s | 0.60 s | **0.10 s** |
| Bullet, header that few files use | 1.22 s | 0.62 s | **0.09 s** |
| Bullet, header that all files use | 12.9 s | 0.61 s | **0.10 s** |
| Bullet, full build | 14.9 s | **0.53 s** | 5.89 s |

A dash means that the program did not build. The Jolt Physics and Bullet edits are the middle of three runs (`bench/17-projects.py`), the RocksDB edits the mean of two. GCC built each program once. The programs of the three compilers give the same output.

## How it works

- **Shared headers**: headers load in layers. After a change, only the layers from that header on load again.
- **One copy of each function**: a function from a header is compiled for one file, and the others use it.
- **Function edits**: only the changed function compiles. The old object jumps to the new code.
- **Header edits**: a changed body of a function in a header compiles once for the program, and all other objects stay.
- **Whole files in the background**: after the answer, the edited file compiles again as a whole, for line numbers. `-exact` waits for whole files instead.

## Build and use

The scripts work on Ubuntu 24.04 with x86-64 and AVX2, and install in `/root/gccplus`.

```sh
bash bench/01-setup.sh              # packages and sources
bash bench/02-build-gcc.sh stock    # GCC 16.2
bash bench/06-apply.sh              # the patch
bash bench/04-build-dev.sh          # the patched compiler
g++-14 -std=c++20 -O2 -o /root/gccplus/gccplus src/gccplus.cc

export PATH=/root/gccplus/stock/bin:$PATH GCCPLUS_CC1=/root/gccplus/b-dev/gcc/cc1plus
gccplus -v -o app -- -std=c++20 -O0 -Iinclude a.cc b.cc -lpthread
```

## Tests

`bench/05-smoke.sh` covers edits, errors and headers, `bench/10-macros.sh` macros and specialisations. `bench/11-random-edits.py` makes random edits and compares each program with that of plain GCC.

## Status

An experiment for C++ debug builds. [docs/todo.md](docs/todo.md) lists what is open.

## License

GPL-3.0 or later, as GCC. See [LICENSE](LICENSE).
