# How gccwerk works

`gccplus` gets the flags and all source files of a program. The first call starts a server for them. Later calls ask that server, which finds what changed, compiles it and links.

## Shared headers

The server starts one GCC and lets it parse the headers that several files include. This happens in layers: system headers first, then the headers of the project in groups. Each layer is a process, forked from the one below it, that waits with everything parsed.

To compile a file, the last layer forks. The child has all declarations in memory and reads only the source file. After a header changed, the layers from that header on load again, and the ones below stay. In a full build, a file starts as soon as the layer with its last shared header is ready. While processors have nothing to do, files that lack only a little text start too and read it themselves.

Most functions of the headers are not used in a given file. The layer takes these, and unused variables, out of the lists that GCC walks for each file. The first use puts them back. Memory that a compiler writes to comes from large pages of its own, so that it copies few pages of the layer. When the free memory is in small pieces, for example after weeks without a restart, the kernel has to move memory to make a large page. The compilers watch its counter of such waits and use small pages while they come fast.

Some headers have an error without the text before them. While a layer loads, a copy of the process waits a few headers behind. When a header has an error, that copy goes on without it. The files that need such a header read it themselves.

A file that defines macros before its includes can see other text in a header. `gccplus` finds these files and compiles them without shared headers, next to the others. A file that has an error with the shared headers starts again with fewer of them, and in the end without any.

## One copy of each function

An inline or template function of a header is needed in many files. The first compiler that needs it claims it in a table in shared memory and compiles it. The others only refer to it. When the linker misses a function after an edit, the file that uses it compiles again.

Functions with forced inlining are the exception. Each file inlines them, as with plain GCC, and lists the ones that it copied.

## Optimised builds

With `-O1` and higher, most of the time goes to the optimiser, and shared headers save little of it. These things reduce that work:

- **Only what the program reaches.** After parsing, each compiler writes a list of its functions and variables and of what they use, and waits. When all lists are there, the server walks from `main`, the constructors of global objects and the names that libraries, assembly and linker sections can use. The compilers then go on with what the walk found and drop the rest.
- **Virtual functions need a call.** The lists also say which places of which virtual tables a file calls. A virtual function that no reachable code can call is left out, and its place in the table holds the function that reports a pure virtual call. All of them stay when a library that is not known could make the call.
- **Code that runs once gets less work.** The start and end of global objects compile with `-O1`, because this code runs a single time.
- **One file optimises each shared function**, for all files whose copy would come out the same.
- **After an edit, finished functions stay.** The whole file compiles again, but a function whose input to the optimiser is the same as before keeps its machine code. This needs code that does not depend on the other variables of the file. On processors other than x86-64, GCC addresses variables from an anchor in each file, so there the whole file is optimised again.
- **The compiler of an edited file stays.** While it compiles the first edit of a file, it leaves a copy of itself behind, with the whole file read and analysed. The next edit of a function body in that file continues from the copy: only the edited functions are read again. The server keeps the copies of the last three files, as long as 30 % of the memory is free.
- **A header edit asks who uses the function.** After an edit inside a function of a header, the server looks in the lists of all files and compiles only those that have this function.
- **The order in which files go on** follows the amount of code that is left, largest first.

The compilers that wait need memory. When less than a fifth of the memory is free, further files end after their list and start again later. Those that took over a second to read do so below a tenth.

An edit can use a function that was left out. The server finds it in the lists, and the file with that function compiles again.

Everything stays in the program when other code could look for it by name: shared libraries, `-rdynamic`, `-r`, linker scripts, plugins, coverage and link-time optimisation. The environment variable `GCCPLUS_KEEP_UNUSED=1` does the same for any program, for example to call unused functions from a debugger.

Some edits need the whole file even when the compiler stayed: those of constructors, inline functions and templates, of functions that GCC has already copied into others, and edits that need a new template, a new global object or something that was left out. The copy checks this and hands over to a normal compile. The environment variable `GCCPLUS_NO_STAY=1` turns the copies off, `GCCPLUS_KEEP_VIRTUAL=1` keeps all virtual functions, and `GCCPLUS_ALL_HEADERS=1` compiles all files with an edited header.

## Function edits

When an edit is inside of functions, the compiler parses the source file again but skips the bodies of all other functions. It writes an object with the new functions. `gccplus` changes the old object so that each old function starts with a jump to the new one. The code of the jump depends on the processor.

Some edits can matter to other code, such as those of constructors, `constexpr` functions, or functions that throw for the first time. These compile the whole file.

After the answer, the server compiles the file as a whole in the background. The patched object goes, and line numbers for the debugger are right again. A new call stops this work.

## Header edits

For a new body of a function in a header, the last layer forks a compiler that replaces the body and writes one object with the function. The linker takes that one before all older copies. The files that list the function as inlined compile again with the new body. No header loads again.

## Changes to GCC

`src/gcc/apply.py` adds hooks to 24 files of GCC, and `src/gcc/resident.cc` has the code behind them. Without the server, this GCC works like the original.

## Identical objects

With `-identical`, every object has the same bytes as the one from plain GCC 16.2. Files share nothing, and each compiler gets the command that `g++` prints. The first edit of a file starts a compiler that reads the file up to a line below its last `#include` and waits there. For this edit and the next ones, a fork of it reads the rest. After each build, the server also starts compilers for the files that changed last, so that they already wait when the next edit comes.

The server knows all files that a compiler read, and all places where it looked for a header in vain. If one of them changes, or the text above the waiting place, the file compiles from the start. So does a file that uses the date or the time, or that includes itself.
