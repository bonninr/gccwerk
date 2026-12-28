# To do

Performance comes first. These wait:

- Several sets of flags in one program: objects and shared functions belong to a file plus its flags
- C files in the same program
- Headers with a guard against being included before (JUCE modules)
- Static libraries in the link line
- A strict mode: whole files, nothing shared, for comparison with plain GCC
- A package for x86-64-v2
- -O1 and above
- The test suite of RocksDB
- Functions with `always_inline`: record which files inline each, so that an edit compiles only those. Programs must run as fast as with plain GCC, so forced inlining stays
- Header edits in constructors, destructors and templates compile whole files
- Line numbers of header functions below an edit are old until the headers load again
- Files could start to compile while headers still load
- A comment in a header of RocksDB compiles 211 files
- Kernel time is a quarter of the CPU time of a full build of RocksDB, for forks and page faults
- The compiler with profile-guided optimisation needs a new build after each change of `resident.cc`. It saves 5 to 10 % of the CPU time of Jolt Physics
