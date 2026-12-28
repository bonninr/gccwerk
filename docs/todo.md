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
- `coding.cc` was compiled as a whole file in both timed runs of 07-edits.sh, but not when edited alone
- After an edit that lets a function throw for the first time, unchanged callers in the same file can lack their exception handling
