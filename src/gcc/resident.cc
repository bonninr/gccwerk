/* A cc1plus that stays in memory with parsed headers and forks for each file.

   The main file is a list of "#pragma GCC gccplus_step" lines.  Each one ends a layer: the parser handles all tokens so
   far, and the process waits for requests on the socket of its layer:

     L path notes              fork the next layer, which reads the header list in path
     C number path object log notes    fork a compiler for one file
     F ... edits names          the same for the functions that changed only, see resident.h
     B number path object log notes list    the same for new bodies of functions in headers, see resident_read_bodies
     Z                          stop all compilers
     K ...                      the same after an edit, see keep_mode
     E number path object log notes list    to a compiler that stays, see stay

   With a number in its tenth field, C leaves a compiler that stays, on the socket after those of the layers.

   Fields end with a null byte.  Answers: "R errors pid" from a new layer, "D number status user kernel faults" after a compiler,
   "X pid" when the next layer ended.  */
#include "config.h"
#include "system.h"
#include "coretypes.h"
#include "backend.h"
#include "tree.h"
#include "gimple.h"
#include "tm.h"
#include "cp-tree.h"
#include "c-family/c-common.h"
#include "c-family/c-pragma.h"
#include "cgraph.h"
#include "tree-pass.h"
#include "context.h"
#include "pass_manager.h"
#include "toplev.h"
#include "output.h"
#include "target.h"
#include "diagnostic.h"
#include "diagnostics/file-cache.h"
#include "stringpool.h"
#include "stor-layout.h"
#include "attribs.h"
#include "gimple-iterator.h"
#include "ssa.h"
#include "cpplib.h"
#include "ipa-utils.h"
#include "opts.h"
#include "options.h"
#include "cfghooks.h"
#include "cfgloop.h"
#include "dominance.h"
#include "value-range.h"
#include "alloc-pool.h"
#include "symbol-summary.h"
#include "sreal.h"
#include "ipa-cp.h"
#include "ipa-prop.h"
#include "symtab-thunks.h"
#include "symtab-clones.h"
#include "tree-nested.h"
#include "ipa-fnsummary.h"
#include "ipa-modref-tree.h"
#include "ipa-modref.h"
#include "resident.h"
#if __has_include (<execinfo.h>) /* not in musl */
#include <execinfo.h>
#endif
#include <sys/mman.h>
#include <poll.h>
#include <spawn.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <linux/futex.h>

extern char **environ;
/* There only in a build that records a profile.  */
extern "C" void __gcov_dump (void) __attribute__ ((weak));
extern "C" void __gcov_reset (void) __attribute__ ((weak));
extern void (*cpp_included_hook) (const char *from, const char *to);
extern bool (*symtab_elsewhere_hook) (symtab_node *);
extern void (*symtab_prepare_hook) (void);
extern void (*symtab_optimized_hook) (void);
extern bool (*symtab_unit_hook) (void);
extern void (*symtab_early_hook) (void);
extern void (*symtab_inlined_hook) (tree);
extern bool symtab_keep_all;
extern bool symtab_keep_arguments;
extern void resident_parse_bodies (void);
extern const void *resident_last_template (void);
extern const char *resident_last_template_name (void);
extern tree *resident_kept_trees (void);
extern void symtab_wake_1 (symtab_node *);
static void leave_to_others (vec<symtab_node *> &, bool = false);
extern void symtab_wake_all (void);
extern bool symtab_asleep (unsigned, symtab_node **);
extern void (*compiled_hook) (void);
extern tree cdtor_comdat_group (tree, tree);
static void start_process (void);
static int start_assembler (char *);
static char **serve (void);
extern void resident_prepare_functions (void);
extern bool types_stay;

bool resident_at_step = false;
bool resident_active = false;
static bool waiting = false;	/* steps count, as this is no compiler */
static int layer = 0;
static int unit = -1;		/* the file that this compiler has */
static int first_fd = -1;	/* the socket of layer 0, the next ones follow */
static const char *notes_path;
static char *notes;
static size_t notes_length, notes_room;
static pid_t assembler = 0;
static const int most_layers = 10; /* as in gccplus.cc */
static int stay_place = -1;	/* a compiler of this file stays, with this number */
static bool again = false;	/* this one goes on from there after an edit */
bool resident_goes_on = false;	/* the same */
struct left_function { tree fn; location_t end; };
static auto_vec<left_function> left_functions;	/* of a compiler that stays: what the program does not reach */

/* One word for each shared function: 40 bits of the hash of its name, and the file that emits it.  The table is in
   memory that the server created.  */
static uint64_t *claims;
static const bool trace_reuse = getenv ("GCCPLUS_TRACE_REUSE");
static size_t claim_slots;

/* With GCCPLUS_TIMES, the processor time in ms at the end of each phase goes to the log of the file.  */
static double phase[5];
/* Functions that this file emits, that it leaves to others, and that it did not even instantiate.  */
static int kept = 0, given = 0, skipped = 0, given_late = 0, unreached = 0;

static double
processor_time (void)
{
  timespec t;
  clock_gettime (CLOCK_PROCESS_CPUTIME_ID, &t);
  return t.tv_sec * 1e3 + t.tv_nsec * 1e-6;
}

static void
stamp (const char *what)
{
  if (!phase[0])
    return;
  timespec t;
  clock_gettime (CLOCK_MONOTONIC, &t);
  fprintf (stderr, "at %.4f %s\n", t.tv_sec % 1000 + t.tv_nsec * 1e-9, what);
}

/* <assert.h> defines "assert" again each time, by whether NDEBUG is there.  */
static bool ndebug_changes = false;
static void (*define_before) (cpp_reader *, location_t, cpp_hashnode *), (*undef_before) (cpp_reader *, location_t, cpp_hashnode *);

static void
note_ndebug (cpp_hashnode *node)
{
  if (NODE_LEN (node) == 6 && !memcmp (NODE_NAME (node), "NDEBUG", 6))
    ndebug_changes = true;
}

static void
at_define (cpp_reader *reader, location_t loc, cpp_hashnode *node)
{
  note_ndebug (node);
  if (define_before)
    define_before (reader, loc, node);
}

static void
at_undef (cpp_reader *reader, location_t loc, cpp_hashnode *node)
{
  note_ndebug (node);
  if (undef_before)
    undef_before (reader, loc, node);
}

static void
note_include (const char *from, const char *to)
{
  size_t a = strlen (from), b = strlen (to);
  if (notes_length + a + b + 2 > notes_room)
    {
      notes_room = (notes_length + a + b + 2) * 2 + 65536;
      notes = XRESIZEVEC (char, notes, notes_room);
    }
  memcpy (notes + notes_length, from, a);
  notes[notes_length + a] = '\t';
  memcpy (notes + notes_length + a + 1, to, b);
  notes[notes_length + a + b + 1] = '\n';
  notes_length += a + b + 2;
}

static void
write_notes (void)
{
  if (!notes_path)
    return;
  if (FILE *f = fopen (notes_path, "w"))
    {
      fwrite (notes, 1, notes_length, f);
      fclose (f);
    }
}

static uint64_t
hash_name (const char *s)
{
  uint64_t h = 0xcbf29ce484222325ull;
  for (; *s; s++)
    h = (h ^ (unsigned char) *s) * 0x100000001b3ull;
  h ^= h >> 32;
  return h * 0x9e3779b97f4a7c15ull;
}

/* The low 24 bits of a claim are the file + 1.  This bit is set if the file has the function since its last edit only, and
   not in the object from before it (see keep_mode).  */
const uint64_t since_edit = 0x800000;
/* With optimization, this bit is set for a function that is too large to be inlined, so that a file needs only its
   declaration.  */
const uint64_t too_large = 0x400000;
/* This bit is set while files compile again.  The file that had the function gets it, if it still needs it.  */
const uint64_t reserved = 0x200000;
/* After an edit of the source file alone: its object from before the edit stays in the program for the functions that
   come from headers, and this compiler makes the rest.  */
static bool keep_mode = false;

bool resident_function_mode = false;
static struct { int line[2], column[2]; bool found; } edits[16];	/* from the first changed character to after the last */
static int edit_count = 0;
static auto_vec<tree> edited;
static const char **old_names;	/* hash table of what the old object defines */
static size_t old_slots;

/* This edit needs more than function mode can do.  */
void
whole_file (const char *why)
{
  fprintf (stderr, "gccplus: whole file: %s\n", why);
  fflush (stderr);
  _exit (77);
}

bool
resident_body_changed (location_t from, location_t to)
{
  expanded_location a = expand_location (from), b = expand_location (to);
  if (!a.column || !b.column)
    whole_file ("no columns");
  auto before = [] (int l1, int c1, int l2, int c2) { return l1 < l2 || (l1 == l2 && c1 < c2); };
  bool any = false;
  for (int i = 0; i < edit_count; i++)
    {
      auto &e = edits[i];
      if (before (a.line, a.column, e.line[0], e.column[0]) && !before (b.line, b.column, e.line[1], e.column[1]))
	any = e.found = true;
      else if (before (a.line, a.column, e.line[1], e.column[1]) && !before (b.line, b.column, e.line[0], e.column[0]))
	whole_file ("an edit across the border of a function");
    }
  return any;
}

void
resident_edited (tree decl)
{
  if (!decl || decl == error_mark_node || TREE_CODE (decl) != FUNCTION_DECL)
    whole_file ("no function");
  edited.safe_push (decl);
}

/* The mangled name of the type that the TYPE_DECL N declares if a template makes it, as its own name has no arguments,
   or if it is a lambda.  */
const char *
resident_template_name (tree n)
{
  tree t = TREE_CODE (n) == TYPE_DECL ? TREE_TYPE (n) : NULL_TREE;
  if (!t || !CLASS_TYPE_P (t) || uses_template_parms (t))
    return NULL;
  if (!CLASSTYPE_TEMPLATE_INFO (t) && !LAMBDA_TYPE_P (t))
    return NULL;
  return mangle_type_string (TYPE_MAIN_VARIANT (t));
}


/* An explicit instantiation defines DECL, but a layer has instantiated it already: as extern, or for any file that uses it.
   Its variants and thunks are made for that.  */
void
resident_instantiated_before (tree decl)
{
  if (unit >= 0 && TREE_CODE (decl) == FUNCTION_DECL)
    whole_file ("an explicit instantiation of what the headers use");
}

static bool
is_edited (tree decl)
{
  if (TREE_CODE (decl) != FUNCTION_DECL)
    return false;
  if (DECL_CLONED_FUNCTION_P (decl))
    decl = DECL_CLONED_FUNCTION (decl);
  return edited.contains (decl);
}

static void
read_old_names (const char *path)
{
  int fd = open (path, O_RDONLY | O_CLOEXEC);
  struct stat s;
  if (fd < 0 || fstat (fd, &s))
    whole_file ("no list of names");
  char *text = XNEWVEC (char, s.st_size + 1);
  if (read (fd, text, s.st_size) != s.st_size)
    whole_file ("no list of names");
  close (fd);
  text[s.st_size] = 0;
  size_t count = 1;
  for (char *p = text; (p = strchr (p, '\n')); p++)
    count++;
  for (old_slots = 64; old_slots < count * 2; old_slots *= 2)
    ;
  old_names = XCNEWVEC (const char *, old_slots);
  for (char *p = text, *e; (e = strchr (p, '\n')); p = e + 1)
    {
      *e = 0;
      size_t i = hash_name (p) & (old_slots - 1);
      while (old_names[i])
	i = (i + 1) & (old_slots - 1);
      old_names[i] = p;
    }
}

static bool
old_has (const char *name)
{
  for (size_t i = hash_name (name) & (old_slots - 1); old_names[i]; i = (i + 1) & (old_slots - 1))
    if (!strcmp (old_names[i], name))
      return true;
  return false;
}

static bool touches_main (tree, int = 0);

bool resident_bodies_mode = false;
static location_t bodies_from;	/* the new text starts after this */
static auto_vec<tree> patched;	/* the functions with new bodies */
static unsigned next_body = 0;
static const char *source_after_bodies;	/* a file that compiles with these bodies */
static bool was_nothrow;	/* its old body does not throw */
static hash_set<tree> *dropped;	/* variables of headers that other objects initialize */
static hash_set<tree> *inlined;	/* functions with always_inline that this file uses */
static char *nothrow_path;	/* the functions of this file that do not throw, by their body and not by their type */

static bool
in_main_file (location_t loc)
{
  if (resident_bodies_mode)
    return linemap_location_before_p (line_table, bodies_from, loc);
  const char *file = LOCATION_FILE (loc);
  return file && (file == main_input_filename || !strcmp (file, main_input_filename));
}

bool
resident_in_main (location_t loc)
{
  return in_main_file (loc);
}

/* Whether a type, a template argument or a function depends on something that the main file declares.  In function mode,
   only on what is inside of an edited function, as nothing else there has changed.  */
static bool
touches_main (tree t, int depth)
{
  if (!t || t == error_mark_node)
    return false;
  if (depth > 40)
    return true;
  if (TREE_CODE (t) == TREE_VEC)
    {
      for (int i = 0; i < TREE_VEC_LENGTH (t); i++)
	if (touches_main (TREE_VEC_ELT (t, i), depth + 1))
	  return true;
      return false;
    }
  if (ARGUMENT_PACK_P (t))
    return touches_main (ARGUMENT_PACK_ARGS (t), depth + 1);
  if (TREE_CODE (t) == NAMESPACE_DECL || TREE_CODE (t) == TRANSLATION_UNIT_DECL)
    return false;
  if (TYPE_P (t))
    {
      if (OVERLOAD_TYPE_P (t))
	{
	  tree name = TYPE_MAIN_DECL (TYPE_MAIN_VARIANT (t));
	  if (name && !resident_function_mode && in_main_file (DECL_SOURCE_LOCATION (name)))
	    return true;
	  if (CLASS_TYPE_P (t) && CLASSTYPE_TEMPLATE_INFO (t)
	      && touches_main (CLASSTYPE_TI_ARGS (t), depth + 1))
	    return true;
	  return name && touches_main (CP_DECL_CONTEXT (name), depth + 1);
	}
      if (FUNC_OR_METHOD_TYPE_P (t))
	for (tree a = TYPE_ARG_TYPES (t); a; a = TREE_CHAIN (a))
	  if (touches_main (TREE_VALUE (a), depth + 1))
	    return true;
      if (TYPE_PTRMEM_P (t))
	return touches_main (TYPE_PTRMEM_CLASS_TYPE (t), depth + 1)
	       || touches_main (TYPE_PTRMEM_POINTED_TO_TYPE (t), depth + 1);
      return touches_main (TREE_TYPE (t), depth + 1);
    }
  if (DECL_P (t))
    {
      if (resident_bodies_mode && is_edited (t))
	return true;
      if (resident_function_mode ? is_edited (t) : in_main_file (DECL_SOURCE_LOCATION (t)))
	return true;
      if (VAR_OR_FUNCTION_DECL_P (t) && DECL_LANG_SPECIFIC (t) && DECL_TEMPLATE_INFO (t)
	  && touches_main (DECL_TI_ARGS (t), depth + 1))
	return true;
      return touches_main (CP_DECL_CONTEXT (t), depth + 1);
    }
  if (CONSTANT_CLASS_P (t))
    return touches_main (TREE_TYPE (t), depth + 1);
  if (EXPR_P (t))
    {
      for (int i = 0; i < TREE_OPERAND_LENGTH (t); i++)
	if (touches_main (TREE_OPERAND (t, i), depth + 1))
	  return true;
      return false;
    }
  return true;
}

/* Whether another file, or the object from before the edit, has this function.  If none has and CLAIM is set, this
   file gets it.  */
static bool
claimed_elsewhere (tree decl, const char *name, bool claim)
{
  if (resident_function_mode && old_has (name))
    return !touches_main (decl);
  if (!claims)
    return false;
  const uint64_t h = hash_name (name), key = h >> 24 << 24, self = unit + 1;
  const uint64_t mine = key | self | (keep_mode ? since_edit : 0), number = reserved - 1;
  for (size_t i = h & (claim_slots - 1), n = 0; n < 64; i = (i + 1) & (claim_slots - 1), n++)
    {
      uint64_t old = __atomic_load_n (&claims[i], __ATOMIC_ACQUIRE);
      if (!old || (old >> 24 == key >> 24 && !(old & number))) /* free, or its file was compiled again */
	{
	  if (!claim || __atomic_compare_exchange_n (&claims[i], &old, mine | (old & too_large), false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
	    return false;
	}
      if (old >> 24 == key >> 24 && (old & reserved) && (old & number) == self)
	{
	  if (claim)
	    __atomic_store_n (&claims[i], mine | (old & too_large), __ATOMIC_RELEASE);
	  return false;
	}
      if (old >> 24 == key >> 24)
	{
	  if ((old & number) != self)
	    return !keep_mode || !touches_main (decl);
	  return keep_mode && !(old & since_edit) && !touches_main (decl);
	}
    }
  return false;
}

/* Whether a file found NAME too large to be inlined.  With SET, this one did.  */
static bool
known_large (const char *name, bool set = false)
{
  if (!claims)
    return false;
  const uint64_t h = hash_name (name), key = h >> 24;
  for (size_t i = h & (claim_slots - 1), n = 0; n < 64; i = (i + 1) & (claim_slots - 1), n++)
    {
      uint64_t old = __atomic_load_n (&claims[i], __ATOMIC_ACQUIRE);
      if (!old)
	return false;
      if (old >> 24 == key)
	{
	  if (set && !(old & too_large))
	    __atomic_fetch_or (&claims[i], too_large, __ATOMIC_ACQ_REL);
	  return set || (old & too_large);
	}
    }
  return false;
}

/* Files learn from each other which functions are too large, so an earlier file can have the body of one that a later file
   does without.  After an edit each file decides as before, so that its functions get the same code, see
   resident-reuse.cc.  */
typedef hash_set<int_hash<uint64_t, 0, 1>> hashes;
static hashes *was_small, *is_small;

static bool
large_for_this_file (const char *name)
{
  const uint64_t h = hash_name (name) | 2;
  if ((was_small && was_small->contains (h)) || !known_large (name))
    {
      if (!is_small)
	is_small = new hashes;
      is_small->add (h);
      return false;
    }
  return true;
}

static void
read_small (void)
{
  if (!optimize)
    return;
  if (FILE *f = fopen (concat (nothrow_path, ".small", NULL), "r"))
    {
      was_small = new hashes;
      uint64_t all[512];
      for (size_t n; (n = fread (all, 8, 512, f));)
	for (size_t i = 0; i < n; i++)
	  was_small->add (all[i]);
      fclose (f);
    }
}

static void
write_small (void)
{
  if (!optimize || !is_small)
    return;
  if (FILE *f = fopen (concat (nothrow_path, ".small", NULL), "w"))
    {
      for (uint64_t h : *is_small)
	fwrite (&h, 8, 1, f);
      fclose (f);
    }
}

static void share_rest (bool = false);
static char *read_text (const char *, size_t *);
static bool write_calls (void);
static const char *calls_path;	/* without shared headers: the folder for the slots that this file calls */

/* With optimization: what the object of this file was made from, and the functions of headers that it has for other files
   and that it takes from them.  */
struct unit_head
{
  char mark[8];
  uint64_t key[2], object[4];
  uint32_t kept, given;
};
static unit_head this_unit;
static bool unit_known, unit_same, unit_checked;
static int unit_warnings;
static vec<const char *> late_kept, late_given;
static char *object_path;

static bool
identify (const char *path, uint64_t *id)
{
  struct stat s;
  if (stat (path, &s))
    return false;
  id[0] = s.st_ino, id[1] = s.st_size, id[2] = s.st_mtim.tv_sec, id[3] = s.st_mtim.tv_nsec;
  return true;
}

/* The object that is there: NAME.o for NAME.log.nothrow.  */
static char *
object_there (void)
{
  char *path = xstrdup (nothrow_path);
  strcpy (path + strlen (path) - strlen (".log.nothrow"), ".o");
  return path;
}

/* Whether the object from before the edit is what the optimizations would make again.  */
static bool
as_before (void)
{
  if (unit < 0 || resident_function_mode || resident_bodies_mode || keep_mode || seen_error ())
    return false;
  const double start = phase[0] ? processor_time () : 0;
  memcpy (this_unit.mark, "gccunit", 8);
  unit_known = resident_reuse_unit (this_unit.key, &unit_warnings);
  unit_head old;
  uint64_t id[4];
  bool same = false;
  if (FILE *f = unit_known ? fopen (concat (nothrow_path, ".unit", NULL), "r") : NULL)
    {
      same = fread (&old, sizeof old, 1, f) == 1 && !memcmp (old.mark, this_unit.mark, 8) && !memcmp (old.key, this_unit.key, 16)
	     && identify (object_there (), id) && !memcmp (id, old.object, sizeof id) && (claims || !(old.kept + old.given));
      /* What it takes from other files must still be there.  The names of those come first.  */
      char *name = NULL;
      size_t room = 0;
      for (unsigned i = 0; same && i < old.given + old.kept; i++)
	if (getdelim (&name, &room, 0, f) < 0 || (!claimed_elsewhere (NULL_TREE, name, true) && i < old.given))
	  same = false;
      free (name);
      fclose (f);
    }
  if (phase[0])
    fprintf (stderr, "unit: %s, key %.0f ms\n", same ? "as before" : unit_known ? "changed" : "no key", processor_time () - start);
  unit_checked = same && resident_test_switch ("GCCPLUS_CHECK_REUSE");
  unit_same = same && !unit_checked && !resident_test_switch ("GCCPLUS_NO_UNIT");
  return unit_same;
}

/* After the assembler.  */
static void
finish_unit (void)
{
  if (unit_same)
    {
      unlink (object_path);
      if (link (object_there (), object_path))
	fatal_error (UNKNOWN_LOCATION, "cannot make %qs: %m", object_path);
      return;
    }
  if (unit_checked)
    {
      size_t a, b;
      const char *was = read_text (object_there (), &a), *is = read_text (object_path, &b);
      if (a != b || memcmp (was, is, a))
	{
	  fprintf (stderr, "gccplus: other object for the same key: %s\n", object_path);
	  if (const char *dir = getenv ("GCCPLUS_CHECK_REUSE"); *dir == '/')
	    if (link (object_there (), concat (dir, "/", lbasename (object_path), ".was", NULL))
		|| link (object_path, concat (dir, "/", lbasename (object_path), ".is", NULL)))
	      fprintf (stderr, "gccplus: cannot keep them\n");
	}
    }
  const char *path = concat (nothrow_path, ".unit", NULL);
  FILE *f = NULL;
  if (!unit_known || seen_error () || unit_warnings != errorcount + warningcount + werrorcount
      || !identify (object_path, this_unit.object) || !(f = fopen (path, "w")))
    {
      unlink (path);
      return;
    }
  this_unit.kept = late_kept.length (), this_unit.given = late_given.length ();
  fwrite (&this_unit, sizeof this_unit, 1, f);
  for (const char *name : late_given)
    fwrite (name, 1, strlen (name) + 1, f);
  for (const char *name : late_kept)
    fwrite (name, 1, strlen (name) + 1, f);
  fclose (f);
}

static void
whole_file_optimized (void)
{
  share_rest ();
  if (unit >= 0 && !seen_error ())
    resident_reuse_init (concat (nothrow_path, ".functions", NULL));
}

static void
make_external (tree decl)
{
  DECL_COMDAT (decl) = 0;
  DECL_WEAK (decl) = 0;
  DECL_EXTERNAL (decl) = 1;
  if (!DECL_LANG_SPECIFIC (decl)) /* made by an optimization */
    return;
  DECL_NOT_REALLY_EXTERN (decl) = 0;
  DECL_INTERFACE_KNOWN (decl) = 1;
}

/* For a template function that waits for its instantiation at the end of the file: whether that is not needed, as the code
   is in another object.  */
bool
resident_skip (tree decl)
{
  if (unit < 0)
    return false;
  static const bool show = getenv ("GCCPLUS_PENDING");
  if (show && decl && DECL_P (decl))
    fprintf (stderr, "pending unit %d eof %d explicit %d known %d initial %d: %s\n", unit, at_eof, DECL_LANG_SPECIFIC (decl) && DECL_TEMPLATE_INFO (decl) && DECL_EXPLICIT_INSTANTIATION (decl), DECL_INTERFACE_KNOWN (decl), DECL_INITIAL (decl) != NULL_TREE, IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (decl)));
  if (unit < 0 || !claims || seen_error () || !at_eof || !decl || TREE_CODE (decl) != FUNCTION_DECL
      || !DECL_TEMPLOID_INSTANTIATION (decl)
      || (!resident_function_mode && (DECL_EXPLICIT_INSTANTIATION (decl) || DECL_INTERFACE_KNOWN (decl)))
      || !TREE_PUBLIC (decl) || DECL_IMMEDIATE_FUNCTION_P (decl) || undeduced_auto_decl (decl)
      || DECL_INITIAL (decl) || lookup_attribute ("always_inline", DECL_ATTRIBUTES (decl)))
    return false;
  tree clone;
  if (!DECL_MAYBE_IN_CHARGE_CDTOR_P (decl))
    {
      if (optimize && !large_for_this_file (IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (decl))))
	return false;
      if (!claimed_elsewhere (decl, IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (decl)), false))
	return false;
      make_external (decl);
      skipped++;
      return true;
    }
  /* The variants of a constructor or destructor are in one group, or each has its own.  */
  tree complete = NULL_TREE, base = NULL_TREE;
  FOR_EACH_CLONE (clone, decl)
    if (DECL_NAME (clone) == complete_ctor_identifier || DECL_NAME (clone) == complete_dtor_identifier)
      complete = clone;
    else if (DECL_NAME (clone) == base_ctor_identifier || DECL_NAME (clone) == base_dtor_identifier)
      base = clone;
  if (!complete || !base)
    return false;
  if (optimize && !large_for_this_file (IDENTIFIER_POINTER (cdtor_comdat_group (complete, base))))
    return false;
  if (!claimed_elsewhere (decl, IDENTIFIER_POINTER (cdtor_comdat_group (complete, base)), false))
    FOR_EACH_CLONE (clone, decl)
      if (!claimed_elsewhere (decl, IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (clone)), false))
	return false;
  make_external (decl);
  FOR_EACH_CLONE (clone, decl)
    make_external (clone);
  skipped++;
  return true;
}

/* A name that belongs to the old object of this file, or for NEW_CODE to the new one.  */
static void
rename_symbol (tree decl, bool new_code)
{
  const char *name = IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (decl));
  char *longer = XNEWVEC (char, strlen (name) + 24);
  sprintf (longer, "%s.gp%d%s", name, unit, new_code ? "n" : "");
  symtab->change_decl_assembler_name (decl, get_identifier (longer));
  free (longer);
  TREE_PUBLIC (decl) = 1;
  DECL_VISIBILITY (decl) = VISIBILITY_HIDDEN;
  DECL_VISIBILITY_SPECIFIED (decl) = 1;
  if (DECL_RTL_SET_P (decl))
    SET_DECL_RTL (decl, NULL);
}


static int
limit_of (const char *variable, int usual)
{
  const char *s = getenv (variable);
  return s ? atoi (s) : usual;
}

static tree
count_tree (tree *, int *, void *left)
{
  return --*(int *) left < 0 ? integer_zero_node : NULL_TREE;
}

/* Whether nobody will inline FN, by the size of its body before all optimizations.  */
static bool
large_body (tree fn)
{
  static const int most = limit_of ("GCCPLUS_LARGE", 600);
  if (DECL_DISREGARD_INLINE_LIMITS (fn))
    return false;
  int left = most;
  return DECL_SAVED_TREE (fn) && cp_walk_tree (&DECL_SAVED_TREE (fn), count_tree, &left, NULL);
}

/* What the server found that the program reaches, for all files together: an answer for each file, and the names.  */
static uint32_t *answers;
static uint64_t *reached;
static size_t answer_slots, reached_slots;
static hash_set<symtab_node *> *large_early; /* that one file will emit */

/* For a function that something here uses: whether another file emits it.  Turns it and its group into declarations then.  */
static bool
emitted_elsewhere (symtab_node *symbol)
{
  if (resident_function_mode && !symbol->definition && !TREE_PUBLIC (symbol->decl)
      && VAR_OR_FUNCTION_DECL_P (symbol->decl)
      && old_has (IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (symbol->decl))))
    {
      DECL_EXTERNAL (symbol->decl) = 1;
      rename_symbol (symbol->decl, false);
    }
  if (tree var = symbol->decl; resident_bodies_mode && VAR_P (var) && !TREE_PUBLIC (var)
      && TREE_STATIC (var) && !decl_function_context (var) && !touches_main (var)
      && (!TREE_READONLY (var) || (dropped && dropped->contains (var))))
    whole_file ("a variable that each file has for itself");
  cgraph_node *node = dyn_cast<cgraph_node *> (symbol);
  if (!node || !node->definition)
    return false;
  if (DECL_DISREGARD_INLINE_LIMITS (node->decl) && !DECL_IN_SYSTEM_HEADER (node->decl)
      && !in_main_file (DECL_SOURCE_LOCATION (node->decl)))
    {
      if (!inlined)
	inlined = new hash_set<tree>;
      inlined->add (DECL_ASSEMBLER_NAME (node->decl));
    }
  if (phase[0])
    phase[2] = processor_time ();
  tree decl = node->decl;
  if (node->aux || !DECL_COMDAT (decl) || !TREE_PUBLIC (decl) || DECL_EXTERNAL (decl) || node->force_output)
    return false;
  tree group = node->get_comdat_group_id ();
  if (!group)
    return false;
  auto_vec<symtab_node *, 8> all;
  all.safe_push (node);
  if (node->same_comdat_group)
    for (symtab_node *n = node->same_comdat_group; n != node; n = n->same_comdat_group)
      all.safe_push (n);
  for (symtab_node *n : all)
    if (n->aux || n->force_output || TREE_CODE (n->decl) != FUNCTION_DECL
	|| lookup_attribute ("always_inline", DECL_ATTRIBUTES (n->decl)))
      return false;
  /* A file that uses a small function gets its body, so that it can inline it.  See share_rest for the others.  */
  if (optimize)
    {
      bool large = false;
      for (symtab_node *n : all)
	large = large || large_body (n->decl);
      large = large || large_for_this_file (IDENTIFIER_POINTER (group));
      if (!large)
	return false;
      /* What the program does not reach does not count, see ask_what_is_reached.  */
      if (answers && !claimed_elsewhere (decl, IDENTIFIER_POINTER (group), false))
	{
	  if (!large_early)
	    large_early = new hash_set<symtab_node *>;
	  large_early->add (node);
	  return false;
	}
    }
  const char *own = resident_function_mode ? IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (decl)) : NULL;
  if (!(own && old_has (own) && !touches_main (decl)) && !claimed_elsewhere (decl, IDENTIFIER_POINTER (group), true))
    {
      /* Other files rely on it now, also if the call here turns out to be dead.  */
      node->force_output = true;
      kept++;
      if (optimize)
	known_large (IDENTIFIER_POINTER (group), true);
      if (trace_reuse)
	fprintf (stderr, "kept %s\n", IDENTIFIER_POINTER (group));
      return false;
    }
  given++;
  if (trace_reuse)
    fprintf (stderr, "given %s\n", IDENTIFIER_POINTER (group));
  leave_to_others (all);
  return true;
}

/* After inlining: of the shared functions that are still called, one file writes each.  */
static void
share_rest (bool early)
{
  if (phase[0] && !early)
    {
      phase[3] = processor_time ();
      stamp ("inlined");
    }
  static const bool on = !getenv ("GCCPLUS_KEEP_SMALL");
  if (unit < 0 || !claims || !optimize || resident_function_mode || resident_bodies_mode || seen_error () || !on)
    return;
  static const int most = limit_of ("GCCPLUS_LARGE_CLEAN", 250);
  hash_set<symtab_node *> seen;
  auto_vec<symtab_node *, 64> work;
  auto add = [&] (symtab_node *n) { if (!seen.add (n)) work.safe_push (n); };
  symtab_node *node;
  FOR_EACH_SYMBOL (node)
    if (node->definition && !DECL_EXTERNAL (node->decl)
	&& (node->force_output || node->forced_by_abi || node->ref_by_asm || node->no_reorder || DECL_PRESERVE_P (node->decl)
	    || (TREE_PUBLIC (node->decl) && !DECL_COMDAT (node->decl))
	    || (TREE_CODE (node->decl) == FUNCTION_DECL
		&& (DECL_STATIC_CONSTRUCTOR (node->decl) || DECL_STATIC_DESTRUCTOR (node->decl)))))
      add (node);
  auto_vec<symtab_node *, 64> gone;
  while (work.length ())
    {
      node = work.pop ();
      if (!node->definition || (DECL_EXTERNAL (node->decl) && !is_a<cgraph_node *> (node)))
	continue;
      cgraph_node *f = dyn_cast<cgraph_node *> (node);
      if (f && !f->inlined_to)
	{
	  if (DECL_EXTERNAL (f->decl))
	    continue;
	  auto_vec<symtab_node *, 8> all;
	  all.safe_push (f);
	  if (f->same_comdat_group)
	    for (symtab_node *n = f->same_comdat_group; n != f; n = n->same_comdat_group)
	      all.safe_push (n);
	  tree group = f->get_comdat_group_id ();
	  bool can = group && DECL_COMDAT (f->decl) && (!early || large_early->contains (f));
	  for (symtab_node *n : all)
	    can = can && !n->force_output && TREE_CODE (n->decl) == FUNCTION_DECL
		  && !lookup_attribute ("always_inline", DECL_ATTRIBUTES (n->decl));
	  if (can)
	    {
	      const bool elsewhere = claimed_elsewhere (f->decl, IDENTIFIER_POINTER (group), true);
	      int size = 0;
	      if (!elsewhere)
		for (symtab_node *n : all)
		  if (function *body = DECL_STRUCT_FUNCTION (n->decl); body && body->cfg)
		    {
		      basic_block bb;
		      FOR_EACH_BB_FN (bb, body)
			for (gimple_stmt_iterator i = gsi_start_nondebug_bb (bb); !gsi_end_p (i); gsi_next_nondebug (&i))
			  size++;
		    }
	      if (size > most || early)
		known_large (IDENTIFIER_POINTER (group), true);
	      for (symtab_node *n : all)
		{
		  seen.add (n);
		  if (elsewhere)
		    gone.safe_push (n);
		  else
		    {
		      n->force_output = true;
		      if (n != f)
			work.safe_push (n);
		    }
		}
	      if (early)
		{
		  (elsewhere ? given : kept)++;
		  if (elsewhere)
		    continue;
		}
	      else if (elsewhere)
		{
		  given_late++;
		  late_given.safe_push (IDENTIFIER_POINTER (group));
		  continue;
		}
	      else
		{
		  kept++;
		  late_kept.safe_push (IDENTIFIER_POINTER (group));
		}
	    }
	  else
	    for (symtab_node *n : all)
	      add (n);
	}
      if (f)
	{
	  for (cgraph_edge *e = f->callees; e; e = e->next_callee)
	    add (e->callee);
	}
      ipa_ref *ref = NULL;
      for (unsigned i = 0; node->iterate_reference (i, ref); i++)
	add (ref->referred);
    }
  leave_to_others (gone, early);
  symtab->remove_unreachable_nodes (NULL);
}

/* Other files write these.  What is public becomes a declaration.  */
static void
leave_to_others (vec<symtab_node *> &all, bool early)
{
  for (symtab_node *n : all)
    {
      if (n->same_comdat_group)
	n->remove_from_same_comdat_group ();
      n->set_comdat_group (NULL);
      if (!TREE_PUBLIC (n->decl)) /* a part of another one in the group, which goes with it */
	continue;
      make_external (n->decl);
      if (cgraph_node *thunk = dyn_cast<cgraph_node *> (n); thunk && thunk->thunk)
	{
	  /* Unlike a function without a body, a thunk would still count as defined here.  */
	  thunk->reset ();
	  thunk->thunk = false;
	}
      /* The passes that optimize look at each function that is called, and expect a body of each that is defined.  */
      if (cgraph_node *f = dyn_cast<cgraph_node *> (n); optimize && f && (!f->analyzed || early))
	{
	  if (f->previous == f)
	    symtab_wake_1 (f);
	  if (f->analyzed && !f->alias && !f->thunk)
	    f->release_body ();
	  f->reset ();
	}
    }
}

static void
at_step (cpp_reader *)
{
  resident_at_step = waiting || source_after_bodies;
}

/* While a layer loads, the process forks before a header.  The child goes on.  The parent waits: when a header has an
   error, it goes on from here without that one, and otherwise the child ends it.  A fork takes about 10 ms, so that a
   child loads headers for some time before the next one.  */
static bool at_header, on_trial;
static int header_number, trial_start;
static timespec trial_time;
static char *failed_headers;

static void
before_header (cpp_reader *)
{
  resident_at_step = at_header = waiting;
}

static void
end_trial (void)
{
  if (!on_trial)
    return;
  on_trial = false;
  const pid_t parent = getppid ();
  prctl (PR_SET_PDEATHSIG, 0);
  kill (parent, SIGUSR1);
  while (getppid () == parent)
    usleep (50);
  /* The layer below is the parent now.  */
  prctl (PR_SET_PDEATHSIG, SIGKILL);
  if (getppid () == 1)
    _exit (0);
}

static void say (const char *);

/* The server has to know which process loads the layer now.  */
static void
say_loader (void)
{
  char text[32];
  snprintf (text, sizeof text, "P %d", (int) getpid ());
  say (text);
}

/* Ends a child whose last header has an error.  Its status says which one that is, counted from the fork.  */
static void
check_trial (void)
{
  if (!on_trial || !seen_error ())
    return;
  fflush (NULL);
  _exit (MIN (header_number - trial_start, 255));
}

static void
try_header (void)
{
  check_trial ();
  timespec now;
  clock_gettime (CLOCK_MONOTONIC, &now);
  if (on_trial && header_number - trial_start < 250
      && (now.tv_sec - trial_time.tv_sec) * 1000 + (now.tv_nsec - trial_time.tv_nsec) / 1000000 < 100)
    {
      header_number++;
      return;
    }
  end_trial ();
  for (;;)
    {
      fflush (NULL);
      const pid_t p = fork ();
      if (p <= 0)
	{
	  if (p == 0)
	    {
	      start_process ();
	      prctl (PR_SET_PDEATHSIG, SIGKILL);
	      on_trial = true;
	      trial_start = header_number;
	      clock_gettime (CLOCK_MONOTONIC, &trial_time);
	      say_loader ();
	    }
	  header_number++;
	  return;
	}
      int status;
      while (waitpid (p, &status, 0) < 0 && errno == EINTR)
	;
      say_loader ();
      /* After a crash the header is not known.  The first one goes then, and the others get another try.  */
      int failed = header_number + (WIFEXITED (status) && WEXITSTATUS (status) ? WEXITSTATUS (status) - 1 : 0);
      char name[64];
      for (;; failed++)
	{
	  snprintf (name, sizeof name, "GCCPLUS_SKIP_%d_%d", layer, failed);
	  if (!cpp_defined (parse_in, (const unsigned char *) name, strlen (name)))
	    break;
	  if (failed > header_number + 1000)
	    fatal_error (UNKNOWN_LOCATION, "the headers cannot load");
	}
      cpp_define (parse_in, name);
      snprintf (name, sizeof name, " %d", failed);
      failed_headers = concat (failed_headers ? failed_headers : "", name, NULL);
    }
}

extern void ggc_start_process (void);
extern void resident_start_memory (void);

/* After a fork: memory of this process alone.  */
static void
start_process (void)
{
  resident_start_memory ();
  ggc_start_process ();
}

/* Puts the code and the constants of the compiler on large pages, which all forks share.  The processor then finds their
   addresses faster.  */
extern "C" char __executable_start[] __attribute__ ((weak));

static void
move_code (void)
{
#if defined (__x86_64__) || defined (__aarch64__)
  const uintptr_t large = 2 << 20;
  if (!__executable_start || getenv ("GCCPLUS_SMALL_PAGES"))
    return;
  struct { uintptr_t from, to; bool code; } parts[8];
  int count = 0;
  /* The parts of the file that nobody writes to.  */
  if (FILE *f = fopen ("/proc/self/maps", "r"))
    {
      char line[4400], rights[8];
      unsigned long a, b, place, node, own = 0;
      unsigned major, minor;
      while (count < 8 && fgets (line, sizeof line, f))
	if (sscanf (line, "%lx-%lx %7s %lx %x:%x %lu", &a, &b, rights, &place, &major, &minor, &node) == 7 && node)
	  {
	    if (a == (uintptr_t) __executable_start)
	      own = node;
	    if (node == own && rights[1] != 'w')
	      parts[count++] = { a, b, rights[2] == 'x' };
	  }
      fclose (f);
    }
  for (int i = 0; i < count; i++)
    {
      const uintptr_t from = (parts[i].from + large - 1) & -large, to = parts[i].to & -large;
      if (from >= to)
	continue;
      const size_t size = to - from;
      char *room = (char *) mmap (NULL, size + large, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (room == (char *) MAP_FAILED)
	return;
      char *copy = (char *) (((uintptr_t) room + large - 1) & -large);
      madvise (copy, size, MADV_HUGEPAGE);
      memcpy (copy, (char *) from, size);
      __builtin___clear_cache (copy, copy + size);
      if (!mprotect (copy, size, parts[i].code ? PROT_READ | PROT_EXEC : PROT_READ))
	mremap (copy, size, size, MREMAP_MAYMOVE | MREMAP_FIXED, (void *) from);
    }
#endif
}

static void
ignore (cpp_reader *)
{
}

/* A compiler that waits for new text.  It compiles one file with the output of plain GCC: nothing here is shared with other
   files, and none of the changes for layers is on.  It reads the file up to a line below the last #include, handles all
   of that, and waits.  For each request a fork of it reads the rest of the file as it is then.

   GCCPLUS_SPLIT has the number of a socket and the place where to split at the earliest.  The compiler says "W PLACE" when
   it waits, or "N" if it cannot.  A request has the paths of the object, the messages and the list of files that it looks
   for from there on.  The answer is "D STATUS TIME": 0 for good, 77 if the text above the split changed, and the processor
   time in microseconds.  */

extern size_t cpp_split_at;
extern bool cpp_split_now;
extern size_t cpp_split_place (cpp_reader *);
extern bool cpp_split_continue (cpp_reader *, const char *);
extern void cpp_list_inputs (const char *);
extern void (*written_hook) (void);
static int split_fd = -1;

static void
split_say (const char *text)
{
  if (send (split_fd, text, strlen (text) + 1, MSG_NOSIGNAL) < 0)
    _exit (1);
}

static void
split_init (const char *how)
{
  if (sscanf (how, "%d %zu", &split_fd, &cpp_split_at) != 2)
    fatal_error (UNKNOWN_LOCATION, "bad %<GCCPLUS_SPLIT%>");
  unsetenv ("GCCPLUS_SPLIT");
  fcntl (split_fd, F_SETFD, FD_CLOEXEC);
  start_process ();
}

/* Whether the end of the tokens is that of the split.  */
bool
resident_split_token (void)
{
  return cpp_split_now;
}

/* Not here: try the next line.  */
void
resident_split_later (void)
{
  cpp_split_now = false;
  cpp_split_at = cpp_split_place (parse_in) + 1;
}

static void
split_written (void)
{
  int status = 0;
  if ((waitpid (assembler, &status, 0) < 0 || status) && !seen_error ())
    error ("the assembler failed");
}

/* The assembly of a request goes to an assembler, first what the file has already.  */
static void
split_assembler (char *object)
{
  int ends[2];
  if (pipe2 (ends, O_CLOEXEC))
    fatal_error (UNKNOWN_LOCATION, "cannot create a pipe: %m");
  fcntl (ends[1], F_SETPIPE_SZ, 1 << 20);
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init (&actions);
  posix_spawn_file_actions_adddup2 (&actions, ends[0], 0);
  const char *as = getenv ("GCCPLUS_AS");
  char *words = xstrdup (as ? as : "as\n");
  auto_vec<char *> args;
  for (char *w = strtok (words, "\n"); w; w = strtok (NULL, "\n"))
    args.safe_push (w);
  args.safe_push (xstrdup ("-o"));
  args.safe_push (object);
  args.safe_push (NULL);
  if (int e = posix_spawnp (&assembler, args[0], &actions, NULL, args.address (), environ))
    fatal_error (UNKNOWN_LOCATION, "cannot start %qs: %s", args[0], xstrerror (e));
  close (ends[0]);
  FILE *f = fopen (asm_file_name, "r");
  char text[4096];
  for (size_t n; f && (n = fread (text, 1, sizeof text, f)) > 0;)
    if (write (ends[1], text, n) != (ssize_t) n)
      fatal_error (UNKNOWN_LOCATION, "cannot write to the assembler: %m");
  if (f)
    fclose (f);
  dup2 (ends[1], fileno (asm_out_file));
  close (ends[1]);
  written_hook = split_written;
}

/* Waits at the split, and returns in a process that compiles the rest.  */
static void
resident_wait (void)
{
  cpp_split_now = false;
  if (seen_error () || !asm_out_file || !asm_file_name)
    {
      split_say ("N");
      _exit (0);
    }
  fflush (NULL);
  char text[4200];
  snprintf (text, sizeof text, "W %zu", cpp_split_place (parse_in));
  split_say (text);
  for (;;)
    {
      ssize_t n = recv (split_fd, text, sizeof text - 1, 0);
      if (n <= 0)
	_exit (0);
      text[n] = 0;
      pid_t p = fork ();
      if (p == 0)
	{
	  prctl (PR_SET_PDEATHSIG, SIGKILL);
	  close (split_fd);
	  split_fd = -1;
	  start_process ();
	  if (!cpp_split_continue (parse_in, main_input_filename))
	    _exit (77);
	  global_dc->get_file_cache ().forcibly_evict_file (main_input_filename);
	  char *object = xstrdup (text), *end = text + n, *log = text + strlen (text) + 1;
	  if (log < end)
	    {
	      int f = open (log, O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0644);
	      dup2 (f, 2);
	      char *list = log + strlen (log) + 1;
	      cpp_list_inputs (list < end ? xstrdup (list) : NULL);
	    }
	  split_assembler (object);
	  return;
	}
      int status = -1;
      rusage use = {};
      while (p > 0 && wait4 (p, &status, 0, &use) < 0 && errno == EINTR)
	;
      snprintf (text, sizeof text, "D %d %ld", WIFEXITED (status) ? WEXITSTATUS (status) : 1,
		(long) ((use.ru_utime.tv_sec + use.ru_stime.tv_sec) * 1000000 + use.ru_utime.tv_usec + use.ru_stime.tv_usec));
      split_say (text);
    }
}

void
resident_init (void)
{
  if (const char *how = getenv ("GCCPLUS_SPLIT"))
    split_init (how);
  const char *fd = getenv ("GCCPLUS_FD");
  if (!fd)
    {
      if ((calls_path = getenv ("GCCPLUS_CALLS")) && optimize)
	symtab_unit_hook = write_calls;
      return;
    }
  first_fd = atoi (fd);
  waiting = resident_active = true;
  unsetenv ("GCCPLUS_FD");
  prctl (PR_SET_PDEATHSIG, SIGKILL);
  move_code ();
  start_process ();
  c_register_pragma_with_early_handler ("GCC", "gccplus_step", ignore, at_step);
  c_register_pragma_with_early_handler ("GCC", "gccplus_header", ignore, before_header);
  cpp_included_hook = note_include;
  cpp_callbacks *callbacks = cpp_get_callbacks (parse_in);
  define_before = callbacks->define, undef_before = callbacks->undef;
  callbacks->define = at_define, callbacks->undef = at_undef;
  compiled_hook = resident_finish;
  if (const char *table = getenv ("GCCPLUS_REACHED"))
    {
      int file = -1;
      sscanf (table, "%d %zu %zu", &file, &answer_slots, &reached_slots);
      void *p = mmap (NULL, answer_slots * 4 + reached_slots * 8, PROT_READ, MAP_SHARED, file, 0);
      if (p != MAP_FAILED)
	answers = (uint32_t *) p, reached = (uint64_t *) (answers + answer_slots);
      close (file);
    }
  if (const char *table = getenv ("GCCPLUS_CLAIMS"))
    {
      int file = -1;
      sscanf (table, "%d %zu", &file, &claim_slots);
      claims = (uint64_t *) mmap (NULL, claim_slots * 8, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
      if (claims == MAP_FAILED)
	claims = NULL;
      close (file);
    }
}

static void
say (const char *text)
{
  if (send (first_fd + layer, text, strlen (text) + 1, MSG_NOSIGNAL) < 0)
    _exit (1);
}

/* Where the text of a header changed, from the first changed character to after the last, in the old and in the new text.  */
struct place { int line, column; };
struct change { place from, to, new_from, new_to; bool found; };

static bool
before (place a, place b)
{
  return a.line < b.line || (a.line == b.line && a.column < b.column);
}

static place
place_of (location_t loc)
{
  expanded_location e = expand_location (loc);
  return { e.line, e.column };
}

/* The place in the new text of what is outside of all changes.  */
static place
moved (const vec<change> &all, place p)
{
  place r = p;
  for (const change &c : all)
    if (!before (p, c.to))
      {
	r.line = p.line + c.new_to.line - c.to.line;
	r.column = p.line == c.to.line ? p.column + c.new_to.column - c.to.column : p.column;
      }
  return r;
}

static char *
read_text (const char *path, size_t *size)
{
  int fd = open (path, O_RDONLY | O_CLOEXEC);
  struct stat s;
  if (fd < 0 || fstat (fd, &s))
    whole_file ("cannot read a header");
  char *text = XNEWVEC (char, s.st_size + 1);
  if (read (fd, text, s.st_size) != s.st_size)
    whole_file ("cannot read a header");
  close (fd);
  text[s.st_size] = 0;
  *size = s.st_size;
  return text;
}

/* Macros in the new text of FN whose definition comes after FN in the headers.  */
static bool
is_assert (cpp_hashnode *n)
{
  return !ndebug_changes && NODE_LEN (n) == 6 && !memcmp (NODE_NAME (n), "assert", 6)
	 && in_system_header_at (n->value.macro->line);
}

static void
check_macros (const char *p, const char *end, tree fn)
{
  while (p < end)
    if (ISIDST (*p))
      {
	const char *q = p;
	while (q < end && ISIDNUM (*q))
	  q++;
	cpp_hashnode *n = cpp_lookup (parse_in, (const unsigned char *) p, q - p);
	if (cpp_user_macro_p (n) && n->value.macro && !is_assert (n)
	    && linemap_location_before_p (line_table, DECL_SOURCE_LOCATION (fn), n->value.macro->line))
	  whole_file ("a macro from after the function");
	p = q;
      }
    else if (ISDIGIT (*p))
      while (p < end && ISIDNUM (*p))
	p++;
    else
      p++;
}

/* LIST has a line for each header: its path, a tab and "line:column-line:column=line:column-line:column;" for each change.
   Finds the functions around all changes and writes their new text to PATH, which becomes the main file.  The other objects
   of the program call them by name, so that this object replaces their old code.  */
static void
resident_read_bodies (const char *list, const char *path)
{
  auto_vec<left_function> functions;
  cgraph_node *node;
  auto add = [&] (cgraph_node *n) {
    function *f = DECL_STRUCT_FUNCTION (n->decl);
    if (f && !n->alias && !n->thunk && (again ? f->cfg != NULL && !n->clone_of && !n->former_clone_of : DECL_SAVED_TREE (n->decl) != NULL_TREE))
      functions.safe_push ({ n->decl, f->function_end_locus });
  };
  FOR_EACH_FUNCTION (node)
    add (node);
  symtab_node *sleeper;
  if (again)
    functions.safe_splice (left_functions);
  else
    for (unsigned i = 0; symtab_asleep (i, &sleeper); i++)
      if (cgraph_node *f = safe_dyn_cast<cgraph_node *> (sleeper))
	add (f);
  size_t size;
  char *lines = read_text (list, &size);
  FILE *out = fopen (path, "w");
  if (!out)
    whole_file ("cannot write the new bodies");
  for (char *line = lines, *end; (end = strchr (line, '\n')); line = end + 1)
    {
      *end = 0;
      char *p = strchr (line, '\t');
      if (!p)
	whole_file ("a bad request");
      *p++ = 0;
      struct stat s;
      if (stat (line, &s))
	whole_file ("cannot read a header");
      auto_vec<change> all;
      while (*p)
	{
	  change c = {};
	  int n = 0;
	  if (sscanf (p, "%d:%d-%d:%d=%d:%d-%d:%d;%n", &c.from.line, &c.from.column, &c.to.line, &c.to.column, &c.new_from.line,
		      &c.new_from.column, &c.new_to.line, &c.new_to.column, &n) != 8 || !n)
	    whole_file ("a bad request");
	  p += n;
	  all.safe_push (c);
	}
      char *text = read_text (line, &size);
      auto_vec<char *> starts;
      starts.safe_push (text);
      for (char *q = text; (q = strchr (q, '\n')); )
	starts.safe_push (++q);
      auto at = [&] (place w) -> char *
	{
	  if (w.line < 1 || (unsigned) w.line > starts.length () || w.column < 1)
	    whole_file ("no columns");
	  char *r = starts[w.line - 1] + w.column - 1;
	  if (r > text + size)
	    whole_file ("no columns");
	  return r;
	};
      const char *known = NULL;	/* the last file name, and whether it is this header */
      bool same = false, any_same = false;
      for (auto [fn, end] : functions)
	{
	  if (!DECL_LANG_SPECIFIC (fn) || DECL_CLONED_FUNCTION_P (fn) || decl_function_context (fn) || LAMBDA_FUNCTION_P (fn))
	    continue;
	  const char *file = LOCATION_FILE (DECL_SOURCE_LOCATION (fn));
	  if (!file)
	    continue;
	  if (file != known)
	    {
	      struct stat o;
	      same = !strcmp (lbasename (file), lbasename (line)) && !stat (file, &o) && o.st_ino == s.st_ino && o.st_dev == s.st_dev;
	      known = file;
	    }
	  if (!same)
	    continue;
	  any_same = true;
	  const place from = place_of (DECL_SOURCE_LOCATION (fn)), to = place_of (end);
	  bool any = false;
	  for (change &c : all)
	    if (before (from, c.from) && !before (to, c.to))
	      any = c.found = true;
	    else if (before (c.from, to) && before (from, c.to))
	      whole_file ("an edit across the border of a function");
	  if (!any)
	    continue;
	  if (linemap_location_from_macro_expansion_p (line_table, DECL_SOURCE_LOCATION (fn))
	      || linemap_location_from_macro_expansion_p (line_table, end))
	    whole_file ("a function from a macro");
	  if ((again ? DECL_DECLARED_INLINE_P (fn) || DECL_COMDAT (fn) || DECL_CONSTRUCTOR_P (fn) || DECL_DESTRUCTOR_P (fn)
		       || (DECL_VIRTUAL_P (fn) && DECL_THUNKS (fn)) || MAIN_NAME_P (DECL_NAME (fn))
	       : !DECL_DECLARED_INLINE_P (fn) || !TREE_PUBLIC (fn))
	      || (DECL_REALLY_EXTERN (fn) && !again) || DECL_TEMPLATE_INFO (fn)
	      || (DECL_CLASS_SCOPE_P (fn) && CLASSTYPE_TEMPLATE_INFO (DECL_CONTEXT (fn)))
	      || DECL_DECLARED_CONSTEXPR_P (fn) || DECL_IMMEDIATE_FUNCTION_P (fn) || FNDECL_USED_AUTO (fn)
	      || DECL_CONSTRUCTOR_P (fn) || DECL_DESTRUCTOR_P (fn) || DECL_DEFAULTED_FN (fn) || DECL_COROUTINE_P (fn)
	      || lookup_attribute ("gnu_inline", DECL_ATTRIBUTES (fn)))
	    whole_file ("an edit in a function that can matter to its callers");
	  const place a = moved (all, from), b = moved (all, to);
	  const char *first = at (a), *last = at (b);
	  if (*last != '}' || last <= first)
	    whole_file ("no end of the function");
	  check_macros (first, last, fn);
	  fprintf (out, "#line %d \"%s\"\n%*s", a.line, file, a.column - 1, "");
	  fwrite (first, 1, last + 1 - first, out);
	  fputc ('\n', out);
	  patched.safe_push (fn);
	  if (resident_bodies_mode)
	    {
	      edited.safe_push (fn);
	      char *body = xstrndup (first, last - first);
	      fprintf (stderr, "gccplus: body: %s %llx %d\n", IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (fn)),
		       (unsigned long long) hash_name (body), (int) DECL_DISREGARD_INLINE_LIMITS (fn));
	      free (body);
	    }
	}
      /* The layer of a file can be one before this header.  Then the file reads the header itself.  */
      for (change &c : all)
	if (!c.found && (resident_bodies_mode || any_same || again) && getenv ("GCCPLUS_TIMES"))
	  fprintf (stderr, "no function at line %d\n", c.from.line);
      for (change &c : all)
	if (!c.found && (resident_bodies_mode || any_same || again))
	  whole_file ("an edit outside of plain functions");
    }
  if (fclose (out))
    whole_file ("cannot write the new bodies");
  bodies_from = line_table->highest_location;
}

bool
resident_has_bodies (void)
{
  return next_body < patched.length ();
}

tree
resident_next_body (void)
{
  if (!resident_has_bodies ())
    return NULL_TREE;
  tree fn = patched[next_body++];
  /* As before its first body.  */
  cgraph_node *node = cgraph_node::get_create (fn); /* it can sleep */
  note_vague_linkage_fn (fn); /* a layer took it from the list */
  node->reset ();
  node->definition = false;
  for (tree p = DECL_ARGUMENTS (fn); p; p = DECL_CHAIN (p))
    if (DECL_BY_REFERENCE (p))
      {
	TREE_TYPE (p) = TREE_TYPE (TREE_TYPE (p));
	DECL_BY_REFERENCE (p) = 0;
	TREE_ADDRESSABLE (p) = 0;
	relayout_decl (p);
      }
  if (again)
    for (tree p = DECL_ARGUMENTS (fn); p; p = DECL_CHAIN (p))
      {
	if (DECL_HAS_VALUE_EXPR_P (p))
	  whole_file ("a parameter of an unusual form");
	TREE_ADDRESSABLE (p) = 0;
	DECL_NOT_GIMPLE_REG_P (p) = 0;
      }
  DECL_INITIAL (fn) = NULL_TREE;
  DECL_SAVED_TREE (fn) = NULL_TREE;
  DECL_RESULT (fn) = NULL_TREE;
  DECL_STRUCT_FUNCTION (fn) = NULL;
  TREE_ASM_WRITTEN (fn) = 0;
  was_nothrow = TREE_NOTHROW (fn);
  TREE_NOTHROW (fn) = TYPE_NOTHROW_P (TREE_TYPE (fn));
  return fn;
}

static bool
is_after (tree decl, tree fn)
{
  if (TREE_CODE (decl) == TEMPLATE_DECL)
    decl = DECL_TEMPLATE_RESULT (decl);
  const location_t loc = DECL_SOURCE_LOCATION (decl);
  return loc > BUILTINS_LOCATION && (again ? linemap_location_before_p (line_table, loc, bodies_from) : !in_main_file (loc))
	 && linemap_location_before_p (line_table, DECL_SOURCE_LOCATION (fn), loc);
}

/* The headers are complete, so that a name in the new body of FN can find what is declared after FN.  */
void
resident_check_name (tree fn, tree name)
{
  /* Members and parameters hide it.  */
  if (DECL_CLASS_SCOPE_P (fn) && lookup_member (DECL_CONTEXT (fn), name, 0, false, tf_none))
    return;
  for (tree p = DECL_ARGUMENTS (fn); p; p = DECL_CHAIN (p))
    if (DECL_NAME (p) == name)
      return;
  for (tree ns = decl_namespace_context (fn); ns; ns = ns == global_namespace ? NULL_TREE : CP_DECL_CONTEXT (ns))
    if (tree found = get_namespace_binding (ns, name))
      for (lkp_iterator i (found); i; ++i)
	if (DECL_P (*i) && is_after (*i, fn) && *i != fn)
	  whole_file ("a name from after the function");
}

static tree
check_use (tree *tp, int *, void *data)
{
  tree fn = (tree) data, t = *tp;
  if (VAR_OR_FUNCTION_DECL_P (t) && t != fn && DECL_NAMESPACE_SCOPE_P (t)
      && !DECL_ARTIFICIAL (t)) /* the first use declares such a one */
    {
      if (DECL_LANG_SPECIFIC (t) && DECL_TEMPLATE_INFO (t))
	{
	  if (TREE_CODE (DECL_TI_TEMPLATE (t)) == TEMPLATE_DECL && is_after (most_general_template (t), fn))
	    whole_file ("a template from after the function");
	}
      else if (is_after (t, fn))
	{
	  if (phase[0])
	    fprintf (stderr, "after it: %s\n", IDENTIFIER_POINTER (DECL_NAME (t)));
	  whole_file ("a declaration from after the function");
	}
    }
  return NULL_TREE;
}

void
resident_check_body (tree fn)
{
  if (seen_error ())
    return;
  cp_walk_tree_without_duplicates (&DECL_SAVED_TREE (fn), check_use, fn);
  /* Callers have no exception handling for a function that does not throw.  */
  if (was_nothrow && !TREE_NOTHROW (fn) && !again)
    whole_file ("a function can throw now");
  if (!resident_bodies_mode)
    return;
  mark_used (fn);
  TREE_USED (fn) = 1;
  cgraph_node::get_create (fn)->force_output = true;
}

/* Functions that do not throw by their body: a list, after a whole file compiled.  In function mode, whether an edit
   changes that for one of them.  */
static void
check_nothrow (void)
{
  if (resident_bodies_mode)
    return;
  cgraph_node *node;
  if (!resident_function_mode)
    {
      FILE *f = fopen (nothrow_path, "w");
      if (!f)
	fatal_error (UNKNOWN_LOCATION, "cannot write %qs: %m", nothrow_path);
      FOR_EACH_FUNCTION (node)
	if (node->definition && TREE_NOTHROW (node->decl) && !TYPE_NOTHROW_P (TREE_TYPE (node->decl))
	    && in_main_file (DECL_SOURCE_LOCATION (node->decl)))
	  fprintf (f, "%s\n", IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (node->decl)));
      fclose (f);
      return;
    }
  size_t size;
  char *text = read_text (nothrow_path, &size);
  hash_set<tree> names;
  for (char *p = text, *e; (e = strchr (p, '\n')); p = e + 1)
    names.add (get_identifier_with_length (p, e - p));
  FOR_EACH_FUNCTION (node)
    if (node->definition && is_edited (node->decl) && !TREE_NOTHROW (node->decl)
	&& names.contains (DECL_ASSEMBLER_NAME (node->decl)))
      whole_file ("a function can throw now");
}

static bool
is_reached (uint64_t h)
{
  for (size_t i = h & (reached_slots - 1);; i = (i + 1) & (reached_slots - 1))
    if (uint64_t v = __atomic_load_n (&reached[i], __ATOMIC_RELAXED); v == h)
      return true;
    else if (!v)
      return false;
}

static uint64_t
hash_symbol (symtab_node *n)
{
  const char *name = IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (n->decl));
  return hash_name (name + (*name == '*')) | 1;
}

/* A virtual call reads one place of a virtual table.  Its key: the class that declares the function there first, and the
   place.  For all classes with this table and all calls through it that is the same.  0 for a class of a library, which
   can have calls that no file shows.  */
static hash_map<tree, int> *table_sizes;

static int
table_size (tree type)
{
  bool there;
  if (!table_sizes)
    table_sizes = new hash_map<tree, int>;
  int &n = table_sizes->get_or_insert (type, &there);
  if (!there)
    n = TYPE_BINFO (type) ? list_length (BINFO_VIRTUALS (TYPE_BINFO (type))) : 0;
  return n;
}

static uint64_t
slot_key (tree type, HOST_WIDE_INT place)
{
  static hash_map<tree, uint64_t> *names;
  type = TYPE_MAIN_VARIANT (type);
  while (CLASSTYPE_PRIMARY_BINFO (type))
    {
      tree base = TYPE_MAIN_VARIANT (BINFO_TYPE (CLASSTYPE_PRIMARY_BINFO (type)));
      if (place >= table_size (base))
	break;
      type = base;
    }
  if (!names)
    names = new hash_map<tree, uint64_t>;
  bool there;
  uint64_t &h = names->get_or_insert (type, &there);
  if (!there)
    h = DECL_IN_SYSTEM_HEADER (TYPE_NAME (type)) ? 0 : hash_name (mangle_type_string (type));
  return h ? (h ^ (place + 1) * 0x9fb21c651e98df25ull) * 0x9e3779b97f4a7c15ull | 1 : 0;
}

/* Slots that a pointer to a member names.  */
static vec<uint64_t> member_slots;

void
resident_member_slot (tree fn)
{
  if (resident_active || calls_path)
    member_slots.safe_push (slot_key (DECL_CONTEXT (fn), tree_to_shwi (DECL_VINDEX (fn))));
}

/* The keys for the places of TABLE that BINFO and its bases use.  Those with two keys get 0.  */
static void
table_keys (tree table, tree binfo, vec<uint64_t> &keys, vec<bool> &known)
{
  tree v;
  unsigned HOST_WIDE_INT offset;
  if (BINFO_VTABLE (binfo) && vtable_pointer_value_to_vtable (BINFO_VTABLE (binfo), &v, &offset) && v == table)
    {
      const unsigned first = offset / tree_to_uhwi (TYPE_SIZE_UNIT (TREE_TYPE (TREE_TYPE (table))));
      for (int k = 0, n = table_size (TYPE_MAIN_VARIANT (BINFO_TYPE (binfo))); k < n && first + k < keys.length (); k++)
	{
	  const uint64_t key = slot_key (BINFO_TYPE (binfo), k);
	  keys[first + k] = !known[first + k] || keys[first + k] == key ? key : 0;
	  known[first + k] = true;
	}
    }
  tree base;
  for (int i = 0; BINFO_BASE_ITERATE (binfo, i, base); i++)
    table_keys (table, base, keys, known);
}

/* The slots that the code of F calls.  */
template <typename D>
static void
called_slots (cgraph_node *f, D &&add)
{
  for (cgraph_edge *e = f->indirect_calls; e; e = e->next_callee)
    if (tree fn = e->call_stmt ? gimple_call_fn (e->call_stmt) : NULL_TREE; fn && TREE_CODE (fn) == OBJ_TYPE_REF)
      if (tree type = obj_type_ref_class (fn); type && CLASS_TYPE_P (type))
	if (uint64_t key = slot_key (type, tree_to_shwi (OBJ_TYPE_REF_TOKEN (fn))))
	  add (key);
}

static bool
write_calls (void)
{
  char name[32];
  snprintf (name, sizeof name, "/%016llx.calls", (unsigned long long) (hash_name (main_input_filename) | 1));
  if (FILE *f = fopen (concat (calls_path, name, NULL), "w"))
    {
      cgraph_node *n;
      FOR_EACH_FUNCTION (n)
	called_slots (n, [&] (uint64_t key) { fwrite (&key, 8, 1, f); });
      fwrite (member_slots.address (), 8, member_slots.length (), f);
      fclose (f);
    }
  return false;
}

/* What the file defines and what each definition uses, for the server.  */
struct table_place { uint32_t table, function; uint64_t key; };
struct slot_call { uint32_t from, unused; uint64_t key; };
struct reach_graph
{
  uint32_t defined;
  auto_vec<uint64_t> names, in_asm;
  auto_vec<uint32_t> first, uses, roots;
  auto_vec<uint8_t> kinds;
  auto_vec<table_place> tables;
  auto_vec<slot_call> calls;
  hash_map<tree, uint32_t> place;	/* of the definitions */
  auto_vec<uint64_t> left_out;		/* what was not reached */
};
static reach_graph *graph;

static uint32_t
ask_server (void)
{
  const char *path = concat (nothrow_path, ".graph", NULL);
  FILE *f = fopen (path, "w");
  if (!f)
    fatal_error (UNKNOWN_LOCATION, "cannot write %qs: %m", path);
  reach_graph &g = *graph;
  const uint32_t head[7] = { g.defined, g.names.length (), g.uses.length (), g.roots.length (), g.in_asm.length (), g.tables.length (), g.calls.length () };
  fwrite (head, sizeof head, 1, f);
  fwrite (g.names.address (), 8, g.names.length (), f);
  fwrite (g.in_asm.address (), 8, g.in_asm.length (), f);
  fwrite (g.first.address (), 4, g.first.length (), f);
  fwrite (g.uses.address (), 4, g.uses.length (), f);
  fwrite (g.roots.address (), 4, g.roots.length (), f);
  fwrite (g.kinds.address (), 1, g.kinds.length (), f);
  fwrite (g.tables.address (), sizeof (table_place), g.tables.length (), f);
  fwrite (g.calls.address (), sizeof (slot_call), g.calls.length (), f);
  fclose (f);
  char text[32];
  snprintf (text, sizeof text, "G %d", unit);
  say (text);
  const pid_t parent = getppid ();
  uint32_t answer;
  while (!(answer = __atomic_load_n (&answers[unit], __ATOMIC_ACQUIRE)))
    {
      timespec most = { 1, 0 };
      syscall (SYS_futex, &answers[unit], FUTEX_WAIT, 0, &most, NULL, 0);
      if (getppid () != parent)
	_exit (1);
    }
  return answer;
}

/* The program has code that nothing in it can reach, from its start on.  That is known when all files are parsed: this one
   says what each of its symbols uses, and waits for the names that count.  What is left out here becomes a declaration.  */
static void
ask_what_is_reached (void)
{
  hash_map<symtab_node *, uint32_t> place;
  auto_vec<symtab_node *> nodes;
  graph = new reach_graph;
  auto &[defined, names, in_asm, first, uses, roots, kinds, tables, calls, definitions, left_out] = *graph;
  auto_vec<unsigned> places; /* of the functions in the initializers of the tables */
  auto number = [&] (symtab_node *n) {
    bool there;
    uint32_t &k = place.get_or_insert (n, &there);
    if (!there)
      k = nodes.length (), nodes.safe_push (n);
    return k;
  };
  symtab_node *n;
  FOR_EACH_SYMBOL (n)
    if (n->definition)
      number (n);
  defined = nodes.length ();
  for (unsigned k = 0; k < defined; k++)
    {
      n = nodes[k];
      definitions.put (n->decl, k);
      first.safe_push (uses.length ());
      if (cgraph_node *f = dyn_cast<cgraph_node *> (n))
	for (cgraph_edge *e = f->callees; e; e = e->next_callee)
	  uses.safe_push (number (e->callee));
      /* A virtual table needs a function if there is a call of its place.  */
      hash_set<symtab_node *> by_call;
      if (VAR_P (n->decl) && DECL_VIRTUAL_P (n->decl) && DECL_INITIAL (n->decl)
	  && TREE_CODE (DECL_INITIAL (n->decl)) == CONSTRUCTOR && CLASS_TYPE_P (DECL_CONTEXT (n->decl)))
	{
	  tree table = DECL_INITIAL (n->decl), value;
	  auto_vec<uint64_t> keys;
	  auto_vec<bool> known;
	  keys.safe_grow_cleared (CONSTRUCTOR_NELTS (table)), known.safe_grow_cleared (CONSTRUCTOR_NELTS (table));
	  table_keys (n->decl, TYPE_BINFO (DECL_CONTEXT (n->decl)), keys, known);
	  unsigned at;
	  auto_vec<symtab_node *> always;
	  FOR_EACH_CONSTRUCTOR_VALUE (CONSTRUCTOR_ELTS (table), at, value)
	    {
	      STRIP_NOPS (value);
	      if (TREE_CODE (value) != ADDR_EXPR || TREE_CODE (TREE_OPERAND (value, 0)) != FUNCTION_DECL)
		continue;
	      symtab_node *f = symtab_node::get (TREE_OPERAND (value, 0));
	      if (!f)
		continue;
	      if (!keys[at])
		{
		  always.safe_push (f);
		  continue;
		}
	      by_call.add (f);
	      tables.safe_push ({ k, number (f), keys[at] }), places.safe_push (at);
	    }
	  for (symtab_node *f : always)
	    by_call.remove (f);
	}
      if (cgraph_node *f = dyn_cast<cgraph_node *> (n))
	called_slots (f, [&] (uint64_t key) { calls.safe_push ({ k, 0, key }); });
      ipa_ref *ref = NULL;
      for (unsigned i = 0; n->iterate_reference (i, ref); i++)
	if (!by_call.contains (ref->referred))
	  uses.safe_push (number (ref->referred));
      if (n->same_comdat_group)
	uses.safe_push (number (n->same_comdat_group));
      if (n->force_output || n->ref_by_asm || n->no_reorder || DECL_PRESERVE_P (n->decl) || n->in_init_priority_hash
	  || (TREE_CODE (n->decl) == FUNCTION_DECL && (DECL_STATIC_CONSTRUCTOR (n->decl) || DECL_STATIC_DESTRUCTOR (n->decl)))
	  || (n->get_section () && !n->implicit_section))
	roots.safe_push (k);
    }
  first.safe_push (uses.length ());
  for (unsigned k = 0; k < nodes.length (); k++)
    names.safe_push (TREE_PUBLIC (nodes[k]->decl) ? hash_symbol (nodes[k]) : 0);
  /* What the text of an asm outside of functions names.  It needs no place in this file.  */
  for (asm_node *a = symtab->first_asm_symbol (); a; a = safe_as_a<asm_node *> (a->next))
    if (tree s = TREE_CODE (a->asm_str) == ASM_EXPR ? ASM_STRING (a->asm_str) : a->asm_str; TREE_CODE (s) == STRING_CST)
      for (const char *p = TREE_STRING_POINTER (s), *end = p + TREE_STRING_LENGTH (s); p < end; p++)
	if (ISALPHA (*p) || *p == '_')
	  {
	    const char *e = p;
	    while (e < end && (ISALNUM (*e) || *e == '_'))
	      e++;
	    char *word = xstrndup (p, e - p);
	    in_asm.safe_push (hash_name (word) | 1);
	    free (word);
	    p = e;
	  }
  /* The definitions that other files can use come with a mark.  */
  for (unsigned k = 0; k < defined; k++)
    kinds.safe_push (!TREE_PUBLIC (nodes[k]->decl) || DECL_EXTERNAL (nodes[k]->decl) ? 0
		     : !DECL_COMDAT (nodes[k]->decl) ? 1 : nodes[k]->forced_by_abi ? 3 : 2);
  for (uint64_t key : member_slots)
    calls.safe_push ({ ~0u, 0, key });
  const uint32_t answer = ask_server ();
  if (answer == 3) /* too many wait */
    _exit (78);
  if (answer != 1 && answer != 4) /* all of it */
    return;
  /* What no call reads goes from the virtual tables.  With 4, a library can have such calls.  */
  hash_set<varpool_node *> changed;
  for (unsigned i = 0; answer == 1 && i < tables.length (); i++)
    if (!is_reached (tables[i].key))
      {
	varpool_node *v = as_a<varpool_node *> (nodes[tables[i].table]);
	tree &value = CONSTRUCTOR_ELT (DECL_INITIAL (v->decl), places[i])->value;
	value = fold_convert (TREE_TYPE (value), build1 (ADDR_EXPR, build_pointer_type (TREE_TYPE (abort_fndecl)), abort_fndecl));
	TREE_ADDRESSABLE (abort_fndecl) = 1;
	TREE_CONSTANT (value) = 1;
	changed.add (v);
	left_out.safe_push (tables[i].key);
      }
  for (varpool_node *v : changed)
    {
      v->remove_all_references ();
      record_references_in_initializer (v->decl, false);
    }
  auto_vec<symtab_node *> gone;
  for (unsigned k = 0; k < defined; k++)
    if (kinds[k] && !is_reached (names[k]))
      {
	gone.safe_push (nodes[k]), left_out.safe_push (names[k]);
	if (cgraph_node *f = dyn_cast<cgraph_node *> (nodes[k]); stay_place >= 0 && f && !f->alias && !f->thunk
	    && DECL_STRUCT_FUNCTION (f->decl) && in_main_file (DECL_SOURCE_LOCATION (f->decl)))
	  {
	    left_functions.safe_push ({ f->decl, DECL_STRUCT_FUNCTION (f->decl)->function_end_locus });
	    *resident_kept_trees () = tree_cons (f->decl, DECL_ARGUMENTS (f->decl), *resident_kept_trees ());
	  }
      }
  if (gone.length ())
    leave_to_others (gone, true);
  for (symtab_node *n : gone)
    {
      n->force_output = n->forced_by_abi = n->externally_visible = false;
      if (varpool_node *v = dyn_cast<varpool_node *> (n))
	{
	  v->remove_all_references ();
	  v->definition = v->analyzed = false;
	}
    }
  symtab->remove_unreachable_nodes (NULL);
  unreached = gone.length ();
}

/* Gives F the level LEVEL, as its attribute "optimize" would.  */
static void
use_level (tree f, const char *level)
{
  static tree options, target;
  if (!options)
    {
      cl_optimization now;
      cl_optimization_save (&now, &global_options, &global_options_set);
      tree target_now = build_target_option_node (&global_options, &global_options_set);
      parse_optimize_options (tree_cons (NULL_TREE, build_string (strlen (level), level), NULL_TREE), true);
      options = build_optimization_node (&global_options, &global_options_set);
      target = build_target_option_node (&global_options, &global_options_set);
      if (target == target_now)
	target = NULL_TREE;
      cl_optimization_restore (&global_options, &global_options_set, &now);
      cl_target_option_restore (&global_options, &global_options_set, TREE_TARGET_OPTION (target_now));
    }
  DECL_FUNCTION_SPECIFIC_OPTIMIZATION (f) = options;
  if (target)
    DECL_FUNCTION_SPECIFIC_TARGET (f) = target;
}

/* The functions that make and end the global objects of the file run once and have no code of the user.  With -O2 and -O3 a
   copy of each constructor and destructor would go into them, for each object.  Here they call them, unless a copy is
   smaller than the call.  */
static void
lower_run_once (void)
{
  static const char *const level = getenv ("GCCPLUS_ONCE_LEVEL") ? getenv ("GCCPLUS_ONCE_LEVEL") : "1";
  if (optimize < 2 || !*level)
    return;
  hash_set<cgraph_node *> once;
  auto_vec<cgraph_node *> all;
  cgraph_node *n;
  FOR_EACH_DEFINED_FUNCTION (n)
    if (tree d = n->decl; DECL_ARTIFICIAL (d) && !n->alias && !n->thunk && !DECL_FUNCTION_SPECIFIC_OPTIMIZATION (d)
	&& (DECL_STATIC_CONSTRUCTOR (d) || DECL_STATIC_DESTRUCTOR (d)
	    || (DECL_NAME (d) && startswith (IDENTIFIER_POINTER (DECL_NAME (d)), "__tcf_"))))
      once.add (n), all.safe_push (n);
  for (unsigned i = 0, first = all.length (); i < first; i++)
    for (cgraph_edge *e = all[i]->callees; e; e = e->next_callee)
      if (cgraph_node *f = e->callee; f->definition && !TREE_PUBLIC (f->decl) && !f->address_taken && DECL_NAME (f->decl)
	  && startswith (IDENTIFIER_POINTER (DECL_NAME (f->decl)), "__static_initialization_and_destruction"))
	{
	  bool only = true;
	  for (cgraph_edge *c = f->callers; c; c = c->next_caller)
	    only = only && once.contains (c->caller);
	  if (only && !once.add (f))
	    all.safe_push (f);
	}
  for (cgraph_node *f : all)
    use_level (f->decl, level);
}

/* An edit of a file often comes after another edit of the same file, and most of the work is as before.  So a copy of the
   compiler stays when the early passes have changed each function, before the first pass that looks at all of them.  For
   the next edit, a fork of it gives the edited functions their new bodies and goes on from there.  What the early passes
   have used of the old body must be the same: no copy of it is in a caller, and callers know the same about it.  All else
   that is not simple is for a compiler that starts from the headers.  */
static hash_set<tree> *copied;		/* functions with copies in others */
static hash_map<tree, int> *declared;	/* what the declarations say, before the passes add to it */

static void
note_copy (tree fn)
{
  copied->add (DECL_ORIGIN (fn));
}

static int
flags_of (tree fn)
{
  return TREE_READONLY (fn) | DECL_PURE_P (fn) << 1 | DECL_LOOPING_CONST_OR_PURE_P (fn) << 2 | TREE_THIS_VOLATILE (fn) << 3
	 | TREE_NOTHROW (fn) << 4 | DECL_IS_MALLOC (fn) << 5;
}

/* What callers of N can know about it.  */
static char *
known_of (cgraph_node *n)
{
  char *text;
  size_t size;
  FILE *f = open_memstream (&text, &size);
  fprintf (f, "%x %p\n", flags_of (n->decl), (void *) DECL_ATTRIBUTES (n->decl));
  if (modref_summary *s = get_modref_function_summary (n))
    s->dump (f);
  if (value_range r; ipa_return_value_range (r, n->decl))
    r.dump (f);
  fclose (f);
  return text;
}

static void
show_calls (int)
{
#if __has_include (<execinfo.h>)
  void *all[64];
  backtrace_symbols_fd (all, backtrace (all, 64), 2);
#endif
  _exit (77);
}

static void
go_on (char **field, hash_set<symtab_node *> &there)
{
  again = resident_goes_on = true;
  signal (SIGSEGV, show_calls), signal (SIGABRT, show_calls);
  phase[0] = getenv ("GCCPLUS_TIMES") ? processor_time () : 0;
  int log = open (field[4], O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0644);
  dup2 (log, 1), dup2 (log, 2);
  stamp ("start");
  object_path = xstrdup (field[3]), notes_path = xstrdup (field[5]);
  unit_known = false;
  /* The start of the code is still in the buffer of the file.  */
  const int out = start_assembler (xstrdup (object_path));
  if (dup3 (out, fileno (asm_out_file), O_CLOEXEC) < 0)
    whole_file ("no pipe");
  close (out);
  global_dc->get_file_cache ().forcibly_evict_file (main_input_filename);

  const unsigned first = patched.length ();
  gcc_assert (first == next_body);
  const char *bodies = concat (object_path, ".cc", NULL);
  resident_read_bodies (field[6], bodies);
  auto_vec<cgraph_node *> fresh;
  auto_vec<char *> known;
  auto_vec<tree> left; /* the program still does not reach these */
  for (unsigned i = first; i < patched.length (); i++)
    {
      cgraph_node *n = cgraph_node::get (patched[i]);
      if (!n || !n->definition)
	{
	  left.safe_push (patched[i]);
	  DECL_EXTERNAL (patched[i]) = 0;
	  DECL_ARGUMENTS (patched[i]) = TREE_VALUE (purpose_member (patched[i], *resident_kept_trees ()));
	  continue;
	}
      if (copied->contains (n->decl))
	whole_file ("a function with copies in others");
      if (!graph->place.get (n->decl))
	whole_file ("a function that was not there");
      fresh.safe_push (n);
      known.safe_push (n->callers || n->address_taken || n->has_aliases_p () ? known_of (n) : NULL);
      const int flags = *declared->get (n->decl);
      TREE_READONLY (n->decl) = flags & 1, DECL_PURE_P (n->decl) = flags >> 1 & 1;
      DECL_LOOPING_CONST_OR_PURE_P (n->decl) = flags >> 2 & 1, TREE_THIS_VOLATILE (n->decl) = flags >> 3 & 1;
      DECL_IS_MALLOC (n->decl) = flags >> 5 & 1;
    }
  const unsigned edits = fresh.length (), slots = member_slots.length ();
  const void *last = resident_last_template ();
  const tree objects = static_aggregates, thread_objects = tls_aggregates;
  if (!cpp_push_include (parse_in, bodies))
    whole_file ("cannot read the new bodies");
  resident_parse_bodies ();
  unlink (bodies);
  if (seen_error ())
    whole_file ("an error");
  if (last != resident_last_template ())
    {
      if (phase[0])
	fprintf (stderr, "new template: %s\n", resident_last_template_name ());
      whole_file ("a new template");
    }
  if (objects != static_aggregates || thread_objects != tls_aggregates)
    whole_file ("a new global object");
  stamp ("parsed");
  for (tree fn : left)
    {
      cgraph_node::get (fn)->remove ();
      make_external (fn);
    }
  if (!fresh.length ())
    return;

  /* The new bodies use what the file has, what other files have for sure, and what is new inside of them.  */
  hash_set<symtab_node *> seen;
  auto_vec<symtab_node *> used;
  auto use = [&] (symtab_node *n) {
    if (seen.add (n))
      return;
    used.safe_push (n);
    if (there.contains (n))
      return;
    const tree d = n->decl;
    if (n->definition && decl_function_context (d) && !n->alias && !DECL_COMDAT (d))
      {
	if (varpool_node *v = dyn_cast<varpool_node *> (n))
	  {
	    if (!v->num_references ())
	      record_references_in_initializer (d, false);
	    return;
	  }
	if (cgraph_node *f = dyn_cast<cgraph_node *> (n); !f->thunk && !f->analyzed)
	  {
	    fresh.safe_push (f);
	    return;
	  }
      }
    if (n->definition && VAR_P (d) && DECL_IN_CONSTANT_POOL (d))
      return;
    if (!n->definition && DECL_EXTERNAL (d) && TREE_PUBLIC (d) && !DECL_COMDAT (d)
	&& (TREE_CODE (d) == FUNCTION_DECL
	    ? fndecl_built_in_p (d) || (!DECL_DECLARED_INLINE_P (d) && !DECL_ARTIFICIAL (d) && !(DECL_LANG_SPECIFIC (d) && DECL_TEMPLATE_INFO (d)))
	    : !DECL_ARTIFICIAL (d) && !(DECL_LANG_SPECIFIC (d) && DECL_TEMPLATE_INFO (d))))
      return;
    if (phase[0])
      fprintf (stderr, "new here: %s\n", n->dump_name ());
    whole_file ("a function or variable that was not there");
  };
  auto references = [&] (symtab_node *n) {
    ipa_ref *ref = NULL;
    for (unsigned i = 0; n->iterate_reference (i, ref); i++)
      use (ref->referred);
  };
  for (unsigned i = 0; i < fresh.length (); i++)
    {
      fresh[i]->analyze ();
      for (cgraph_edge *e = fresh[i]->callees; e; e = e->next_callee)
	use (e->callee);
      references (fresh[i]);
    }
  for (unsigned i = 0; i < used.length (); i++)
    if (!there.contains (used[i]) && is_a<varpool_node *> (used[i]))
      references (used[i]);
  if (fresh.length () > edits)
    for (cgraph_node *f : fresh)
      for (cgraph_edge *e = f->callees; e; e = e->next_callee)
	use (e->callee);
  nested_function_info::release ();

  /* For the server, the edited functions use this and also what the old bodies used.  */
  hash_map<int_hash<uint64_t, 0, 1>, uint32_t> place;
  for (unsigned k = 0; k < graph->names.length (); k++)
    if (graph->names[k])
      place.put (graph->names[k], k);
  auto_vec<uint32_t> more;
  for (symtab_node *n : used)
    if (uint32_t *k = graph->place.get (n->decl))
      more.safe_push (*k);
    else if (TREE_PUBLIC (n->decl))
      {
	bool old;
	uint32_t &k2 = place.get_or_insert (hash_symbol (n), &old);
	if (!old)
	  k2 = graph->names.length (), graph->names.safe_push (hash_symbol (n));
	more.safe_push (k2);
      }
  const uint32_t user = *graph->place.get (fresh[0]->decl);
  auto_vec<uint32_t> uses;
  for (unsigned k = 0; k < graph->defined; k++)
    {
      const unsigned from = uses.length ();
      for (unsigned i = graph->first[k]; i < graph->first[k + 1]; i++)
	uses.safe_push (graph->uses[i]);
      if (k == user)
	{
	  uses.safe_splice (more);
	  for (unsigned i = 0; i < edits; i++)
	    uses.safe_push (*graph->place.get (fresh[i]->decl));
	}
      graph->first[k] = from;
    }
  graph->first[graph->defined] = uses.length ();
  graph->uses.release ();
  graph->uses.safe_splice (uses);
  auto_vec<slot_call> calls;
  for (cgraph_node *f : fresh)
    called_slots (f, [&] (uint64_t key) { calls.safe_push ({ user, 0, key }); });
  unsigned at = 0;
  while (at < graph->calls.length () && graph->calls[at].from <= user)
    at++;
  auto_vec<slot_call> all;
  for (unsigned i = 0; i < at; i++)
    all.safe_push (graph->calls[i]);
  all.safe_splice (calls);
  for (unsigned i = at; i < graph->calls.length (); i++)
    all.safe_push (graph->calls[i]);
  for (unsigned i = slots; i < member_slots.length (); i++)
    all.safe_push ({ ~0u, 0, member_slots[i] });
  graph->calls.release ();
  graph->calls.safe_splice (all);
  if (const uint32_t answer = ask_server (); answer != 1 && answer != 4)
    whole_file ("no place for what is reached");
  for (uint64_t h : graph->left_out)
    if (is_reached (h))
      whole_file ("something is used now that this file left out");
  if (phase[0])
    phase[1] = phase[2] = processor_time ();
  stamp ("analysis");

  /* The early passes.  The first ones look at how large the functions are that are called.  */
  for (cgraph_node *f : fresh)
    for (cgraph_edge *e = f->callees; e; e = e->next_callee)
      if (cgraph_node *c = e->callee->ultimate_alias_target (); c->definition && c->analyzed && !c->thunk && there.contains (c)
	  && gimple_has_body_p (c->decl) && !(ipa_fn_summaries && ipa_fn_summaries->get (c)))
	{
	  push_cfun (DECL_STRUCT_FUNCTION (c->decl));
	  tree before = current_function_decl;
	  current_function_decl = c->decl;
	  compute_fn_summary (c, true);
	  current_function_decl = before;
	  pop_cfun ();
	}
  gimple_register_cfg_hooks ();
  for (unsigned i = fresh.length (); i-- > 0;)
    {
      push_cfun (DECL_STRUCT_FUNCTION (fresh[i]->decl));
      g->get_passes ()->execute_early_local_passes ();
      free_dominance_info (CDI_POST_DOMINATORS);
      free_dominance_info (CDI_DOMINATORS);
      pop_cfun ();
    }
  current_function_decl = NULL_TREE;
  ipa_free_fn_summary ();
  ipa_free_size_summary ();
  for (unsigned i = 0; i < edits; i++)
    if (char *now = known[i] ? known_of (fresh[i]) : NULL; now && strcmp (known[i], now))
      {
	if (phase[0])
	  fprintf (stderr, "before: %s\nnow: %s\n", known[i], now);
	whole_file ("a function that its callers know something else about");
      }
  stamp ("early passes");
}

static void
early_passes_done (void)
{
  stamp ("early passes");
  symtab_inlined_hook = NULL;
  symtab_keep_all = false; /* what was only copied into others goes next */
  if (stay_place < 0 || seen_error () || warningcount || werrorcount)
    return;
  const pid_t p = fork ();
  if (p)
    {
      stamp (p > 0 ? "a compiler stays" : "no compiler stays");
      return;
    }
  /* This one stays.  */
  layer = most_layers + stay_place;
  const int null = open ("/dev/null", O_RDWR | O_CLOEXEC);
  dup2 (null, 1), dup2 (null, 2), dup3 (null, fileno (asm_out_file), O_CLOEXEC);
  assembler = 0;
  prctl (PR_SET_CHILD_SUBREAPER, 1);
  hash_set<symtab_node *> there;
  symtab_node *n;
  FOR_EACH_SYMBOL (n)
    there.add (n);
  char text[64];
  snprintf (text, sizeof text, "R 0 %d", (int) getpid ());
  say (text);
  go_on (serve (), there);
}

static bool
before_optimizations (void)
{
  if (answers && unit >= 0 && (size_t) unit < answer_slots && !seen_error ())
    {
      /* The first pass would set this.  What is removed here depends on it.  */
      symtab_node *n;
      FOR_EACH_SYMBOL (n)
	if (n->definition && TREE_PUBLIC (n->decl) && !DECL_EXTERNAL (n->decl))
	  n->externally_visible = true;
      bitmap_obstack_initialize (NULL);
      ask_what_is_reached ();
      if (large_early)
	share_rest (true);
      /* One call leaves symbols that only the removed ones used.  The keys of functions depend on which symbols are there, so
	 this must not depend on what other files have taken over.  */
      for (int i = 0; i < 8 && symtab->remove_unreachable_nodes (NULL); i++)
	;
      bitmap_obstack_release (NULL);
    }
  if (unit >= 0 && !seen_error ())
    lower_run_once ();
  if (as_before ())
    return true;
  if (stay_place >= 0 && graph)
    {
      copied = new hash_set<tree>;
      symtab_inlined_hook = note_copy;
      symtab_keep_all = true;
      declared = new hash_map<tree, int>;
      cgraph_node *n;
      FOR_EACH_DEFINED_FUNCTION (n)
	declared->put (n->decl, flags_of (n->decl));
    }
  else
    stay_place = -1;
  return false;
}

/* Returns the end of the pipe that the code goes to.  */
static int
start_assembler (char *object)
{
  int ends[2];
  if (pipe2 (ends, O_CLOEXEC))
    fatal_error (UNKNOWN_LOCATION, "cannot create a pipe: %m");
  fcntl (ends[1], F_SETPIPE_SZ, 1 << 20);
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init (&actions);
  posix_spawn_file_actions_adddup2 (&actions, ends[0], 0);
  /* The command of g++, one word in each line.  */
  const char *as = getenv ("GCCPLUS_AS");
  char *words = xstrdup (as ? as : "as\n");
  auto_vec<char *> args;
  for (char *w = strtok (words, "\n"); w; w = strtok (NULL, "\n"))
    args.safe_push (w);
  args.safe_push (xstrdup ("-o"));
  args.safe_push (object);
  args.safe_push (NULL);
  if (int e = posix_spawnp (&assembler, args[0], &actions, NULL, args.address (), environ))
    fatal_error (UNKNOWN_LOCATION, "cannot start %qs: %s", args[0], xstrerror (e));
  close (ends[0]);
  return ends[1];
}

/* The file of this compiler becomes the main file.  The assembler reads its code from a pipe.  */
static void
start_compiler (char **field)
{
  types_stay = true;
  unit = atoi (field[1]);
  if (field[9] && *field[9] && optimize && debug_info_level == DINFO_LEVEL_NONE && answers)
    stay_place = atoi (field[9]), symtab_keep_arguments = true;
  resident_function_mode = field[0][0] == 'F';
  resident_bodies_mode = field[0][0] == 'B';
  keep_mode = field[0][0] == 'K' || resident_function_mode || resident_bodies_mode;
  nothrow_path = concat (field[4], ".nothrow", NULL);
  read_small ();
  waiting = false;
  if (getenv ("GCCPLUS_TIMES"))
    phase[0] = processor_time ();
  char *path = xstrdup (field[2]), *object = xstrdup (field[3]);
  notes_path = xstrdup (field[5]);
  notes_length = 0;
  int log = open (field[4], O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0644);
  dup2 (log, 1), dup2 (log, 2);
  const int to_assembler = start_assembler (object);
  main_input_filename = path;
  stamp ("start");
  if (resident_function_mode)
    {
      for (const char *p = field[6]; *p && edit_count < 16; edit_count++)
	{
	  auto &e = edits[edit_count];
	  int n = 0;
	  if (sscanf (p, "%d:%d-%d:%d;%n", &e.line[0], &e.column[0], &e.line[1], &e.column[1], &n) != 4 || !n)
	    whole_file ("a bad request");
	  p += n;
	}
      read_old_names (field[7]);
    }
  if (resident_bodies_mode)
    resident_read_bodies (field[6], path);
  asm_out_file = fdopen (to_assembler, "w");
  setvbuf (asm_out_file, NULL, _IOFBF, 1 << 18);
  targetm.asm_out.file_start ();
  if (claims)
    symtab_elsewhere_hook = emitted_elsewhere;
  symtab_optimized_hook = whole_file_optimized;
  symtab_unit_hook = optimize ? before_optimizations : NULL;
  symtab_early_hook = early_passes_done;
  object_path = xstrdup (field[3]);
  symtab_prepare_hook = resident_prepare_symbols;
  if (!resident_bodies_mode && field[8] && *field[8])
    {
      char *bodies = concat (object, ".cc", NULL);
      resident_read_bodies (field[8], bodies);
      source_after_bodies = path;
      path = bodies;
    }
  if (!cpp_push_include (parse_in, path))
    fatal_error (UNKNOWN_LOCATION, "cannot read %qs", path);
}

/* Forks a process for each request until this one is stopped.  Returns the fields of the request in the new process.  */
static char **
serve (void)
{
  static char text[4200 * 4];
  if (__gcov_dump && __gcov_reset) /* a layer ends by a signal, and its forks start from zero */
    __gcov_dump (), __gcov_reset ();

  sigset_t child, before;
  sigemptyset (&child);
  sigaddset (&child, SIGCHLD);
  sigprocmask (SIG_BLOCK, &child, &before);
  int ended = signalfd (-1, &child, SFD_CLOEXEC | SFD_NONBLOCK);
  const int max = 1024;
  static struct { pid_t pid; int unit; } running[max];
  int count = 0;
  for (;;)
    {
      pollfd both[2] = { { first_fd + layer, POLLIN, 0 }, { ended, POLLIN, 0 } };
      if (poll (both, 2, -1) < 0)
	continue;
      if (both[1].revents)
	{
	  signalfd_siginfo info;
	  while (read (ended, &info, sizeof info) > 0)
	    ;
	  int status;
	  rusage use;
	  for (pid_t p; (p = wait4 (-1, &status, WNOHANG, &use)) > 0;)
	    {
	    bool compiler = false;
	    for (int i = 0; i < count; i++)
	      if (running[i].pid == p)
		{
		  snprintf (text, sizeof text, "D %d %d %ld %ld %ld", running[i].unit, status,
			    use.ru_utime.tv_sec * 1000000 + use.ru_utime.tv_usec,
			    use.ru_stime.tv_sec * 1000000 + use.ru_stime.tv_usec, use.ru_minflt);
		  running[i] = running[--count];
		  say (text);
		  compiler = true;
		  break;
		}
	    if (!compiler && !(WIFSIGNALED (status) && WTERMSIG (status) == SIGUSR1)) /* that is end_trial */
	      {
		snprintf (text, sizeof text, "X %d", (int) p);
		say (text);
	      }
	    }
	}
      if (!both[0].revents)
	continue;
      ssize_t n = recv (first_fd + layer, text, sizeof text - 1, 0);
      if (n <= 0)
	_exit (0);
      text[n] = 0;
      static char *field[10];
      memset (field, 0, sizeof field);
      int fields = 0;
      for (char *p = text; p < text + n && fields < 10; p += strlen (p) + 1)
	field[fields++] = p;
      if (field[0][0] == 'Z')
	{
	  for (int i = 0; i < count; i++)
	    kill (running[i].pid, SIGKILL);
	  continue;
	}
      const bool next = field[0][0] == 'L';
      pid_t p = fork ();
      if (p == 0)
	{
	  close (ended);
	  start_process ();
	  sigprocmask (SIG_SETMASK, &before, NULL);
	  prctl (PR_SET_PDEATHSIG, SIGKILL);
	  return field;
	}
      if (!next && count < max)
	{
	  running[count].pid = p;
	  running[count++].unit = atoi (field[1]);
	}
    }
}

bool
resident_step (void)
{
  if (cpp_split_now)
    {
      resident_wait ();
      return true;
    }
  if (split_fd >= 0)
    {
      split_say ("N"); /* there was no place to split */
      _exit (0);
    }
  if (resident_at_step && source_after_bodies)
    {
      resident_at_step = false;
      const char *path = source_after_bodies;
      source_after_bodies = NULL;
      if (!cpp_push_include (parse_in, path))
	fatal_error (UNKNOWN_LOCATION, "cannot read %qs", path);
      return true;
    }
  if (resident_at_step && at_header)
    {
      resident_at_step = at_header = false;
      try_header ();
      return true;
    }
  if (!waiting || !resident_at_step)
    {
      if (phase[0])
	phase[1] = processor_time ();
      stamp ("parsed");
      if (resident_bodies_mode && optimize) /* each file that has these functions compiles with them */
	{
	  fflush (NULL);
	  _exit (seen_error () ? 1 : 0);
	}
      if (resident_function_mode && !seen_error ())
	for (int i = 0; i < edit_count; i++)
	  if (!edits[i].found)
	    whole_file ("an edit outside of plain functions");
      return false;
    }
  resident_at_step = false;
  check_trial ();
  end_trial ();
  /* Templates that the headers use, so that no compiler has to do it.  */
  if (!seen_error ())
    {
      instantiate_pending_templates (0);
      resident_prepare_functions ();
    }
  fflush (NULL);
  write_notes ();
  char text[4200 * 4];
  snprintf (text, sizeof text, "R %d %d%s", errorcount + sorrycount, (int) getpid (), failed_headers ? failed_headers : "");
  prctl (PR_SET_CHILD_SUBREAPER, 1);
  say (text);

  char **field = serve ();
  if (field[0][0] != 'L')
    {
      start_compiler (field);
      return true;
    }
  layer++;
  header_number = 0;
  failed_headers = NULL;
  say_loader ();
  notes_path = xstrdup (field[2]);
  notes_length = 0;
  if (!cpp_push_include (parse_in, xstrdup (field[1])))
    _exit (1);
  return true;
}

void
resident_filter_init (tree *list)
{
  if (resident_bodies_mode)
    while (*list)
      if (touches_main (TREE_VALUE (*list)))
	list = &TREE_CHAIN (*list);
      else
	{
	  if (!dropped)
	    dropped = new hash_set<tree>;
	  dropped->add (TREE_VALUE (*list));
	  *list = TREE_CHAIN (*list);
	}
  if (resident_function_mode)
    while (*list)
      if (tree decl = TREE_VALUE (*list); VAR_P (decl)
	  && old_has (IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (decl))) && !touches_main (decl))
	*list = TREE_CHAIN (*list);
      else
	list = &TREE_CHAIN (*list);
}

/* What the old object defines becomes external.  Functions of several files wait for emitted_elsewhere.  */
void
resident_prepare_symbols (void)
{
  stamp ("analysis");
  /* The analysis would claim functions that this process does not write.  */
  if (unit >= 0 && seen_error ())
    {
      whole_file ("an error");
    }
  if (unit >= 0 && !seen_error ())
    check_nothrow ();
  if (!resident_function_mode || seen_error ())
    return;
  symtab_node *node;
  FOR_EACH_SYMBOL (node)
    {
      tree decl = node->decl;
      if (!VAR_OR_FUNCTION_DECL_P (decl) || DECL_COMDAT (decl) || (VAR_P (decl) && DECL_HARD_REGISTER (decl))
	  || (TREE_PUBLIC (decl) && DECL_EXTERNAL (decl)) || (!node->definition && TREE_PUBLIC (decl)))
	continue;
      const char *name = IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (decl));
      if (is_edited (decl))
	{
	  if (!node->definition)
	    continue;
	  if (!old_has (name))
	    whole_file ("a new function");
	  fprintf (stderr, "gccplus: new code: %s\n", name);
	  rename_symbol (decl, true);
	}
      else if (cgraph_node *f = dyn_cast<cgraph_node *> (node); f && f->thunk)
	{
	  if (f->definition && TREE_PUBLIC (decl) && old_has (name))
	    rename_symbol (decl, true);
	}
      else if (old_has (name) && !touches_main (decl))
	{
	  node->force_output = false;
	  DECL_EXTERNAL (decl) = 1;
	  if (TREE_CODE (decl) == FUNCTION_DECL)
	    DECL_NOT_REALLY_EXTERN (decl) = 0;
	  if (!TREE_PUBLIC (decl))
	    rename_symbol (decl, false);
	}
    }
}

void
resident_finish (void)
{
  if (unit < 0)
    return;
  stamp ("code written");
  write_notes ();
  resident_reuse_finish ();
  write_small ();
  if (!resident_bodies_mode)
    {
      /* The copies of these are in the object, so that an edit of one compiles this file again.  After an edit of the
	 source, code from before it stays in use too.  */
      const char *path = concat (nothrow_path, ".inlined", NULL);
      FILE *f = fopen (path, keep_mode ? "a" : "w");
      if (!f)
	fatal_error (UNKNOWN_LOCATION, "cannot write %qs: %m", path);
      if (inlined)
	for (tree name : *inlined)
	  fprintf (f, "%s\n", IDENTIFIER_POINTER (name));
      fclose (f);
    }
  if (phase[0])
    {
      int functions = 0;
      cgraph_node *node;
      FOR_EACH_FUNCTION (node)
	functions += TREE_ASM_WRITTEN (node->decl) && !DECL_EXTERNAL (node->decl);
      fprintf (stderr, "times: parse %.0f, templates and analysis %.0f, code %.0f ms; %d functions written, %d shared kept, %d left to others, %d not instantiated\n",
	       phase[1] - phase[0], phase[2] - phase[1], processor_time () - phase[2], functions, kept, given, skipped);
      if (optimize)
	fprintf (stderr, "optimize: before inlining %.0f, after it %.0f ms; %d left to others after inlining, %d that the program does not reach\n",
		 phase[3] - phase[2], processor_time () - phase[3], given_late, unreached);
    }
  int status = 0;
  if (assembler && (waitpid (assembler, &status, 0) < 0 || status) && !seen_error ())
    error ("the assembler failed");
  if (optimize)
    finish_unit ();
  stamp ("assembled");
}
