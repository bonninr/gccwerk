# To do

Performance comes first. These wait:

- Several sets of flags in one program: objects and shared functions belong to a file plus its flags
- C files in the same program
- Headers with a guard against being included before (JUCE modules)
- Static libraries in the link line
- Full builds with `-identical` faster than plain GCC: files with the same first headers could share them
- `-gsplit-dwarf`, `--coverage` and `-flto` with `-identical`
- Edits with `-O1` and higher on processors other than x86-64: keep finished functions there too
- Full builds with `-O3` of programs that use most of their code: passes before inlining repeat for functions of shared headers, 11 % of the work in RocksDB and 7 % in Jolt Physics
- The compiler with its code in the order in which it runs, about 4 % faster
- Full builds with `-O3` of Jolt Physics: three quarters of the work is code generation for functions that the program reaches
- The code of one very large file in several processes: the longest file sets the time of an edit in a header that all files use
- The compiler that stays for edits of constructors, inline functions and functions that others have copied
- The test suite of RocksDB
- Header edits in constructors, destructors and templates compile whole files
- Line numbers of header functions below an edit are old until the headers load again
- A comment in a header of RocksDB compiles 211 files
- Kernel time is a quarter of the CPU time of a full build of RocksDB, for forks and page faults
- Packages for RISC-V, POWER, IBM Z and LoongArch have a compiler without a profile, as it is built on another processor
