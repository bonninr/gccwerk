# To do

Performance comes first. These wait:

- Several sets of flags in one program: objects and shared functions belong to a file plus its flags
- C files in the same program
- Headers with a guard against being included before (JUCE modules)
- Static libraries in the link line
- A strict mode: whole files, nothing shared, for comparison with plain GCC
- -O1 and above
- The test suite of RocksDB
- Header edits in constructors, destructors and templates compile whole files
- Line numbers of header functions below an edit are old until the headers load again
- A comment in a header of RocksDB compiles 211 files
- Kernel time is a quarter of the CPU time of a full build of RocksDB, for forks and page faults
- With -g, the values of unused constants in class templates are missing from the debug information (`static const int` members, two in `block_based_table_builder.cc` of RocksDB)
- Packages for RISC-V, POWER, IBM Z and LoongArch have a compiler without a profile, as it is built on another processor
