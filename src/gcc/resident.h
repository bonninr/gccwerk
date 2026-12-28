/* A cc1plus that stays in memory with parsed headers and forks for each file.  */
#ifndef GCC_RESIDENT_H
#define GCC_RESIDENT_H

/* True between the pragma that ends a layer and the next request.  */
extern bool resident_at_step;
/* Registers the pragma if a server started this process.  */
extern void resident_init (void);
/* Reports the layer and waits.  Returns true in a process with more to parse.  */
extern bool resident_step (void);
/* Whether a template function is not needed here, as another object has it.  */
extern bool resident_skip (tree);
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
/* Before the call graph is analyzed.  */
extern void resident_prepare_symbols (void);

#endif
