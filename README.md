<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/img/logo-dark.svg">
    <img src="docs/img/logo-light.svg" alt="gccwerk" width="520">
  </picture>
</p>

# gccwerk: Ultrafast Builds for GCC

[![GCC 16.2](https://img.shields.io/badge/GCC-16.2-262D3A?logo=gnu&logoColor=white)](https://gcc.gnu.org/)
[![C++](https://img.shields.io/badge/C%2B%2B-98%20to%2026-00599C?logo=cplusplus&logoColor=white)](https://gcc.gnu.org/projects/cxx-status.html)
[![platform](https://img.shields.io/badge/Linux-x86--64%20%7C%20arm64%20%7C%20more-555?logo=linux&logoColor=white)](docs/platforms.md)

> **For optimized Clang, go to [Clangwerk](https://github.com/bonninr/clangwerk).** This repository is the version for GCC.

gccwerk is a fork of GCC for the edit and test cycle. It applies the ideas of Clangwerk to GCC and builds RocksDB, a project of 337 files, **9.7 times faster** than standard GCC in debug mode on 8 threads. After you edit a function in one of its largest files, the new program is ready in **0.2 to 0.3 s**, **35 to 50 times faster** than with GCC.

Optimised builds are fast too. With `-O3` on 12 threads, the same project builds in **33 s** instead of 179 s, an edit in its largest files takes **0.4 to 0.5 s** after the first one, and the program runs as fast as the one from GCC.

It consists of a patch to the C++ front end of GCC 16.2, a server that keeps parsed headers in memory between builds, and the [mold](https://github.com/rui314/mold) linker. You call it like a compiler, with your flags and all your source files. The program is called `gccplus`.

gccwerk keeps the GCC front end, code generator and standard library. The programs do what the ones from GCC do, and forced inlining stays as it is. Random edits check this against plain GCC.

## Performance

The times run from the command to the linked program, with `-O0` on 8 threads.

| | GCC 16.2 | FTLC 0.5.5 | gccwerk |
|---|---:|---:|---:|
| RocksDB, function edit in `db_impl.cc` | 11.4 s | – | **0.22 s** |
| RocksDB, function edit in `version_set.cc` | 10.5 s | – | **0.30 s** |
| RocksDB, full build | 271 s | – | **27.9 s** |
| Jolt Physics, function edit | 2.61 s | 4.44 s | **0.12 s** |
| Jolt Physics, header that few files use | 4.41 s | 4.44 s | **0.12 s** |
| Jolt Physics, header that all files use | 103 s | **4.46 s** | 6.97 s |
| Jolt Physics, full build | 103 s | **4.44 s** | 12.4 s |
| Bullet, function edit | 0.81 s | 0.96 s | **0.09 s** |
| Bullet, header that few files use | 1.28 s | 0.96 s | **0.08 s** |
| Bullet, header that all files use | 16.5 s | 0.96 s | **0.08 s** |
| Bullet, full build | 17.5 s | **0.96 s** | 4.03 s |

A dash means that the program did not build. Each edit changes the body of one function. The edited function of Jolt Physics that all files can use has forced inlining, so the 90 files with a copy of it compile again. [RESULTS.md](RESULTS.md) has the conditions and the times on other machines.

### Optimised builds

The same with `-O3` on 12 threads, with version 0.1.3 and the official image of GCC 16.2. After the first edit of a function in a file, a compiler stays ready for this file, so the next edits are faster.

| | GCC 16.2 | gccwerk |
|---|---:|---:|
| RocksDB, function edit in `coding.cc` | 0.64 s | **0.09 s**, first edit 0.13 s |
| RocksDB, function edit in `version_set.cc` | 15.7 s | **0.51 s**, first edit 2.97 s |
| RocksDB, function edit in `db_impl.cc` | 16.3 s | **0.37 s**, first edit 2.05 s |
| RocksDB, header that 319 files use | 177 s | **1.32 s** |
| RocksDB, full build | 179 s | **32.9 s** |
| Jolt Physics, function edit | 3.08 s | **0.21 s**, first edit 0.53 s |
| Jolt Physics, header that 6 files use | 7.01 s | **0.29 s** |
| Jolt Physics, header that all files use | 68.3 s | **7.49 s** |
| Jolt Physics, full build | 68.4 s | **19.8 s** |
| Bullet, function edit | 1.58 s | **0.11 s**, first edit 0.21 s |
| Bullet, header that 157 files use | 16.5 s | **1.40 s** |
| Bullet, full build | 17.0 s | **2.55 s** |

gccwerk leaves out code that the program cannot reach. RocksDB is built with a small example, Jolt Physics with its unit tests and Bullet with its hello world. The less of a library a program uses, the faster the build. The gain also depends on the machine: on a Core i7-14700K with 8 threads, these full builds are 2.8 to 5.4 times faster than with GCC with version 0.1.2. [RESULTS.md](RESULTS.md#12-threads) also says which edits are the fast ones, and has the speed of the programs.

## Quick start

The [release page](https://github.com/bonninr/gccwerk/releases) has archives for Linux on x86-64, arm64 and RISC-V. [Version 0.1.1](https://github.com/bonninr/gccwerk/releases/tag/v0.1.1) also has them for POWER, IBM Z and LoongArch. An archive contains the compiler, the C++ library and the linker, and runs from any folder. It needs the assembler and the C library of the system, on Ubuntu the packages `binutils` and `libc6-dev`.

```sh
curl -fLO https://github.com/bonninr/gccwerk/releases/download/v0.1.3/gccwerk-0.1.3-x86_64-linux.tar.xz
tar xf gccwerk-0.1.3-x86_64-linux.tar.xz
export PATH=$PWD/gccwerk-0.1.3-x86_64-linux/bin:$PATH
```

To build it from source instead, use these commands on Ubuntu 24.04. The build takes about 2.5 hours of processor time, or one hour with `--quick`, and the [platform guide](docs/platforms.md) covers other systems.

```sh
sudo apt install g++ make m4 curl xz-utils bzip2 python3
git clone https://github.com/bonninr/gccwerk && cd gccwerk
./build.sh --prefix ~/.local
```

Go to your project and give `gccplus` your compiler flags and all the source files. Repeat the same command after each edit.

```sh
gccplus -o app -- -std=c++20 -Iinclude src/*.cpp -lpthread && ./app
```

The first call leaves a server running, which makes the next builds fast. `gccplus -stop` in the same folder ends it. It also ends when its object directory is deleted.

## Options

Options for `gccplus` come before the `--`. Everything after it goes to GCC and the linker.

| Option | |
|---|---|
| `-o` | Output file |
| `-objdir` | Object directory, `gccplus.o` by default |
| `-j` | Number of jobs |
| `-exact` | Compile whole files instead of single functions |
| `-identical` | Objects with the same bytes as those of plain GCC 16.2. Edits stay faster, full builds take about as long as with GCC |
| `-fresh` | Ignore earlier builds |
| `-once` | Exit after one build |
| `-stop` | End the server |
| `-idle` | Minutes without a build after which the server ends by itself, never by default |
| `-v` | Print timings |
| `-version` | Print the version |

## Compatibility

gccwerk compiles any C++ version that GCC 16.2 does, because GCC still reads every line. The patch changes when GCC does its work and leaves the language rules alone.

| | GCC 16.2 | gccwerk | Clangwerk |
|---|---|---|---|
| C++ versions | C++98 to C++26 | C++98 to C++26 | C++98 to C++26 |
| C files | Yes | No | Yes |
| Standard library | libstdc++ 16 | libstdc++ 16 | System |
| Prebuilt libraries | Yes | Yes | Yes |
| Debug builds | Yes | Yes | Yes |
| Optimised builds | Yes | Yes | Yes |

| Linux on | Package | State |
|---|---|---|
| x86-64 | glibc 2.28 or newer | Tested |
| x86-64 | musl (Alpine) | Tested |
| arm64 | glibc 2.34 or newer | Tested |
| arm64 | musl (Alpine) | Tested |
| RISC-V, 64-bit | glibc 2.39 or newer | Tested in emulation |
| POWER8 and newer, little endian | glibc 2.39 or newer | Tested in emulation |
| IBM Z (z13 and newer) | glibc 2.39 or newer | Tested in emulation |
| LoongArch, 64-bit | glibc 2.39 or newer | Tested in emulation |

On Windows, gccwerk runs in WSL2, and on macOS in a virtual machine or a container.

## How it works

GCC parses the same headers and compiles the same inline functions again for every file. gccwerk does that work once for the whole program. After an edit, it compiles what the edit affects and reuses the rest. [How gccwerk works](docs/how-it-works.md) has the details.

- Compiler processes fork from a running GCC that has already parsed the headers. This replaces precompiled headers.
- One file compiles each inline or template function for all the others.
- Optimised builds leave out what the program cannot reach, and after an edit keep the finished code of functions that stay the same.
- After an edit inside a function, only that function compiles. The old code jumps to the new code.
- A changed function body in a header compiles once for the program. Files with an inlined copy of it compile again, in optimised builds those that use the function, and all others stay.
- A background recompile then replaces the patched object files.
- `gccplus` compares files by content without comments, so a new time stamp alone triggers no work.

## Tests

`tests/smoke.sh` checks an installed version, and `tests/distributions.sh` runs it in containers of up to 12 Linux distributions. `bench/11-random-edits.py` makes random edits to a program with virtual functions, templates, lambdas, statics, exceptions and forced inlining. After each edit, the program must print what the one from plain GCC prints. `bench/10-macros.sh` covers macros and specialisations.

## Limits

gccwerk is for the edit and test cycle of C++ programs. Use GCC for release builds.

- It builds programs from C++ files. C files and static libraries need a call of `gcc` or `ar`.
- All files share one set of flags.
- A new function, or a change outside of functions, compiles the whole file.
- With `-O1` and higher, the first edit of a file reads the whole file again and optimises the functions that changed. The next edits inside its functions read only these, except for constructors, inline functions and templates. On processors other than x86-64, an edit optimises the whole file.
- An optimised program has no functions that nothing uses. To call one from a debugger or to look it up with `dlsym`, build with `-rdynamic` or with the environment variable `GCCPLUS_KEEP_UNUSED=1`.
- An error in a shared header goes to `layers.log`. The files that include the header then show it.

[docs/todo.md](docs/todo.md) lists what comes next.

## Licence

gccwerk contains parts of GCC and uses its licence, [GPL 3.0](LICENSE) or later. The GCC runtime library exception covers the programs that it builds.
