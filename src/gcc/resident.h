/* A cc1plus that stays in memory with parsed headers and forks for each file.  */
#ifndef GCC_RESIDENT_H
#define GCC_RESIDENT_H

/* True between the pragma that ends a layer and the next request.  */
extern bool resident_at_step;
/* In a process of a server.  A file with an error compiles again without it, and that one writes the messages.  */
extern bool resident_active;
extern bool resident_split_token (void);
extern void resident_split_later (void);
/* Registers the pragma if a server started this process.  */
extern void resident_init (void);
/* Reports the layer and waits.  Returns true in a process with more to parse.  */
extern bool resident_step (void);
/* Whether a template function is not needed here, as another object has it.  */
extern bool resident_skip (tree);
/* This file defines a function that is instantiated already.  */
extern void resident_instantiated_before (tree);
extern const char *resident_template_name (tree);
/* Writes the include graph and waits for the assembler.  */
extern void resident_finish (void);

/* Function mode: only the functions that changed compile, and the object from before the edit has the rest.  */
extern bool resident_function_mode;
/* Whether an edit is inside of the body between these places.  */
extern bool resident_body_changed (location_t, location_t);
/* Whether this is in the source file itself.  */
extern bool resident_in_main (location_t);
/* Such a function.  */
extern void resident_edited (tree);
/* Leaves out variables that the old object initializes.  */
extern void resident_filter_init (tree *);
/* Header mode: new bodies for functions of headers that are in memory with their old bodies.  */
extern bool resident_bodies_mode;
/* Whether new bodies come next in the main file.  */
extern bool resident_has_bodies (void);
/* The next such function, or null.  Its old body is gone.  */
extern tree resident_next_body (void);
/* The type of a token in the new text of a function, for names that mean something else at the end of the headers.  */
extern void resident_check_name (tree, tree);
/* After the new body is parsed.  */
extern void resident_check_body (tree);
extern void whole_file (const char *) ATTRIBUTE_NORETURN;
/* With optimization: code of an earlier compiler for functions that are as before, from the file at this place.  */
extern void resident_reuse_init (const char *);
extern void resident_reuse_finish (void);
extern bool resident_test_switch (const char *);
/* A key for all of the file, before the optimizations.  WARNINGS is their number up to there.  */
extern bool resident_reuse_unit (uint64_t *, int *warnings);
/* A pointer to this virtual member function.  */
extern void resident_member_slot (tree);
/* Before the call graph is analyzed.  */
extern void resident_prepare_symbols (void);

#endif
