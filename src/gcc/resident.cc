/* A cc1plus that stays in memory with parsed headers and forks for each file.

   The main file is a list of "#pragma GCC gccplus_step" lines.  Each one ends a layer: the parser handles all tokens so
   far, and the process waits for requests on the socket of its layer:

     L path notes              fork the next layer, which reads the header list in path
     C number path object log notes    fork a compiler for one file
     F ... edits names          the same for the functions that changed only, see resident.h
     Z                          stop all compilers
     K ...                      the same after an edit, see keep_mode

   Fields end with a null byte.  Answers: "R errors pid" from a new layer, "D number status user kernel faults" after a compiler,
   "X pid" when the next layer ended.  */
#include "config.h"
#include "system.h"
#include "coretypes.h"
#include "tm.h"
#include "cp-tree.h"
#include "c-family/c-common.h"
#include "c-family/c-pragma.h"
#include "cgraph.h"
#include "toplev.h"
#include "output.h"
#include "target.h"
#include "diagnostic.h"
#include "stringpool.h"
#include "attribs.h"
#include "cpplib.h"
#include "resident.h"
#include <poll.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/signalfd.h>
#include <sys/socket.h>

extern char **environ;
/* There only in a build that records a profile.  */
extern "C" void __gcov_dump (void) __attribute__ ((weak));
extern "C" void __gcov_reset (void) __attribute__ ((weak));
extern void (*cpp_included_hook) (const char *from, const char *to);
extern bool (*symtab_elsewhere_hook) (symtab_node *);
extern void (*symtab_prepare_hook) (void);
extern void (*compiled_hook) (void);
extern tree cdtor_comdat_group (tree, tree);
extern void resident_prepare_functions (void);

bool resident_at_step = false;
static bool waiting = false;	/* steps count, as this is no compiler */
static int layer = 0;
static int unit = -1;		/* the file that this compiler has */
static int first_fd = -1;	/* the socket of layer 0, the next ones follow */
static const char *notes_path;
static char *notes;
static size_t notes_length, notes_room;
static pid_t assembler = 0;

/* One word for each shared function: 40 bits of the hash of its name, and the file that emits it.  The table is in
   memory that the server created.  */
static uint64_t *claims;
static size_t claim_slots;

/* With GCCPLUS_TIMES, the processor time in ms at the end of each phase goes to the log of the file.  */
static double phase[4];
/* Functions that this file emits, that it leaves to others, and that it did not even instantiate.  */
static int kept = 0, given = 0, skipped = 0;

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
static void ATTRIBUTE_NORETURN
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

static bool
in_main_file (location_t loc)
{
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
  const uint64_t mine = key | self | (keep_mode ? since_edit : 0);
  for (size_t i = h & (claim_slots - 1), n = 0; n < 64; i = (i + 1) & (claim_slots - 1), n++)
    {
      uint64_t old = __atomic_load_n (&claims[i], __ATOMIC_ACQUIRE);
      if (!old || (old >> 24 == key >> 24 && !(old & 0xffffff))) /* free, or its file was compiled again */
	{
	  if (!claim || __atomic_compare_exchange_n (&claims[i], &old, mine, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
	    return false;
	}
      if (old >> 24 == key >> 24)
	{
	  if ((old & (since_edit - 1)) != self)
	    return !keep_mode || !touches_main (decl);
	  return keep_mode && !(old & since_edit) && !touches_main (decl);
	}
    }
  return false;
}

static void
make_external (tree decl)
{
  DECL_COMDAT (decl) = 0;
  DECL_WEAK (decl) = 0;
  DECL_EXTERNAL (decl) = 1;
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
  if (unit < 0 || !claims || optimize || !at_eof || !decl || TREE_CODE (decl) != FUNCTION_DECL
      || !DECL_TEMPLOID_INSTANTIATION (decl)
      || (!resident_function_mode && (DECL_EXPLICIT_INSTANTIATION (decl) || DECL_INTERFACE_KNOWN (decl)))
      || !TREE_PUBLIC (decl) || DECL_IMMEDIATE_FUNCTION_P (decl) || undeduced_auto_decl (decl)
      || DECL_INITIAL (decl) || lookup_attribute ("always_inline", DECL_ATTRIBUTES (decl)))
    return false;
  tree clone;
  if (!DECL_MAYBE_IN_CHARGE_CDTOR_P (decl))
    {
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
  cgraph_node *node = dyn_cast<cgraph_node *> (symbol);
  if (!node || !node->definition)
    return false;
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
  const char *own = resident_function_mode ? IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (decl)) : NULL;
  if (!(own && old_has (own) && !touches_main (decl)) && !claimed_elsewhere (decl, IDENTIFIER_POINTER (group), true))
    {
      /* Other files rely on it now, also if the call here turns out to be dead.  */
      node->force_output = true;
      kept++;
      return false;
    }
  given++;
  for (symtab_node *n : all)
    {
      if (n->same_comdat_group)
	n->remove_from_same_comdat_group ();
      n->set_comdat_group (NULL);
      make_external (n->decl);
    }
  return true;
}

static void
at_step (cpp_reader *)
{
  resident_at_step = waiting;
}

static void
ignore (cpp_reader *)
{
}

void
resident_init (void)
{
  const char *fd = getenv ("GCCPLUS_FD");
  if (!fd)
    return;
  first_fd = atoi (fd);
  waiting = true;
  unsetenv ("GCCPLUS_FD");
  prctl (PR_SET_PDEATHSIG, SIGKILL);
  c_register_pragma_with_early_handler ("GCC", "gccplus_step", ignore, at_step);
  cpp_included_hook = note_include;
  compiled_hook = resident_finish;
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

/* The file of this compiler becomes the main file.  The assembler reads its code from a pipe.  */
static void
start_compiler (char **field)
{
  unit = atoi (field[1]);
  resident_function_mode = field[0][0] == 'F';
  keep_mode = field[0][0] == 'K' || resident_function_mode;
  waiting = false;
  if (getenv ("GCCPLUS_TIMES"))
    phase[0] = processor_time ();
  char *path = xstrdup (field[2]), *object = xstrdup (field[3]);
  notes_path = xstrdup (field[5]);
  notes_length = 0;
  int log = open (field[4], O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0644);
  dup2 (log, 1), dup2 (log, 2);
  int ends[2];
  if (pipe2 (ends, O_CLOEXEC))
    fatal_error (UNKNOWN_LOCATION, "cannot create a pipe: %m");
  fcntl (ends[1], F_SETPIPE_SZ, 1 << 20);
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init (&actions);
  posix_spawn_file_actions_adddup2 (&actions, ends[0], 0);
  const char *as = getenv ("GCCPLUS_AS");
  char *args[] = { xstrdup (as ? as : "as"), xstrdup ("--64"), xstrdup ("-o"), object, NULL };
  if (int e = posix_spawnp (&assembler, args[0], &actions, NULL, args, environ))
    fatal_error (UNKNOWN_LOCATION, "cannot start %qs: %s", args[0], xstrerror (e));
  close (ends[0]);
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
  asm_out_file = fdopen (ends[1], "w");
  setvbuf (asm_out_file, NULL, _IOFBF, 1 << 18);
  targetm.asm_out.file_start ();
  if (claims && !optimize)
    symtab_elsewhere_hook = emitted_elsewhere;
  symtab_prepare_hook = resident_prepare_symbols;
  if (!cpp_push_include (parse_in, path))
    fatal_error (UNKNOWN_LOCATION, "cannot read %qs", path);
}

bool
resident_step (void)
{
  if (!waiting || !resident_at_step)
    {
      if (phase[0])
	phase[1] = processor_time ();
      stamp ("parsed");
      if (resident_function_mode && !seen_error ())
	for (int i = 0; i < edit_count; i++)
	  if (!edits[i].found)
	    whole_file ("an edit outside of plain functions");
      return false;
    }
  resident_at_step = false;
  /* Templates that the headers use, so that no compiler has to do it.  */
  if (!seen_error ())
    {
      instantiate_pending_templates (0);
      resident_prepare_functions ();
    }
  fflush (NULL);
  write_notes ();
  char text[4200 * 4];
  snprintf (text, sizeof text, "R %d %d", errorcount + sorrycount, (int) getpid ());
  say (text);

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
	    if (!compiler)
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
      char *field[8] = {};
      int fields = 0;
      for (char *p = text; p < text + n && fields < 8; p += strlen (p) + 1)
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
	  sigprocmask (SIG_SETMASK, &before, NULL);
	  prctl (PR_SET_PDEATHSIG, SIGKILL);
	  if (!next)
	    {
	      start_compiler (field);
	      return true;
	    }
	  layer++;
	  notes_path = xstrdup (field[2]);
	  notes_length = 0;
	  if (!cpp_push_include (parse_in, xstrdup (field[1])))
	    _exit (1);
	  return true;
	}
      if (!next && count < max)
	{
	  running[count].pid = p;
	  running[count++].unit = atoi (field[1]);
	}
    }
}

void
resident_filter_init (tree *list)
{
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
  if (phase[0])
    {
      int functions = 0;
      cgraph_node *node;
      FOR_EACH_FUNCTION (node)
	functions += TREE_ASM_WRITTEN (node->decl) && !DECL_EXTERNAL (node->decl);
      fprintf (stderr, "times: parse %.0f, templates and analysis %.0f, code %.0f ms; %d functions written, %d shared kept, %d left to others, %d not instantiated\n",
	       phase[1] - phase[0], phase[2] - phase[1], processor_time () - phase[2], functions, kept, given, skipped);
    }
  int status = 0;
  if (assembler && (waitpid (assembler, &status, 0) < 0 || status) && !seen_error ())
    error ("the assembler failed");
  stamp ("assembled");
}
