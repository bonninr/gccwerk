# To do

Performance comes first. These wait:

- Several sets of flags in one program: objects and shared functions belong to a file plus its flags
- C files in the same program
- Headers with a guard against being included before (JUCE modules)
- Static libraries in the link line
- Full builds with `-identical` faster than plain GCC: files with the same first headers could share them
- `-gsplit-dwarf`, `--coverage` and `-flto` with `-identical`
- -O1 and above
- The test suite of RocksDB
- Header edits in constructors, destructors and templates compile whole files
- Line numbers of header functions below an edit are old until the headers load again
- A comment in a header of RocksDB compiles 211 files
- Kernel time is a quarter of the CPU time of a full build of RocksDB, for forks and page faults
- Packages for RISC-V, POWER, IBM Z and LoongArch have a compiler without a profile, as it is built on another processor
