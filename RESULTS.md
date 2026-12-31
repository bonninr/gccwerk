# Measurements

All times are in seconds, from the command to the linked program, with `-O0` where the heading does not name another level. The edits change the body of one function (`bench/17-projects.py` for Jolt Physics and Bullet, `bench/07-edits.sh` for RocksDB). After an edit, GCC compiles the files that include the edited one, as Make would. The three compilers took turns. Each time is the middle of three runs, except for the full builds with GCC and, in WSL2, the edits of RocksDB, which are single runs. A dash means that the program did not build or that there is no measurement.

The programs of all compilers gave the same output. For Jolt Physics that is its own test program with 85,957 assertions.

## 8 threads

Intel Core i7-7700, 32 GB of memory, Ubuntu 24.04, with nothing else running. The times of gccwerk are from the compiler with a profile, as `build.sh` makes it, at commit f7431f7. All edits are the middle of three runs, also those of RocksDB. After an edit of RocksDB, GCC compiles the file and links.

| | GCC 16.2 | FTLC 0.5.5 | gccwerk |
|---|---:|---:|---:|
| RocksDB 10.10.1, full build | 271 | – | **27.9** |
| RocksDB, function edit in `coding.cc` | 0.87 | – | **0.20** |
| RocksDB, function edit in `memtable.cc` | 4.83 | – | **0.22** |
| RocksDB, function edit in `version_set.cc` | 10.5 | – | **0.30** |
| RocksDB, function edit in `db_impl.cc` | 11.4 | – | **0.22** |
| RocksDB, new function in `version_set.cc` | – | – | **1.43** |
| Jolt Physics, full build | 103 | **4.44** | 12.4 |
| Jolt Physics, function edit | 2.61 | 4.44 | **0.12** |
| Jolt Physics, header that few files use | 4.41 | 4.44 | **0.12** |
| Jolt Physics, header that all files use | 103 | **4.46** | 6.97 |
| Bullet, full build | 17.5 | **0.96** | 4.03 |
| Bullet, function edit | 0.81 | 0.96 | **0.09** |
| Bullet, header that few files use | 1.28 | 0.96 | **0.08** |
| Bullet, header that all files use | 16.5 | 0.96 | **0.08** |

## 12 threads with `-O3`

AMD Ryzen 9 5900X with 12 threads on 6 cores, 64 GB of memory, Ubuntu 24.04, with nothing else running. RocksDB is built with `examples/simple_example.cc`, Jolt Physics with its unit tests and Bullet with its hello world. The times of 0.1.2 are from its x86-64 package. Those of 0.1.3 are from a package that `build.sh` made on this machine from the same compiler source. Each time is the middle of three runs, and of two for the first edit. GCC made each build and edit once. The last column compares GCC with 0.1.3, for function edits with the next edit.

After the first edit of a function in a file, a compiler stays ready for this file. The next edits of functions in it are faster.

| | GCC 16.2 | 0.1.2 | 0.1.3, build or first edit | 0.1.3, next edits | |
|---|---:|---:|---:|---:|---:|
| RocksDB, full build, 337 files | 165 | 33.2 | **28.5** |  | 5.8x |
| RocksDB, function edit in `coding.cc` | 0.66 | 0.13 | **0.14** | **0.09** | 7.3x |
| RocksDB, function edit in `version_set.cc` | 15.7 | 2.50 | **2.71** | **0.55** | 29x |
| RocksDB, function edit in `db_impl.cc` | 16.5 | 2.78 | **2.02** | **0.37** | 45x |
| RocksDB, header `slice.h`, 319 files | 165 | 11.2 | **1.29** |  | 128x |
| Jolt Physics, full build, 248 files | 63.7 | 17.2 | **17.4** |  | 3.7x |
| Jolt Physics, function edit | 3.04 | 0.48 | **0.53** | **0.21** | 14x |
| Jolt Physics, header that 6 files use | 7.16 | 0.61 | **0.28** |  | 26x |
| Jolt Physics, header that all files use | 63.2 | 8.49 | **7.12** |  | 8.9x |
| Bullet, full build, 174 files | 15.8 | 2.70 | **2.40** |  | 6.6x |
| Bullet, function edit | 1.59 | 0.19 | **0.20** | **0.11** | 14x |
| Bullet, header that 8 files use | 1.94 | 0.67 | **0.45** |  | 4.3x |
| Bullet, header that 157 files use | 15.2 | 1.92 | **1.36** |  | 11x |

Not every edit can use the compiler that stayed. Of 42 edits at random places in three source files of each program, it took 32 in RocksDB, 33 in Bullet and 17 in Jolt Physics. The others compiled the file from its headers on, which takes as long as a first edit.

The programs compute the same results as those of GCC and run equally fast. Each time is the middle of seven runs.

| Program, `-O3` | GCC 16.2 | 0.1.3 |
|---|---:|---:|
| RocksDB, 500,000 writes, 700,000 reads and three scans | 1.596 | 1.576 |
| Jolt Physics performance test, `ConvexVsMesh`, one thread | 1.203 | 1.216 |
| Bullet, 1,134 bodies, 260 steps | 1.118 | 1.122 |

With `-O0` the times are those of 0.1.2, except for `slice.h` of RocksDB: this edit takes **0.15** instead of 14.0.

## Version 0.1.2 with `-O3`, 12 threads

AMD Ryzen 5 5600X, 32 GB of memory, Ubuntu 24.04, with nothing else running. The times of gccwerk are from the x86-64 package of version 0.1.2 and the middle of three runs. GCC made each build and edit once. RocksDB is built with `examples/simple_example.cc`, Jolt Physics with its unit tests and Bullet with its hello world.

| | GCC 16.2 | gccwerk | |
|---|---:|---:|---:|
| RocksDB 10.10.1, full build, 337 files | 187 | **38.4** | 4.9x |
| RocksDB, function edit in `coding.cc` | 0.67 | **0.13** | 5.0x |
| RocksDB, function edit in `version_set.cc` | 16.1 | **2.52** | 6.4x |
| RocksDB, function edit in `db_impl.cc` | 17.0 | **2.75** | 6.2x |
| RocksDB, header `slice.h`, 319 files | 187 | **11.3** | 17x |
| Jolt Physics, full build, 248 files | 72.7 | **19.0** | 3.8x |
| Jolt Physics, function edit | 3.14 | **0.50** | 6.3x |
| Jolt Physics, header that 6 files use | 7.24 | **0.62** | 12x |
| Jolt Physics, header that all files use | 73.1 | **9.13** | 8.0x |
| Bullet, full build, 174 files | 18.4 | **2.91** | 6.3x |
| Bullet, function edit | 1.63 | **0.19** | 8.6x |
| Bullet, header that 8 files use | 2.13 | **0.68** | 3.1x |
| Bullet, header that 157 files use | 17.4 | **2.02** | 8.6x |

A full build leaves out what the program cannot reach. With `GCCPLUS_KEEP_UNUSED=1` it compiles everything, as GCC does (one run each).

| Full build | GCC 16.2 | All code kept | | Reachable code | |
|---|---:|---:|---:|---:|---:|
| RocksDB | 187 | 44.9 | 4.2x | **38.4** | 4.9x |
| Jolt Physics | 72.7 | 20.2 | 3.6x | **19.0** | 3.8x |
| Bullet | 18.4 | 8.81 | 2.1x | **2.91** | 6.3x |

The programs of both compilers compute the same results and run equally fast. These programs come from a compiler with the same source as the package. Each time is the middle of seven runs. The one of RocksDB is the middle of six link orders with four runs each, because the place of the code in memory alone changes it by up to 4 %.

| Program, `-O3` | GCC 16.2 | gccwerk |
|---|---:|---:|
| RocksDB, 500,000 writes, 700,000 reads and three scans | 1.428 | 1.426 |
| Jolt Physics performance test, `ConvexVsMesh`, one thread | 1.276 | 1.286 |
| Bullet, 1,134 bodies, 260 steps | 1.177 | 1.182 |

## 8 threads on a Core i7-14700K

Intel Core i7-14700K with 8 threads on 8 performance cores, with the x86-64 package of version 0.1.2. Full builds. The times of gccwerk are the middle of three runs, GCC made each build once. RocksDB has 349 files here, with another small program.

| | GCC 16.2, `-O3` | gccwerk, `-O3` | | GCC 16.2, `-O0` | gccwerk, `-O0` | |
|---|---:|---:|---:|---:|---:|---:|
| RocksDB 10.10.1 | 117 | **33.9** | 3.5x | 85.3 | **13.7** | 6.2x |
| Jolt Physics, unit tests | 47.6 | **17.3** | 2.8x | 31.4 | **5.85** | 5.4x |
| Jolt Physics, hello world | 24.3 | **5.46** | 4.4x | 18.5 | **3.15** | 5.9x |
| Bullet, hello world | 14.2 | **2.64** | 5.4x | 5.53 | **1.90** | 2.9x |

## 8 threads in WSL2

Intel Core i7-9700, 8 GB of memory, Ubuntu 24.04 in WSL2. GCC, FTLC and the edits of RocksDB were measured with an earlier version of gccwerk. The other times are from the compiler with a profile, as `build.sh` makes it.

| | GCC 16.2 | FTLC 0.5.3 | gccwerk |
|---|---:|---:|---:|
| RocksDB 10.10.1, full build | 336 | – | **34.7** |
| RocksDB, function edit in `coding.cc` | 1.7 (compile only) | – | **0.37** |
| RocksDB, function edit in `memtable.cc` | 5.6 (compile only) | – | **0.44** |
| RocksDB, function edit in `version_set.cc` | 11.8 (compile only) | – | **0.60** |
| RocksDB, function edit in `db_impl.cc` | 13.5 (compile only) | – | **0.43** |
| RocksDB, new function in `version_set.cc` | – | – | **2.40** |
| Jolt Physics, full build | 81.0 | **4.24** | 13.3 |
| Jolt Physics, function edit | 2.83 | 4.24 | **0.20** |
| Jolt Physics, header that few files use | 4.57 | 4.23 | **0.19** |
| Jolt Physics, header that all files use | 82.8 | **4.14** | 7.34 |
| Bullet, full build | 14.9 | **0.53** | 3.48 |
| Bullet, function edit | 0.99 | 0.60 | **0.10** |
| Bullet, header that few files use | 1.22 | 0.62 | **0.09** |
| Bullet, header that all files use | 12.9 | 0.61 | **0.08** |

## 44 threads

Intel Xeon Gold 6152 with 44 threads available, Ubuntu 24.04. The time of GCC for RocksDB comes from the measurement with `-identical` below, with the same 337 files and `-fPIC`.

| | GCC 16.2 | gccwerk |
|---|---:|---:|
| RocksDB 10.10.1, full build | 42.9 | **15.9** |
| Jolt Physics, full build | 16.2 | **4.88** |
| Jolt Physics, function edit | 2.99 | **0.30** |
| Jolt Physics, header that few files use | 4.34 | **0.32** |
| Jolt Physics, header that all files use | 16.1 | **2.27** |
| Bullet, full build | 4.08 | **2.15** |
| Bullet, function edit | 0.97 | **0.21** |
| Bullet, header that few files use | 1.14 | **0.18** |
| Bullet, header that all files use | 3.92 | **0.12** |

With `-identical` (`bench/25-identical-projects.py`), all objects of these builds had the same bytes as those of GCC. The edits are the middle of several files, and full builds are single runs. These lists of files differ a little from those above for Jolt Physics and Bullet. This run came before the change that starts compilers ahead of the first edit.

| | GCC 16.2 | gccwerk `-identical` |
|---|---:|---:|
| RocksDB 10.10.1, full build | 42.9 | **37.6** |
| RocksDB, first edit of a file | 2.45 | **2.03** |
| RocksDB, next edits of the file | 2.45 | **1.09** |
| Jolt Physics, full build | 16.0 | **14.1** |
| Jolt Physics, first edit of a file | 2.37 | **2.05** |
| Jolt Physics, next edits of the file | 2.37 | **0.99** |
| Bullet, full build | 2.4 | **2.1** |
| Bullet, first edit of a file | **0.40** | 0.44 |
| Bullet, next edits of the file | 0.40 | **0.22** |

## 20 threads

Intel Xeon E5-2673 v4 with 20 threads available, 64 GB of memory. This run came before faster header loading and before the change that limits edits of inlined functions to the files that use them.

| | GCC 16.2 | FTLC 0.5.3 | gccwerk |
|---|---:|---:|---:|
| RocksDB 10.10.1, full build | 104 | – | **36.1** |
| RocksDB, header `compaction_job.h` | – | – | 14.7 |
| RocksDB, comment in `coding.h` | – | – | 29.9 |
| Jolt Physics, full build | 38.6 | **4.62** | 17.9 |
| Jolt Physics, function edit | 3.60 | 4.47 | **0.24** |
| Jolt Physics, header that few files use | 5.11 | 4.59 | **0.20** |
| Jolt Physics, header that all files use | 38.6 | **4.58** | 12.4 |
| Bullet, full build | 7.60 | **0.70** | 4.60 |
| Bullet, function edit | 1.14 | 0.67 | **0.17** |
| Bullet, header that few files use | 1.40 | 0.67 | **0.16** |
| Bullet, header that all files use | 7.54 | 0.65 | **0.15** |
