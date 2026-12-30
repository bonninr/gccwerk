# Measurements

All times are in seconds, from the command to the linked program, with `-O0`. The edits change the body of one function (`bench/17-projects.py` for Jolt Physics and Bullet, `bench/07-edits.sh` for RocksDB). After an edit, GCC compiles the files that include the edited one, as Make would. The three compilers took turns. Each time is the middle of three runs, except for the full builds with GCC and, in WSL2, the edits of RocksDB, which are single runs. A dash means that the program did not build or that there is no measurement.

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
