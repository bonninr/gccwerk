/* With optimization, most of the time goes into the passes that work on one function at a time.  After an edit, nearly all
   functions reach them in the same form as before.  So a key covers all that these passes read of a function, after
   inlining, and a file next to the object has the assembler code that they made of it.

   What this does not know gets no key, and compiles as always.  With GCCPLUS_CHECK_REUSE each function compiles, and a
   difference from the code in the file is an error.  */
#include "config.h"
#include "system.h"
#include "coretypes.h"
#include "backend.h"
#include "target.h"
#include "rtl.h"
#include "tree.h"
#include "gimple.h"
#include "cfghooks.h"
#include "tree-pass.h"
#include "ssa.h"
#include "cgraph.h"
#include "fold-const.h"
#include "varasm.h"
#include "output.h"
#include "gimple-iterator.h"
#include "gimple-range.h"
#include "tree-cfg.h"
#include "tree-dfa.h"
#include "except.h"
#include "cfgloop.h"
#include "alloc-pool.h"
#include "symbol-summary.h"
#include "sreal.h"
#include "ipa-cp.h"
#include "ipa-prop.h"
#include "ipa-fnsummary.h"
#include "ipa-modref-tree.h"
#include "ipa-modref.h"
#include "ipa-reference.h"
#include "ipa-utils.h"
#include "symtab-thunks.h"
#include "value-range-storage.h"
#include "tree-eh.h"
#include "alias.h"
#include "attribs.h"
#include "dwarf2asm.h"
#include "dwarf2out.h"
#include "function.h"
#include "stringpool.h"
#include "toplev.h"
#include "opts.h"
#include "options.h"
#include "real.h"
#include "asan.h"
#include "debug.h"
#include "gimple-pretty-print.h"
#include "tree-pretty-print.h"
#include "calls.h"
#include "memmodel.h"
#include "emit-rtl.h"
#include "tree-ssa.h"
#include "diagnostic.h"
#include "cp/resident.h"
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>

extern bool (*function_begin_hook) (cgraph_node *);
extern void (*function_end_hook) (cgraph_node *);
extern void (*functions_done_hook) (void);
extern void varasm_new_piece (bool);
extern const unsigned char executable_checksum[16];
extern tree type_of_alias_set (alias_set_type);
extern int number_of_alias_sets (void);
extern modref_summary *modref_summary_of (cgraph_node *, int);

/* For tests.  If the variable has a path, a file "on" in it is the switch.  */
bool
resident_test_switch (const char *name)
{
  const char *v = getenv (name);
  return v && (*v != '/' || !access (concat (v, "/on", NULL), F_OK));
}

namespace {

struct key128
{
  uint64_t a, b;
  bool operator== (const key128 &o) const { return a == o.a && b == o.b; }
};

struct hasher
{
  uint64_t a = 0x9e3779b97f4a7c15ull, b = 0xc2b2ae3d27d4eb4full;
  void
  add (uint64_t v)
  {
    unsigned __int128 m = (unsigned __int128) (a ^ v) * 0x9fb21c651e98df25ull;
    a = (uint64_t) m ^ (uint64_t) (m >> 64) ^ b;
    m = (unsigned __int128) (b + v) * 0xd6e8feb86659fd93ull;
    b = ((uint64_t) m ^ (uint64_t) (m >> 64)) + 0x632be59bd9b4e019ull;
  }
  void add (const key128 &k) { add (k.a), add (k.b); }
  void
  bytes (const void *p, size_t n)
  {
    add (n);
    const char *c = (const char *) p;
    for (; n >= 8; n -= 8, c += 8)
      {
	uint64_t v;
	memcpy (&v, c, 8);
	add (v);
      }
    uint64_t v = 0;
    memcpy (&v, c, n);
    add (v);
  }
  void text (const char *s) { bytes (s, strlen (s)); }
  key128 key () const { return { a, b }; }
};

/* What the file has for each function: this, then the names, the symbols, the facts and the code.  */
struct entry
{
  key128 key;
  key128 late;		 /* of its facts */
  uint32_t flags;	 /* of its declaration, after the passes */
  uint32_t boundary;	 /* of the stack */
  uint64_t registers[4]; /* that it changes */
  uint32_t names, symbols, facts, code; /* bytes of each */
  uint32_t age;		 /* files compiled since it was of use */
  size_t size () const { return (sizeof *this + names + symbols + facts + code + 7) & ~(size_t) 7; }
  const char *code_at () const { return (const char *) (this + 1) + names + symbols + facts; }
};

struct file_head
{
  char mark[8];
  key128 options;
};

typedef hash_map<tree, key128> tree_keys;

/* The state of one file.  */
bool on, check;
bool whole_unit; /* the key is for all of the file, before any optimization */
hash_map<tree, unsigned> *unit_names;
std::string path, made;
char *old_text;
size_t old_size;
hash_map<int_hash<uint64_t, 0, 1>, entry *> *old_entries;
hash_set<entry *> *used;
FILE *file;		 /* the assembler's, while a function goes to memory */
char *piece;
size_t piece_size;
unsigned pieces;
int reused, compiled, unknown;
double key_time;

hash_map<cgraph_node *, key128> *late_keys; /* by the node with the body, after its passes or without them */
tree_keys *type_keys, *variable_keys, *field_keys, *function_keys;
hash_map<int_hash<unsigned, -1u, -2u>, key128> *pt_keys; /* variables, by the number in points-to sets */

/* The function in work.  */
struct
{
  bool known;
  key128 key;
  std::string names; /* those that GCC numbers, which can differ next time */
  int said;	     /* warnings before it */
  int trampolines;
  bool raw;	     /* names labels of the file in assembler code of the user */
} now;

bool
is_word (char c)
{
  return ISALNUM (c) || c == '_' || c == '.' || c == '$';
}

/* A name with a number that GCC chose.  */
bool
numbered (const char *name)
{
  return strchr (name, '.') != NULL;
}

const char *
name_of (tree decl)
{
  const char *name = IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (decl));
  return name + (*name == '*');
}

key128 type_key (tree);
key128 late_key (cgraph_node *);
key128 function_key (tree);
key128 variable_key (tree, int = 0);

class walker
{
public:
  hasher h;
  bool bad = false;
  hash_map<tree, unsigned> locals;
  hash_map<int_hash<unsigned, -1u, -2u>, unsigned> pt_locals;
  hash_map<int_hash<unsigned, -1u, -2u>, unsigned> cliques;
  hash_set<tree> functions; /* that it names */
  auto_bitmap ssa;
  auto_vec<pt_solution *> points;
  auto_vec<tree> values;
  std::string names;
  hash_map<tree, unsigned> numbered_names;
  hash_map<tree, unsigned> types;
  bool raw = false;
  bool in_function = true;
  uint64_t parts[12];
  int part = 0;
  void end_part () { parts[part++] = h.a; }
  FILE *trace = NULL;

  void
  fail (const char *why, int code = 0)
  {
    static const bool show = getenv ("GCCPLUS_TIMES");
    if (show && !bad)
      fprintf (stderr, "no key: %s %d %s\n", why, code,
	       code > 0 && code < (int) MAX_TREE_CODES ? get_tree_code_name ((tree_code) code) : "");
    bad = true;
  }

  static uint64_t
  flags_of (tree t)
  {
    tree_base b = t->base;
    if (TREE_CODE (t) != SSA_NAME)
      {
	b.asm_written_flag = 0;
	b.nowarning_flag = 0;
	b.used_flag = 0;
      }
    b.visited = 0;
    b.deprecated_flag = 0;
    if (TYPE_P (t))
      b.public_flag = 0; /* TYPE_CACHED_VALUES_P: whether a constant of this type was needed so far */
    if (DECL_P (t) || TYPE_P (t))
      b.u.bits.lang_flag_0 = b.u.bits.lang_flag_1 = b.u.bits.lang_flag_2 = b.u.bits.lang_flag_3
	= b.u.bits.lang_flag_4 = b.u.bits.lang_flag_5 = b.u.bits.lang_flag_6 = 0;
    uint64_t v = 0;
    memcpy (&v, &b, sizeof v);
    return v;
  }

  void
  range (const vrange &r)
  {
    h.add (r.undefined_p () * 2 + r.varying_p ());
    if (r.undefined_p () || r.varying_p ())
      return;
    if (is_a<irange> (r))
      {
	const irange &i = as_a<irange> (r);
	h.add (i.num_pairs ());
	for (unsigned k = 0; k < i.num_pairs (); k++)
	  wide (i.lower_bound (k)), wide (i.upper_bound (k));
	wide (i.get_bitmask ().value ()), wide (i.get_bitmask ().mask ());
      }
    else if (is_a<prange> (r))
      {
	const prange &p = as_a<prange> (r);
	wide (p.lower_bound ()), wide (p.upper_bound ());
	wide (p.get_bitmask ().value ()), wide (p.get_bitmask ().mask ());
      }
    else if (is_a<frange> (r))
      {
	const frange &f = as_a<frange> (r);
	h.add (f.known_isnan () * 4 + f.maybe_isnan (false) * 2 + f.maybe_isnan (true));
	if (!f.known_isnan ())
	  real (f.lower_bound ()), real (f.upper_bound ());
      }
    else
      fail ("a range");
  }

  void
  wide (const wide_int_ref &w)
  {
    h.add (w.get_precision ());
    for (unsigned i = 0; i < w.get_len (); i++)
      h.add (w.elt (i));
  }

  void
  real (const REAL_VALUE_TYPE &r)
  {
    h.add (r.cl * 16 + r.decimal * 8 + r.sign * 4 + r.signalling * 2 + r.canonical);
    h.add (r.uexp);
    for (int i = 0; i < SIGSZ; i++)
      h.add (r.sig[i]);
  }

  void
  list (tree t)
  {
    for (; t; t = TREE_CHAIN (t))
      {
	h.add (17);
	tree_1 (TREE_PURPOSE (t));
	tree_1 (TREE_VALUE (t));
      }
    h.add (18);
  }

  void
  type (tree t)
  {
    const key128 k = t ? type_key (t) : key128 { 1, 2 };
    if (!k.a && !k.b)
      fail ("a type");
    h.add (k);
    /* Which are the same matters for what can alias, and types without names can have the same key.  */
    if (t && in_function)
      {
	tree main = TYPE_CANONICAL (t) ? TYPE_CANONICAL (t) : TYPE_MAIN_VARIANT (t);
	bool there;
	unsigned &n = types.get_or_insert (main, &there);
	if (!there)
	  n = types.elements ();
	h.add (n);
      }
  }

  /* A name of the file: itself, or its place in the list of names that can differ.  */
  void
  name (tree decl, const char *text)
  {
    if (!numbered (text) || (whole_unit && DECL_P (decl) && TREE_PUBLIC (decl)))
      {
	h.text (text);
	return;
      }
    bool there;
    hash_map<tree, unsigned> &all = whole_unit ? *unit_names : numbered_names;
    unsigned &n = all.get_or_insert (decl, &there);
    if (!there)
      {
	n = all.elements ();
	names += text;
	names += '\0';
      }
    h.add (n);
  }

  void
  symbol (symtab_node *n, tree decl)
  {
    h.add (TREE_PUBLIC (decl) | DECL_EXTERNAL (decl) << 1 | DECL_WEAK (decl) << 2 | DECL_COMDAT (decl) << 3
	   | DECL_VISIBILITY (decl) << 4 | DECL_VISIBILITY_SPECIFIED (decl) << 6 | DECL_PRESERVE_P (decl) << 7
	   | (uint64_t) targetm.binds_local_p (decl) << 8 | (uint64_t) decl_binds_to_current_def_p (decl) << 9
	   | (uint64_t) decl_replaceable_p (decl, false) << 10 | (uint64_t) TREE_STATIC (decl) << 11);
    if (!n)
      {
	/* A symbol of another file has a node or not, depending on what was removed before.  Without one, it is like one of
	   which nothing is known.  */
	h.add (DECL_EXTERNAL (decl) ? (int) AVAIL_NOT_AVAILABLE : -1);
	h.text ("");
	return;
      }
    h.add (n->get_availability () | n->alias << 4 | n->weakref << 5 | n->externally_visible << 6
	   | n->implicit_section << 7 | n->definition << 8 | n->unique_name << 9);
    const char *s = n->get_section ();
    h.text (s ? s : "");
    if (tree g = n->get_comdat_group ())
      name (TREE_CODE (g) == IDENTIFIER_NODE ? g : decl, IDENTIFIER_POINTER (n->get_comdat_group_id ()));
    if (n->alias && n->analyzed)
      if (symtab_node *t = n->ultimate_alias_target (); t && t != n)
	name (t->decl, name_of (t->decl));
  }

  /* What callers of N use of its body.  */
  void state (cgraph_node *n);

  void
  function (tree d)
  {
    const bool seen = functions.add (d);
    name (d, name_of (d));
    if (seen)
      return;
    cgraph_node *n = cgraph_node::get (d);
    const key128 k = function_key (d);
    if (!k.a && !k.b)
      fail ("a function");
    h.add (k);
    h.add (flags_from_decl_or_type (d));
    if (n && !whole_unit)
      {
	h.add (n->nonfreeing_fn | n->local << 1 | n->can_change_signature << 2 | n->redefined_extern_inline << 3
	       | n->calls_comdat_local << 4);
	state (n);
	if (trace)
	  {
	    cgraph_rtl_info *i = cgraph_node::rtl_info (d);
	    fprintf (trace, "%x callee %s: %x, flags %x, bits %x, late %x, boundary %d\n", (unsigned) h.a, name_of (d),
		     (unsigned) k.a, flags_from_decl_or_type (d), n->nonfreeing_fn | n->local << 1 | n->can_change_signature << 2,
		     (unsigned) late_key (n).a, i ? (int) i->preferred_incoming_stack_boundary : -1);
	  }
      }
  }

  void
  options (tree d)
  {
    if (tree o = DECL_FUNCTION_SPECIFIC_OPTIMIZATION (d))
      h.add (cl_optimization_hash (TREE_OPTIMIZATION (o)));
    if (tree o = DECL_FUNCTION_SPECIFIC_TARGET (d))
      h.add (cl_target_option_hash (TREE_TARGET_OPTION (o)));
  }

  void
  local (tree d)
  {
    bool there;
    unsigned &n = locals.get_or_insert (d, &there);
    if (there)
      {
	h.add (n);
	return;
      }
    n = locals.elements ();
    h.add (n);
    h.add (flags_of (d));
    if (TREE_CODE (d) == LABEL_DECL)
      {
	h.add (FORCED_LABEL (d) | DECL_NONLOCAL (d) << 1);
	h.add (EH_LANDING_PAD_NR (d));
	return;
      }
    pt_locals.put (DECL_PT_UID (d), n);
    type (TREE_TYPE (d));
    h.add (DECL_MODE (d));
    h.add (DECL_ALIGN (d));
    h.add (DECL_USER_ALIGN (d) | DECL_ARTIFICIAL (d) << 1 | DECL_IGNORED_P (d) << 2 | (DECL_NAME (d) != NULL_TREE) << 3
	   | DECL_BY_REFERENCE (d) << 4 | DECL_NOT_GIMPLE_REG_P (d) << 5
	   | (TREE_CODE (d) == VAR_DECL && DECL_HARD_REGISTER (d)) << 6
	   | (TREE_CODE (d) != PARM_DECL && DECL_NONSHAREABLE (d)) << 7 | DECL_REGISTER (d) << 8);
    tree_1 (DECL_SIZE (d));
    list (DECL_ATTRIBUTES (d));
    if (TREE_CODE (d) == PARM_DECL)
      type (DECL_ARG_TYPE (d));
    if (DECL_HAS_VALUE_EXPR_P (d))
      values.safe_push (DECL_VALUE_EXPR (d));
    if (VAR_P (d) && DECL_HARD_REGISTER (d))
      h.text (IDENTIFIER_POINTER (DECL_ASSEMBLER_NAME (d)));
    if (VAR_P (d) && DECL_DEBUG_EXPR (d) == d)
      fail ("a debug expression");
  }

  void
  variable (tree d)
  {
    const char *n = name_of (d);
    const key128 k = variable_key (d);
    if (!k.a && !k.b)
      fail ("a variable");
    h.add (k);
    name (d, n);
  }

  void
  field (tree d)
  {
    bool there;
    key128 &k = field_keys->get_or_insert (d, &there);
    if (!there)
      {
	k = { 5, 6 };
	walker w;
	w.in_function = false;
	w.h.add (flags_of (d));
	w.h.add (DECL_MODE (d));
	w.h.add (DECL_ALIGN (d));
	w.h.add (DECL_OFFSET_ALIGN (d));
	w.h.add (DECL_BIT_FIELD (d) | DECL_NONADDRESSABLE_P (d) << 1 | DECL_PACKED (d) << 2 | DECL_USER_ALIGN (d) << 3
		 | DECL_ARTIFICIAL (d) << 4 | DECL_IGNORED_P (d) << 5 | DECL_VIRTUAL_P (d) << 6
		 | DECL_FIELD_ABI_IGNORED (d) << 7 | DECL_NOT_FLEXARRAY (d) << 8 | DECL_PADDING_P (d) << 9
		 | DECL_FIELD_CXX_ZERO_WIDTH_BIT_FIELD (d) << 10);
	w.tree_1 (DECL_SIZE (d));
	w.tree_1 (DECL_FIELD_OFFSET (d));
	w.tree_1 (DECL_FIELD_BIT_OFFSET (d));
	w.type (TREE_TYPE (d));
	w.type (DECL_BIT_FIELD_TYPE (d));
	w.tree_1 (DECL_BIT_FIELD_REPRESENTATIVE (d));
	w.list (DECL_ATTRIBUTES (d));
	if (w.bad)
	  k = { 0, 0 };
	else
	  k = w.h.key ();
	key128 result = k;
	field_keys->put (d, result);
	if (!result.a && !result.b)
	  fail ("a member");
	h.add (result);
	return;
      }
    if (!k.a && !k.b)
      fail ("a member");
    h.add (k);
  }

  void
  tree_1 (tree t)
  {
    if (!t)
      {
	h.add (0);
	return;
      }
    const tree_code code = TREE_CODE (t);
    h.add (code);
    if (TYPE_P (t))
      {
	type (t);
	return;
      }
    switch (code)
      {
      case FUNCTION_DECL:
	if (in_function)
	  function (t);
	else
	  name (t, name_of (t));
	return;
      case VAR_DECL:
	if (is_global_var (t))
	  {
	    variable (t);
	    return;
	  }
	/* FALLTHRU */
      case PARM_DECL:
      case RESULT_DECL:
      case LABEL_DECL:
	if (!in_function)
	  fail ("a local variable outside of its function", code);
	else
	  local (t);
	return;
      case FIELD_DECL:
	field (t);
	return;
      case CONST_DECL:
	type (TREE_TYPE (t));
	tree_1 (DECL_INITIAL (t));
	return;
      case NAMESPACE_DECL:
      case TRANSLATION_UNIT_DECL:
      case TYPE_DECL:
	return;
      case IDENTIFIER_NODE:
	h.bytes (IDENTIFIER_POINTER (t), IDENTIFIER_LENGTH (t));
	return;
      case SSA_NAME:
	h.add (SSA_NAME_VERSION (t));
	if (!in_function)
	  fail ("a value outside of its function");
	else if (bitmap_set_bit (ssa, SSA_NAME_VERSION (t)))
	  {
	    h.add (flags_of (t));
	    type (TREE_TYPE (t));
	    tree_1 (SSA_NAME_VAR (t));
	    if (virtual_operand_p (t))
	      return;
	    if (POINTER_TYPE_P (TREE_TYPE (t)))
	      {
		if (ptr_info_def *p = SSA_NAME_PTR_INFO (t))
		  h.add (p->align), h.add (p->misalign), points.safe_push (&p->pt);
		else
		  h.add (7);
	      }
	    else if (vrange_storage *s = SSA_NAME_RANGE_INFO (t))
	      {
		value_range r (TREE_TYPE (t));
		s->get_vrange (r, TREE_TYPE (t));
		range (r);
	      }
	    else
	      h.add (8);
	  }
	return;
      case INTEGER_CST:
	type (TREE_TYPE (t));
	h.add (TREE_OVERFLOW (t));
	h.add (TREE_INT_CST_NUNITS (t));
	for (int i = 0; i < TREE_INT_CST_NUNITS (t); i++)
	  h.add (TREE_INT_CST_ELT (t, i));
	return;
      case REAL_CST:
	type (TREE_TYPE (t));
	h.add (TREE_OVERFLOW (t));
	real (TREE_REAL_CST (t));
	return;
      case COMPLEX_CST:
	type (TREE_TYPE (t));
	tree_1 (TREE_REALPART (t));
	tree_1 (TREE_IMAGPART (t));
	return;
      case VECTOR_CST:
	type (TREE_TYPE (t));
	h.add (VECTOR_CST_LOG2_NPATTERNS (t));
	h.add (VECTOR_CST_NELTS_PER_PATTERN (t));
	for (unsigned i = 0, n = vector_cst_encoded_nelts (t); i < n; i++)
	  tree_1 (VECTOR_CST_ENCODED_ELT (t, i));
	return;
      case STRING_CST:
	type (TREE_TYPE (t));
	h.bytes (TREE_STRING_POINTER (t), TREE_STRING_LENGTH (t));
	return;
      case RAW_DATA_CST:
	type (TREE_TYPE (t));
	h.bytes (RAW_DATA_POINTER (t), RAW_DATA_LENGTH (t));
	return;
      case TREE_LIST:
	list (t);
	return;
      case TREE_VEC:
	h.add (TREE_VEC_LENGTH (t));
	for (int i = 0; i < TREE_VEC_LENGTH (t); i++)
	  tree_1 (TREE_VEC_ELT (t, i));
	return;
      case CONSTRUCTOR:
	{
	  h.add (flags_of (t));
	  type (TREE_TYPE (t));
	  h.add (CONSTRUCTOR_NELTS (t));
	  unsigned i;
	  tree place, value;
	  FOR_EACH_CONSTRUCTOR_ELT (CONSTRUCTOR_ELTS (t), i, place, value)
	    tree_1 (place), tree_1 (value);
	  return;
	}
      case CASE_LABEL_EXPR:
	tree_1 (CASE_LOW (t));
	tree_1 (CASE_HIGH (t));
	tree_1 (CASE_LABEL (t));
	return;
      case BLOCK:
	return;
      case OBJ_TYPE_REF:
	{
	  type (TREE_TYPE (t));
	  tree_1 (OBJ_TYPE_REF_EXPR (t));
	  tree_1 (OBJ_TYPE_REF_OBJECT (t));
	  tree_1 (OBJ_TYPE_REF_TOKEN (t));
	  if (flag_devirtualize && virtual_method_call_p (t))
	    {
	      bool final;
	      vec<cgraph_node *> targets = possible_polymorphic_call_targets (t, (gimple *) NULL, &final);
	      h.add (targets.length () * 2 + final);
	      for (cgraph_node *n : targets)
		name (n->decl, name_of (n->decl));
	    }
	  return;
	}
      case MEM_REF:
      case TARGET_MEM_REF:
	clique (MR_DEPENDENCE_CLIQUE (t));
	h.add (MR_DEPENDENCE_BASE (t));
	break;
      default:
	break;
      }
    switch (TREE_CODE_CLASS (code))
      {
      case tcc_reference:
      case tcc_unary:
      case tcc_binary:
      case tcc_comparison:
      case tcc_expression:
      case tcc_vl_exp:
	h.add (flags_of (t));
	type (TREE_TYPE (t));
	for (int i = 0, n = TREE_OPERAND_LENGTH (t); i < n; i++)
	  tree_1 (TREE_OPERAND (t, i));
	return;
      default:
	fail ("a tree", code);
      }
  }

  /* The numbers of these only have to be different.  */
  void
  clique (unsigned short n)
  {
    if (!n)
      {
	h.add (0);
	return;
      }
    bool there;
    unsigned &k = cliques.get_or_insert (n, &there);
    if (!there)
      k = cliques.elements ();
    h.add (k);
  }

  void
  solution (const pt_solution &p)
  {
    h.add (p.anything | p.nonlocal << 1 | p.escaped << 2 | p.ipa_escaped << 3 | p.null << 4 | p.const_pool << 5
	   | p.vars_contains_nonlocal << 6 | p.vars_contains_escaped << 7 | p.vars_contains_escaped_heap << 8
	   | p.vars_contains_restrict << 9 | p.vars_contains_interposable << 10);
    if (!p.vars)
      return;
    /* The order of the numbers can differ.  */
    uint64_t sum = 0, others = 0, count = 0;
    unsigned uid;
    bitmap_iterator i;
    EXECUTE_IF_SET_IN_BITMAP (p.vars, 0, uid, i)
      {
	count++;
	hasher one;
	if (unsigned *n = pt_locals.get (uid))
	  one.add (*n);
	else if (key128 *k = pt_keys->get (uid))
	  one.add (*k);
	else
	  {
	    others++;
	    continue;
	  }
	sum += one.a;
      }
    h.add (count), h.add (sum), h.add (others);
  }

  void statement (gimple *);
  void body (cgraph_node *);
};

/* TYPE by its form, and by its name where that matters for what can be the same object.  */
key128
type_key (tree t)
{
  if (key128 *k = type_keys->get (t))
    return *k;
  type_keys->put (t, { 11, TREE_CODE (t) });
  walker w;
  w.in_function = false;
  hasher &h = w.h;
  h.add (walker::flags_of (t));
  h.add (TYPE_MODE_RAW (t));
  h.add (TYPE_ALIGN (t));
  const tree_type_common &c = t->type_common;
  h.add (c.precision);
  h.add (c.string_flag | c.no_force_blk_flag << 1 | c.transparent_aggr_flag << 2 | c.restrict_flag << 3
	 | c.typeless_storage << 4 | c.empty_flag << 5 | c.indivisible_p << 6 | c.no_named_args_stdarg_p << 7
	 | TYPE_ADDR_SPACE (t) << 8 | TYPE_STRUCTURAL_EQUALITY_P (t) << 16);
  w.list (TYPE_ATTRIBUTES (t));
  tree main = TYPE_MAIN_VARIANT (t);
  auto named = [&] (tree x) {
    tree n = TYPE_NAME (TYPE_MAIN_VARIANT (x));
    /* Types without a name have those of their members.  */
    if (tree id = n && DECL_P (n) ? DECL_NAME (n) : n; !id || IDENTIFIER_ANON_P (id))
      {
	auto member = [&] (tree d) {
	  if (tree m = DECL_P (d) ? DECL_NAME (d) : d; m && TREE_CODE (m) == IDENTIFIER_NODE)
	    h.bytes (IDENTIFIER_POINTER (m), IDENTIFIER_LENGTH (m));
	};
	if (RECORD_OR_UNION_TYPE_P (x))
	  {
	    for (tree f = TYPE_FIELDS (TYPE_MAIN_VARIANT (x)); f; f = DECL_CHAIN (f))
	      if (TREE_CODE (f) == FIELD_DECL)
		member (f);
	  }
	else if (TREE_CODE (x) == ENUMERAL_TYPE)
	  for (tree v = TYPE_VALUES (TYPE_MAIN_VARIANT (x)); v; v = TREE_CHAIN (v))
	    if (TREE_PURPOSE (v))
	      member (TREE_PURPOSE (v));
      }
    for (int depth = 0; n && depth < 20; depth++)
      {
	tree id = DECL_P (n) ? DECL_NAME (n) : n;
	if (!id || TREE_CODE (id) != IDENTIFIER_NODE)
	  break;
	if (IDENTIFIER_ANON_P (id))
	  h.add (12);
	else
	  h.bytes (IDENTIFIER_POINTER (id), IDENTIFIER_LENGTH (id));
	if (!DECL_P (n))
	  break;
	/* The arguments of a template are only in the assembler name.  */
	if (const char *s = TREE_CODE (n) == FUNCTION_DECL ? name_of (n) : resident_template_name (n))
	  {
	    h.text (s);
	    break;
	  }
	n = DECL_CONTEXT (n);
	if (n && TYPE_P (n))
	  n = TYPE_NAME (n);
      }
  };
  switch (TREE_CODE (t))
    {
    case POINTER_TYPE:
    case REFERENCE_TYPE:
      {
	h.add (TYPE_REF_CAN_ALIAS_ALL (t));
	tree to = TREE_TYPE (t);
	h.add (TREE_CODE (to));
	h.add (walker::flags_of (to));
	if (RECORD_OR_UNION_TYPE_P (to) || TREE_CODE (to) == ENUMERAL_TYPE)
	  named (to), h.add (COMPLETE_TYPE_P (to) ? TYPE_ALIGN (to) : 0);
	else
	  w.type (to);
	break;
      }
    case RECORD_TYPE:
    case UNION_TYPE:
      named (t);
      h.add (TYPE_FINAL_P (t) | (TYPE_BINFO (main) && polymorphic_type_binfo_p (TYPE_BINFO (main))) << 1
	     | (TYPE_MAIN_VARIANT (t) != t) << 2 | (TYPE_STUB_DECL (main) && !TREE_PUBLIC (TYPE_STUB_DECL (main))) << 3);
      w.tree_1 (TYPE_SIZE (t));
      w.tree_1 (TYPE_SIZE_UNIT (t));
      for (tree f = TYPE_FIELDS (t); f; f = DECL_CHAIN (f))
	if (TREE_CODE (f) == FIELD_DECL)
	  w.field (f);
      break;
    case ARRAY_TYPE:
      w.type (TREE_TYPE (t));
      if (tree d = TYPE_DOMAIN (t))
	w.type (TREE_TYPE (d)), w.tree_1 (TYPE_MIN_VALUE (d)), w.tree_1 (TYPE_MAX_VALUE (d));
      w.tree_1 (TYPE_SIZE (t));
      break;
    case FUNCTION_TYPE:
    case METHOD_TYPE:
      w.type (TREE_TYPE (t));
      for (tree a = TYPE_ARG_TYPES (t); a; a = TREE_CHAIN (a))
	w.type (TREE_VALUE (a));
      h.add (stdarg_p (t));
      break;
    case INTEGER_TYPE:
      if (TREE_TYPE (t))
	w.type (TREE_TYPE (t));
      /* FALLTHRU */
    case ENUMERAL_TYPE:
    case BOOLEAN_TYPE:
      if (TREE_CODE (TYPE_MIN_VALUE (t) ? TYPE_MIN_VALUE (t) : integer_zero_node) == INTEGER_CST
	  && TREE_CODE (TYPE_MAX_VALUE (t) ? TYPE_MAX_VALUE (t) : integer_zero_node) == INTEGER_CST)
	{
	  if (TYPE_MIN_VALUE (t))
	    w.wide (wi::to_wide (TYPE_MIN_VALUE (t)));
	  if (TYPE_MAX_VALUE (t))
	    w.wide (wi::to_wide (TYPE_MAX_VALUE (t)));
	}
      else
	w.fail ("an array of variable size");
      /* FALLTHRU */
    case REAL_TYPE:
    case NULLPTR_TYPE:
    case VOID_TYPE:
    case BITINT_TYPE:
      named (t);
      break;
    case VECTOR_TYPE:
      w.type (TREE_TYPE (t));
      if (!TYPE_VECTOR_SUBPARTS (t).is_constant ())
	w.fail ("a vector of variable size");
      else
	h.add (TYPE_VECTOR_SUBPARTS (t).to_constant ());
      break;
    case COMPLEX_TYPE:
      w.type (TREE_TYPE (t));
      break;
    case OFFSET_TYPE:
      w.type (TREE_TYPE (t));
      w.type (TYPE_OFFSET_BASETYPE (t));
      break;
    case OPAQUE_TYPE:
      break;
    default:
      w.fail ("a type", TREE_CODE (t));
    }
  key128 k = w.h.key ();
  if (w.bad)
    k = { 0, 0 };
  type_keys->put (t, k);
  return k;
}

/* A variable of the file, as it is before the first function gets to the passes.  With the content if the passes can use
   it, and of a constant that this one points to too.  */
key128
variable_key (tree d, int depth)
{
  if (key128 *k = variable_keys->get (d))
    return *k;
  variable_keys->put (d, { 13, 14 });
  walker w;
  w.in_function = false;
  hasher &h = w.h;
  varpool_node *n = varpool_node::get (d);
  h.add (walker::flags_of (d));
  h.add (DECL_MODE (d));
  h.add (DECL_ALIGN (d));
  h.add (DECL_USER_ALIGN (d) | DECL_COMMON (d) << 1 | DECL_HARD_REGISTER (d) << 2 | DECL_ARTIFICIAL (d) << 3
	 | DECL_VIRTUAL_P (d) << 4 | DECL_IN_CONSTANT_POOL (d) << 5 | DECL_HAS_VALUE_EXPR_P (d) << 6
	 | DECL_BY_REFERENCE (d) << 7 | DECL_NONALIASED (d) << 8 | DECL_READ_P (d) << 9);
  h.add (DECL_THREAD_LOCAL_P (d) ? DECL_TLS_MODEL (d) + 1 : 0);
  w.type (TREE_TYPE (d));
  w.tree_1 (DECL_SIZE (d));
  w.list (DECL_ATTRIBUTES (d));
  w.symbol (n, d);
  h.add (n ? n->writeonly | n->used_by_single_function << 1 | n->dynamically_initialized << 2 : 0);
  if (DECL_HAS_VALUE_EXPR_P (d))
    w.tree_1 (DECL_VALUE_EXPR (d));
  tree init = depth < 50 ? ctor_for_folding (d) : error_mark_node;
  if (init == error_mark_node && numbered (name_of (d)))
    init = DECL_INITIAL (d);
  if (init != error_mark_node)
    {
      h.add (15);
      w.tree_1 (init);
    }
  key128 k = w.h.key ();
  if (w.bad)
    k = { 0, 0 };
  variable_keys->put (d, k);
  return k;
}

/* A function by its declaration, as it is before the first one gets to the passes.  */
key128
function_key (tree d)
{
  if (key128 *k = function_keys->get (d))
    return *k;
  cgraph_node *n = cgraph_node::get (d);
  walker w;
  w.in_function = false;
  w.type (TREE_TYPE (d));
  w.list (DECL_ATTRIBUTES (d));
  w.h.add (DECL_BUILT_IN_CLASS (d));
  w.h.add (fndecl_built_in_p (d) ? DECL_UNCHECKED_FUNCTION_CODE (d) : 0);
  w.h.add ((unsigned) FUNCTION_DECL_DECL_TYPE (d) | DECL_IS_REPLACEABLE_OPERATOR (d) << 3 | DECL_STATIC_CHAIN (d) << 4
	   | DECL_STATIC_CONSTRUCTOR (d) << 5 | DECL_STATIC_DESTRUCTOR (d) << 6 | DECL_CXX_CONSTRUCTOR_P (d) << 7
	   | DECL_CXX_DESTRUCTOR_P (d) << 8 | DECL_VIRTUAL_P (d) << 9 | DECL_ARTIFICIAL (d) << 10
	   | DECL_DECLARED_INLINE_P (d) << 11 | DECL_NO_LIMIT_STACK (d) << 12);
  w.options (d);
  w.symbol (n, d);
  const key128 k = w.bad ? key128 { 0, 0 } : w.h.key ();
  function_keys->put (d, k);
  return k;
}

void
modref_key (walker &w, const modref_records *r)
{
  hasher &h = w.h;
  if (!r)
    {
      h.add (21);
      return;
    }
  auto alias = [&] (alias_set_type s) {
    if (!s)
      h.add (0);
    else if (tree t = type_of_alias_set (s))
      w.type (t);
    else
      w.fail ("an alias set", 0);
  };
  h.add (r->every_base);
  if (r->bases)
    for (auto *b : *r->bases)
      {
	alias (b->base);
	h.add (b->every_ref);
	if (b->refs)
	  for (auto *f : *b->refs)
	    {
	      alias (f->ref);
	      h.add (f->every_access);
	      if (f->accesses)
		for (const modref_access_node &a : *f->accesses)
		  {
		    h.add (a.offset.coeffs[0]), h.add (a.size.coeffs[0]), h.add (a.max_size.coeffs[0]);
		    h.add (a.parm_offset_known ? a.parm_offset.coeffs[0] : -1);
		    h.add (a.parm_index * 2 + a.parm_offset_known);
		  }
	    }
      }
}

/* The alias set of the type with the key K, or 0, which can be any, if it is unknown or there are several.  */
alias_set_type
alias_set_with (const key128 &k)
{
  static hash_map<int_hash<uint64_t, 0, 1>, std::pair<uint64_t, alias_set_type>> sets;
  static int known = 1;
  for (; known < number_of_alias_sets (); known++)
    if (tree t = type_of_alias_set (known))
      {
	walker w;
	w.in_function = false;
	w.type (t);
	if (w.bad)
	  continue;
	const key128 one = w.h.key ();
	bool there;
	auto &s = sets.get_or_insert (one.a > 1 ? one.a : 2, &there);
	s = { one.b, there ? 0 : known };
      }
  auto *s = sets.get (k.a > 1 ? k.a : 2);
  return s && s->first == k.b ? s->second : 0;
}

/* What the passes found out about NODE that its callers use, as words.  */
std::string
facts_of (cgraph_node *node)
{
  std::string out;
  auto put = [&] (uint64_t v) { out.append ((const char *) &v, 8); };
  auto access = [&] (const modref_access_node &a) {
    put (a.offset.coeffs[0]), put (a.size.coeffs[0]), put (a.max_size.coeffs[0]), put (a.parm_offset.coeffs[0]);
    put ((int64_t) a.parm_index), put (a.parm_offset_known | a.adjustments << 1);
  };
  auto set = [&] (alias_set_type s) {
    walker w;
    w.in_function = false;
    tree t = s ? type_of_alias_set (s) : NULL_TREE;
    if (t)
      w.type (t);
    const key128 k = t && !w.bad ? w.h.key () : key128 { 0, 0 };
    put (k.a), put (k.b);
  };
  auto records = [&] (const modref_records *r) {
    put (r ? 1 + r->every_base : 0);
    if (!r)
      return;
    put (vec_safe_length (r->bases));
    if (r->bases)
      for (auto *b : *r->bases)
	{
	  set (b->base), put (b->every_ref), put (vec_safe_length (b->refs));
	  if (b->refs)
	    for (auto *f : *b->refs)
	      {
		set (f->ref), put (f->every_access), put (vec_safe_length (f->accesses));
		if (f->accesses)
		  for (const modref_access_node &a : *f->accesses)
		    access (a);
	      }
	}
  };
  modref_summary *s = modref_summary_of (node, 0);
  put (!!s);
  if (s)
    {
      records (s->loads), records (s->stores);
      put (s->kills.length ());
      for (const modref_access_node &a : s->kills)
	access (a);
      put (s->arg_flags.length ());
      for (eaf_flags_t f : s->arg_flags)
	put (f);
      put (s->retslot_flags), put (s->static_chain_flags);
      put (s->writes_errno | s->side_effects << 1 | s->nondeterministic << 2 | s->calls_interposable << 3);
    }

  tree type = TREE_TYPE (TREE_TYPE (node->decl));
  auto wide = [&] (const wide_int_ref &w) { put (w.to_shwi ()); };
  auto real = [&] (const REAL_VALUE_TYPE &r) {
    uint64_t v[(sizeof r + 7) / 8] = {};
    memcpy (v, &r, sizeof r);
    for (uint64_t one : v)
      put (one);
  };
  if (!type || VOID_TYPE_P (type) || !value_range::supports_type_p (type) || TYPE_PRECISION (type) > 64)
    return put (0), out;
  value_range v (type);
  if (!ipa_return_value_range (v, node->decl) || v.undefined_p () || v.varying_p ())
    return put (0), out;
  const vrange &r = v;
  if (is_a<irange> (r))
    {
      const irange &i = as_a<irange> (r);
      put (1), put (i.num_pairs ());
      for (unsigned k = 0; k < i.num_pairs (); k++)
	wide (i.lower_bound (k)), wide (i.upper_bound (k));
      wide (i.get_bitmask ().value ()), wide (i.get_bitmask ().mask ());
    }
  else if (is_a<prange> (r))
    {
      const prange &p = as_a<prange> (r);
      put (2), wide (p.lower_bound ()), wide (p.upper_bound ());
      wide (p.get_bitmask ().value ()), wide (p.get_bitmask ().mask ());
    }
  else if (is_a<frange> (r) && !as_a<frange> (r).known_isnan ())
    {
      const frange &f = as_a<frange> (r);
      put (3), put (f.maybe_isnan (false) | f.maybe_isnan (true) << 1), real (f.lower_bound ()), real (f.upper_bound ());
    }
  else
    put (0);
  return out;
}

/* Makes the words P of facts_of what is known about NODE.  */
void
use_facts (cgraph_node *node, const uint64_t *p)
{
  auto access = [&] {
    modref_access_node a = unspecified_modref_access_node;
    a.offset = (HOST_WIDE_INT) p[0], a.size = (HOST_WIDE_INT) p[1], a.max_size = (HOST_WIDE_INT) p[2];
    a.parm_offset = (HOST_WIDE_INT) p[3], a.parm_index = (int) (int64_t) p[4];
    a.parm_offset_known = p[5] & 1, a.adjustments = p[5] >> 1;
    p += 6;
    return a;
  };
  auto set = [&] {
    const key128 k = { p[0], p[1] };
    p += 2;
    return k.a || k.b ? alias_set_with (k) : 0;
  };
  auto records = [&] () -> modref_records * {
    const uint64_t kind = *p++;
    if (!kind)
      return NULL;
    modref_records *r = new (ggc_alloc_no_dtor<modref_records> ()) modref_records ();
    r->every_base = kind == 2;
    for (uint64_t n = *p++; n; n--)
      {
	auto *b = new (ggc_alloc<modref_base_node<alias_set_type>> ()) modref_base_node<alias_set_type> (set ());
	b->every_ref = *p++;
	for (uint64_t m = *p++; m; m--)
	  {
	    auto *f = new (ggc_alloc<modref_ref_node<alias_set_type>> ()) modref_ref_node<alias_set_type> (set ());
	    f->every_access = *p++;
	    for (uint64_t k = *p++; k; k--)
	      vec_safe_push (f->accesses, access ());
	    vec_safe_push (b->refs, f);
	  }
	vec_safe_push (r->bases, b);
      }
    return r;
  };
  modref_summary *s = modref_summary_of (node, *p ? 1 : -1);
  if (*p++)
    {
      s->loads = records (), s->stores = records ();
      for (uint64_t n = *p++; n; n--)
	s->kills.safe_push (access ());
      for (uint64_t n = *p++; n; n--)
	s->arg_flags.safe_push (*p++);
      s->retslot_flags = *p++, s->static_chain_flags = *p++;
      s->writes_errno = *p & 1, s->side_effects = *p >> 1 & 1, s->nondeterministic = *p >> 2 & 1;
      s->calls_interposable = *p++ >> 3 & 1;
      s->finalize (node->decl);
    }

  tree type = TREE_TYPE (TREE_TYPE (node->decl));
  const uint64_t kind = *p++;
  if (kind)
    {
      const unsigned bits = TYPE_PRECISION (type);
      auto wide = [&] { return wi::shwi ((HOST_WIDE_INT) *p++, bits); };
      auto known = [&] {
	const wide_int value = wide (), mask = wide ();
	return irange_bitmask (value, mask);
      };
      value_range v (type);
      if (kind == 1)
	{
	  int_range_max all;
	  all.set_undefined ();
	  for (uint64_t n = *p++; n; n--)
	    {
	      const wide_int from = wide (), to = wide ();
	      all.union_ (int_range<1> (type, from, to));
	    }
	  all.update_bitmask (known ());
	  v = all;
	}
      else if (kind == 2)
	{
	  const wide_int from = wide (), to = wide ();
	  prange one (type, from, to);
	  one.update_bitmask (known ());
	  v = one;
	}
      else
	{
	  const nan_state nan (*p & 1, *p >> 1 & 1);
	  p++;
	  REAL_VALUE_TYPE from, to;
	  memcpy (&from, p, sizeof from), p += (sizeof from + 7) / 8;
	  memcpy (&to, p, sizeof to);
	  frange one;
	  one.set (type, from, to, nan);
	  v = one;
	}
      tree before = current_function_decl;
      current_function_decl = node->decl;
      ipa_record_return_value_range (v);
      current_function_decl = before;
    }
  late_keys->remove (node);
}

/* What the call graph passes, and later those for N alone, know about the body of N.  */
key128
late_key (cgraph_node *n)
{
  n = n->ultimate_alias_target ();
  if (key128 *k = late_keys->get (n))
    return *k;
  walker w;
  w.in_function = false;
  hasher &h = w.h;
  if (modref_summary *s = get_modref_function_summary (n))
    {
      modref_key (w, s->loads);
      modref_key (w, s->stores);
      h.add (s->kills.length ());
      for (const modref_access_node &a : s->kills)
	{
	  h.add (a.offset.coeffs[0]), h.add (a.size.coeffs[0]), h.add (a.max_size.coeffs[0]);
	  h.add (a.parm_offset_known ? a.parm_offset.coeffs[0] : -1);
	  h.add (a.parm_index);
	}
      h.add (s->arg_flags.length ());
      for (eaf_flags_t f : s->arg_flags)
	h.add (f);
      h.add (s->retslot_flags), h.add (s->static_chain_flags);
      h.add (s->writes_errno | s->side_effects << 1 | s->nondeterministic << 2 | s->calls_interposable << 3
	     | s->global_memory_read << 4 | s->global_memory_written << 5 | s->try_dse << 6);
    }
  else
    h.add (22);
  tree result = TREE_TYPE (TREE_TYPE (n->decl));
  if (result && !VOID_TYPE_P (result) && value_range::supports_type_p (result))
    {
      value_range r (result);
      if (ipa_return_value_range (r, n->decl))
	h.add (23), w.range (r);
    }
  for (int written = 0; written < 2; written++)
    if (bitmap b = written ? ipa_reference_get_written_global (n) : ipa_reference_get_read_global (n))
      {
	/* All variables that nobody else can change, and that it does not use.  */
	uint64_t sum = 0;
	varpool_node *v;
	FOR_EACH_VARIABLE (v)
	  if (int uid = ipa_reference_var_uid (v->decl); uid >= 0 && bitmap_bit_p (b, uid))
	    {
	      hasher one;
	      one.text (name_of (v->decl));
	      sum += one.a;
	    }
	h.add (24), h.add (sum);
      }
  /* One that never comes again.  */
  static uint64_t never = 0;
  key128 k = w.bad ? key128 { ++never, (uint64_t) time (NULL) << 32 ^ (uint64_t) getpid () } : w.h.key ();
  late_keys->put (n, k);
  return k;
}

void
walker::state (cgraph_node *n)
{
  if (cgraph_rtl_info *i = cgraph_node::rtl_info (n->decl))
    {
      h.add (i->preferred_incoming_stack_boundary);
      h.bytes (&i->function_used_regs, sizeof i->function_used_regs);
    }
  else
    h.add (31);
  h.add (late_key (n));
}

void
walker::statement (gimple *g)
{
  const enum gimple_code code = gimple_code (g);
  if (is_gimple_debug (g))
    return;
  h.add (code | (uint64_t) g->subcode << 8 | (uint64_t) g->has_volatile_ops << 40);
  switch (code)
    {
    case GIMPLE_CALL:
      {
	gcall *c = as_a<gcall *> (g);
	h.add (gimple_call_internal_p (c) ? 100 + gimple_call_internal_fn (c) : 0);
	type (gimple_call_fntype (c));
	points.safe_push (gimple_call_use_set (c));
	points.safe_push (gimple_call_clobber_set (c));
	break;
      }
    case GIMPLE_ASM:
      {
	gasm *a = as_a<gasm *> (g);
	h.text (gimple_asm_string (a));
	h.add (gimple_asm_volatile_p (a) | gimple_asm_basic_p (a) << 1 | gimple_asm_inline_p (a) << 2);
	h.add (gimple_asm_ninputs (a)), h.add (gimple_asm_noutputs (a));
	h.add (gimple_asm_nclobbers (a)), h.add (gimple_asm_nlabels (a));
	if (strstr (gimple_asm_string (a), ".L"))
	  raw = true;
	break;
      }
    case GIMPLE_RESX:
      h.add (gimple_resx_region (as_a<gresx *> (g)));
      break;
    case GIMPLE_EH_DISPATCH:
      h.add (gimple_eh_dispatch_region (as_a<geh_dispatch *> (g)));
      break;
    case GIMPLE_EH_MUST_NOT_THROW:
      tree_1 (gimple_eh_must_not_throw_fndecl (as_a<geh_mnt *> (g)));
      break;
    case GIMPLE_PHI:
      tree_1 (gimple_phi_result (g));
      for (unsigned i = 0; i < gimple_phi_num_args (g); i++)
	tree_1 (gimple_phi_arg_def (g, i));
      return;
    case GIMPLE_ASSIGN:
    case GIMPLE_COND:
    case GIMPLE_LABEL:
    case GIMPLE_GOTO:
    case GIMPLE_SWITCH:
    case GIMPLE_RETURN:
    case GIMPLE_NOP:
    case GIMPLE_PREDICT:
      break;
    default:
      fail ("a statement", 0);
      return;
    }
  h.add (gimple_num_ops (g));
  for (unsigned i = 0; i < gimple_num_ops (g); i++)
    tree_1 (gimple_op (g, i));
  if (tree v = gimple_vuse (g))
    h.add (SSA_NAME_VERSION (v));
  if (tree v = gimple_vdef (g))
    h.add (SSA_NAME_VERSION (v));
  h.add (lookup_stmt_eh_lp (g));
}

void
count_key (hasher &h, profile_count c)
{
  h.add (c.initialized_p () ? c.to_gcov_type () : -1);
  h.add (c.quality () * 2 + c.ipa_p ());
}

void
other_names (walker &w, cgraph_node *node)
{
  ipa_ref *ref;
  for (cgraph_edge *e = node->callers; e; e = e->next_caller)
    if (e->caller->thunk && !e->caller->inlined_to)
      {
	cgraph_node *t = e->caller;
	w.h.add (41);
	w.name (t->decl, name_of (t->decl));
	w.symbol (t, t->decl);
	if (thunk_info *i = thunk_info::get (t))
	  w.h.add (i->fixed_offset), w.h.add (i->virtual_value), w.h.add (i->indirect_offset),
	    w.h.add (i->this_adjusting | i->virtual_offset_p << 1);
	other_names (w, t);
      }
  FOR_EACH_ALIAS (node, ref)
    {
      cgraph_node *a = dyn_cast<cgraph_node *> (ref->referring);
      w.h.add (42 + a->transparent_alias + a->symver * 2);
      w.name (a->decl, name_of (a->decl));
      w.symbol (a, a->decl);
      if (!a->transparent_alias)
	other_names (w, a);
    }
}

void
walker::body (cgraph_node *node)
{
  tree decl = node->decl;
  struct function *f = cfun;
  functions.add (decl);
  name (decl, name_of (decl));
  symbol (node, decl);
  type (TREE_TYPE (decl));
  list (DECL_ATTRIBUTES (decl));
  options (decl);
  h.add (flags_from_decl_or_type (decl));
  h.add (DECL_ALIGN (decl) | (uint64_t) DECL_USER_ALIGN (decl) << 32);
  h.add (DECL_STATIC_CONSTRUCTOR (decl) | DECL_STATIC_DESTRUCTOR (decl) << 1 | DECL_ARTIFICIAL (decl) << 2
	 | DECL_DECLARED_INLINE_P (decl) << 3 | DECL_CXX_CONSTRUCTOR_P (decl) << 4 | DECL_CXX_DESTRUCTOR_P (decl) << 5
	 | DECL_NO_LIMIT_STACK (decl) << 6 | DECL_STATIC_CHAIN (decl) << 7 | DECL_BUILT_IN_CLASS (decl) << 8
	 | DECL_IS_REPLACEABLE_OPERATOR (decl) << 11 | (unsigned) FUNCTION_DECL_DECL_TYPE (decl) << 12);
  if (DECL_STATIC_CONSTRUCTOR (decl))
    h.add (decl_init_priority_lookup (decl));
  if (DECL_STATIC_DESTRUCTOR (decl))
    h.add (decl_fini_priority_lookup (decl));
  h.add (node->frequency | node->only_called_at_startup << 4 | node->only_called_at_exit << 5 | node->local << 6
	 | node->calls_comdat_local << 7 | node->nonfreeing_fn << 8 | node->can_change_signature << 9
	 | node->merged_comdat << 10 | node->icf_merged << 11 | node->split_part << 12
	 | node->parallelized_function << 13 | node->must_remain_in_tu_body << 14);
  h.add (node->tp_first_run);
  count_key (h, node->count);
  end_part ();
  other_names (*this, node);
  end_part ();
  for (tree p = DECL_ARGUMENTS (decl); p; p = DECL_CHAIN (p))
    tree_1 (p);
  tree_1 (DECL_RESULT (decl));
  tree_1 (f->static_chain_decl);
  if (DECL_FUNCTION_PERSONALITY (decl))
    h.text (name_of (DECL_FUNCTION_PERSONALITY (decl)));

  /* What is known about the parameters.  */
  if (ipcp_transformation *t = ipcp_get_transformation_summary (node))
    {
      for (tree p = DECL_ARGUMENTS (decl); p; p = DECL_CHAIN (p))
	{
	  tree value;
	  widest_int mask;
	  if (ipcp_get_parm_bits (p, &value, &mask))
	    {
	      tree_1 (value);
	      wide_int m = wide_int::from (mask, TYPE_PRECISION (TREE_TYPE (p)), TYPE_SIGN (TREE_TYPE (p)));
	      wide (m);
	    }
	  else
	    h.add (51);
	}
      if (t->m_agg_values)
	for (const ipa_argagg_value &v : *t->m_agg_values)
	  h.add (v.unit_offset | (uint64_t) v.index << 32 | (uint64_t) v.by_ref << 60 | (uint64_t) v.killed << 61),
	    tree_1 (v.value);
    }

  end_part ();
  h.add (f->curr_properties);
  h.add (f->va_list_gpr_size | f->va_list_fpr_size << 8 | f->calls_setjmp << 16 | f->calls_alloca << 17
	 | f->calls_eh_return << 18 | f->has_nonlocal_label << 19 | f->has_forced_label_in_static << 20 | f->stdarg << 21
	 | f->after_inlining << 22 | f->can_throw_non_call_exceptions << 23 | f->can_delete_dead_exceptions << 24
	 | f->returns_struct << 25 | f->returns_pcc_struct << 26 | f->has_local_explicit_reg_vars << 27
	 | f->is_thunk << 28 | f->has_force_vectorize_loops << 29 | f->has_simduid_loops << 30);
  h.add (f->tail_call_marked | f->has_musttail << 1 | f->has_unroll << 2 | f->coroutine_component << 3
	 | f->assume_function << 4 | f->always_inline_functions_inlined << 5);
  if (f->has_nonlocal_label || f->has_forced_label_in_static || f->nonlocal_goto_save_area || f->is_thunk
      || f->assume_function || f->has_omp_target || f->value_histograms || f->has_simduid_loops)
    fail ("a function of an unusual form");

  if (trace)
    fprintf (trace, "%x function: properties %x, clique %d, bits %x, names %d\n", (unsigned) h.a, f->curr_properties,
	     f->last_clique, (unsigned) f->calls_alloca | f->can_delete_dead_exceptions << 1 | f->has_unroll << 2
	     | f->always_inline_functions_inlined << 3 | f->after_inlining << 4 | f->calls_setjmp << 5
	     | f->can_throw_non_call_exceptions << 6 | f->returns_struct << 7 | f->tail_call_marked << 8,
	     f->gimple_df ? (int) num_ssa_names : 0);
  end_part ();
  h.add (f->gimple_df ? num_ssa_names : 0);
  end_part ();
  unsigned i;
  tree var;
  FOR_EACH_LOCAL_DECL (f, i, var)
    tree_1 (var);

  end_part ();
  basic_block bb;
  FOR_ALL_BB_FN (bb, f)
    {
      h.add (bb->index);
      h.add (bb->flags & ~BB_VISITED);
      count_key (h, bb->count);
      h.add (bb->loop_father ? bb->loop_father->num : -1);
      if (trace)
	fprintf (trace, "%x block %d\n", (unsigned) h.a, bb->index);
      for (int phis = 1; phis >= 0; phis--)
	for (gimple_stmt_iterator g = phis ? gsi_start_phis (bb) : gsi_start_bb (bb); !gsi_end_p (g); gsi_next (&g))
	  {
	    statement (gsi_stmt (g));
	    if (trace)
	      fprintf (trace, "%x ", (unsigned) h.a), print_gimple_stmt (trace, gsi_stmt (g), 0);
	  }
      h.add (61);
      edge e;
      edge_iterator ei;
      FOR_EACH_EDGE (e, ei, bb->succs)
	{
	  h.add (e->dest->index | (uint64_t) e->dest_idx << 32);
	  h.add (e->flags);
	  h.add (e->probability.initialized_p () ? e->probability.to_reg_br_prob_note () : -1);
	}
    }

  end_part ();
  if (loops *l = loops_for_fn (f))
    {
      h.add (l->state);
      for (class loop *p : *l->larray)
	if (p)
	  {
	    h.add (p->num);
	    h.add (p->header ? p->header->index : -1), h.add (p->latch ? p->latch->index : -1);
	    h.add (loop_outer (p) ? loop_outer (p)->num : -1);
	    h.add (p->any_upper_bound | p->any_likely_upper_bound << 1 | p->any_estimate << 2 | p->can_be_parallel << 3
		   | p->warned_aggressive_loop_optimizations << 4 | p->dont_vectorize << 5 | p->force_vectorize << 6
		   | p->in_oacc_kernels_region << 7 | p->finite_p << 8);
	    if (p->any_upper_bound)
	      wide (p->nb_iterations_upper_bound);
	    if (p->any_likely_upper_bound)
	      wide (p->nb_iterations_likely_upper_bound);
	    if (p->any_estimate)
	      wide (p->nb_iterations_estimate);
	    h.add (p->unroll), h.add (p->safelen), h.add (p->simdlen), clique (p->owned_clique);
	    h.add (p->constraints), h.add (p->estimate_state), h.add (p->orig_loop_num);
	    if (p->simduid || p->nb_iterations)
	      tree_1 (p->simduid), tree_1 (p->nb_iterations);
	  }
    }

  end_part ();
  if (eh_status *s = f->eh)
    {
      if (s->region_array)
	for (eh_region r : *s->region_array)
	  if (r)
	    {
	      h.add (r->index | r->type << 24), h.add (r->outer ? r->outer->index : 0);
	      h.add (r->use_cxa_end_cleanup);
	      if (r->type == ERT_TRY)
		for (eh_catch c = r->u.eh_try.first_catch; c; c = c->next_catch)
		  h.add (71), list (c->type_list), list (c->filter_list), tree_1 (c->label);
	      else if (r->type == ERT_ALLOWED_EXCEPTIONS)
		list (r->u.allowed.type_list), h.add (r->u.allowed.filter), tree_1 (r->u.allowed.label);
	      else if (r->type == ERT_MUST_NOT_THROW)
		tree_1 (r->u.must_not_throw.failure_decl);
	    }
      if (s->lp_array)
	for (eh_landing_pad p : *s->lp_array)
	  if (p)
	    h.add (p->index), h.add (p->region ? p->region->index : 0), tree_1 (p->post_landing_pad);
      if (vec_safe_length (s->ttype_data))
	fail ("exception data");
    }

  end_part ();
  for (unsigned k = 0; k < values.length (); k++)
    tree_1 (values[k]);
  for (pt_solution *p : points)
    {
      solution (*p);
      if (trace)
	fprintf (trace, "%x points to\n", (unsigned) h.a);
    }
}

key128
options_key ()
{
  hasher h;
  h.bytes (executable_checksum, 16);
  for (unsigned i = 1; i < save_decoded_options_count; i++)
    switch (save_decoded_options[i].opt_index)
      {
      case OPT_o:
      case OPT_SPECIAL_input_file:
      case OPT_dumpbase:
      case OPT_dumpdir:
      case OPT_dumpbase_ext:
      case OPT_MD:
      case OPT_MMD:
      case OPT_MF:
      case OPT_MT:
      case OPT_MQ:
	break;
      default:
	h.text (save_decoded_options[i].orig_option_with_args_text);
      }
  return h.key ();
}

uint32_t
flags_after (cgraph_node *n)
{
  tree d = n->decl;
  return DECL_IS_MALLOC (d) << 5 | n->nonfreeing_fn << 6 | TREE_NOTHROW (d) | TREE_READONLY (d) << 1 | DECL_PURE_P (d) << 2 | DECL_LOOPING_CONST_OR_PURE_P (d) << 3
	 | TREE_THIS_VOLATILE (d) << 4;
}

/* Calls DO (START, END) for each word of the code that can name a symbol, and LABEL (START) for each label of GCC.  */
template<typename D, typename L>
void
words (const char *p, const char *end, D &&word, L &&label)
{
  bool quoted = false, first = true;
  while (p < end)
    {
      const char c = *p;
      if (c == '\n')
	quoted = false, first = true, p++;
      else if (quoted)
	{
	  if (c == '\\' && p + 1 < end && p[1] != '\n')
	    p++;
	  else if (c == '"')
	    quoted = false;
	  p++;
	}
      else if (c == '"')
	quoted = true, p++;
      else if (is_word (c))
	{
	  const char *start = p;
	  while (p < end && is_word (*p))
	    p++;
	  if (*start == '$')
	    start++;
	  if (start + 1 < p && start[0] == '.' && start[1] == 'L')
	    label (start, p);
	  else if (start < p && !ISDIGIT (*start) && (!first || (p < end && *p == ':')))
	    word (start, p);
	  first = false;
	}
      else
	{
	  if ((c == '%' || c == '@') && !first)
	    for (p++; p < end && is_word (*p);)
	      p++;
	  else
	    p++;
	}
    }
}

symtab_node *
symbol_for (const char *name, size_t length)
{
  if (tree id = maybe_get_identifier (std::string (name, length).c_str ()))
    if (symtab_node *n = symtab_node::get_for_asmname (id))
      return n;
  return NULL;
}

/* Code of an earlier compiler refers to N.  */
void
refer (symtab_node *n)
{
  tree decl = n->decl;
  if (TREE_CODE (decl) == VAR_DECL && DECL_HARD_REGISTER (decl))
    return;
  DECL_RTL (decl);
  mark_referenced (DECL_ASSEMBLER_NAME (decl));
  assemble_external (decl);
}

const char indirect[] = "DW.ref.";

typedef vec<std::pair<std::string, std::string>> name_pairs;

/* If the word from S to E is an old name, appends to OUT what is from FROM to there and the new name.  */
void
rename_word (const char *s, const char *e, const name_pairs &names, std::string &out, const char *&from)
{
  for (auto &[was, is] : names)
    if (size_t (e - s) >= was.size () && !memcmp (s, was.data (), was.size ())
	&& (size_t (e - s) == was.size () || !strncmp (s + was.size (), ".cold", 5)))
      {
	out.append (from, s - from).append (is);
	from = s + was.size ();
	break;
      }
}

/* Writes the code with labels that no other function has.  NAMES: pairs of old and new names.  */
void
write_code (const char *code, size_t size, bool raw, const name_pairs &names)
{
  if (raw)
    {
      fwrite (code, 1, size, asm_out_file);
      return;
    }
  std::string out;
  out.reserve (size + size / 8);
  char prefix[24];
  const int length = snprintf (prefix, sizeof prefix, ".Lp%u_", ++pieces);
  const char *from = code;
  auto word = [&] (const char *s, const char *e) { rename_word (s, e, names, out, from); };
  auto label = [&] (const char *s, const char *e) {
    if (e - s > 6 && !memcmp (s, ".LDFCM", 6))
      return;
    out.append (from, s - from).append (prefix, length);
    from = s + 2;
  };
  if (names.length ())
    words (code, code + size, word, label);
  else
    words (code, code + size, [] (const char *, const char *) {}, label);
  out.append (from, code + size - from);
  fwrite (out.data (), 1, out.size (), asm_out_file);
}

/* The names in the list of an entry against those of today.  False if the lists do not fit.  */
bool
pair_names (const char *was, size_t was_size, const std::string &is, name_pairs &pairs)
{
  const char *a = was, *b = is.data (), *a_end = was + was_size, *b_end = b + is.size ();
  while (a < a_end && b < b_end)
    {
      if (strcmp (a, b))
	pairs.safe_push ({ a, b });
      a += strlen (a) + 1, b += strlen (b) + 1;
    }
  return a == a_end && b == b_end;
}

/* Uses the code of an earlier compiler for NODE.  */
bool
take (cgraph_node *node, entry *e)
{
  name_pairs pairs = vNULL;
  const char *names = (const char *) (e + 1), *symbols = names + e->names, *facts = symbols + e->symbols, *code = e->code_at ();
  if (!pair_names (names, e->names, now.names, pairs))
    return false;
  auto_vec<std::pair<symtab_node *, unsigned>> all;
  auto_vec<const char *> others;
  for (const char *s = symbols; s < facts; s += strlen (s) + 1)
    {
      if (startswith (s, indirect))
	{
	  others.safe_push (s + strlen (indirect));
	  continue;
	}
      /* A variable of this file has its alignment after a =, as the vectorizer can raise it.  */
      const char *equal = strchr (s, '=');
      std::string name (s, equal ? equal - s : strlen (s));
      for (auto &[was, is] : pairs)
	if (was == name)
	  {
	    name = is;
	    break;
	  }
      symtab_node *n = symbol_for (name.data (), name.size ());
      const unsigned align = equal ? atoi (equal + 1) : 0;
      if (!n || (align && !(VAR_P (n->decl) && n->definition))
	  || (align && align > DECL_ALIGN (n->decl) && !n->can_increase_alignment_p ()))
	{
	  pairs.release ();
	  return false;
	}
      all.safe_push ({ n, align });
    }
  for (auto &[n, align] : all)
    {
      if (align && align > DECL_ALIGN (n->decl))
	n->increase_alignment (align);
      refer (n);
    }
  for (const char *s : others)
    dw2_force_const_mem (gen_rtx_SYMBOL_REF (Pmode, IDENTIFIER_POINTER (get_identifier (s))), true);
  varasm_new_piece (true);
  write_code (code, e->code, false, pairs);
  pairs.release ();
  varasm_new_piece (true);

  tree d = node->decl;
  const bool constant = e->flags >> 1 & 1, pure = e->flags >> 2 & 1, looping = e->flags >> 3 & 1;
  if ((e->flags & 1) && !TREE_NOTHROW (d))
    node->set_nothrow_flag (true);
  if (constant && (!TREE_READONLY (d) || looping != DECL_LOOPING_CONST_OR_PURE_P (d)))
    node->set_const_flag (true, looping);
  else if (pure && (!DECL_PURE_P (d) || looping != DECL_LOOPING_CONST_OR_PURE_P (d)))
    node->set_pure_flag (true, looping);
  if ((e->flags >> 4 & 1) && !TREE_THIS_VOLATILE (d))
    node->set_noreturn_flag (true);
  if ((e->flags >> 5 & 1) && !DECL_IS_MALLOC (d))
    node->set_malloc_flag (true);
  node->nonfreeing_fn = e->flags >> 6 & 1;
  if (cgraph_rtl_info *i = cgraph_node::rtl_info (d))
    {
      i->preferred_incoming_stack_boundary = e->boundary;
      memcpy (&i->function_used_regs, e->registers, sizeof i->function_used_regs);
    }
  std::string words (facts, e->facts);
  use_facts (node, (const uint64_t *) words.data ());
  static const bool trace = getenv ("GCCPLUS_TRACE_REUSE");
  if (trace && !(late_key (node) == e->late))
    {
      std::string now = facts_of (node);
      fprintf (stderr, "other facts: %s", name_of (node->decl));
      for (size_t i = 0; i < words.size () || i < now.size (); i += 8)
	{
	  int64_t a = -99, b = -99;
	  if (i < words.size ())
	    memcpy (&a, words.data () + i, 8);
	  if (i < now.size ())
	    memcpy (&b, now.data () + i, 8);
	  if (a == b)
	    fprintf (stderr, " %x", (int) a);
	  else
	    fprintf (stderr, " %x/%x", (int) a, (int) b);
	}
      fprintf (stderr, "\n");
    }
  return true;
}

void
mark_written (cgraph_node *node)
{
  ipa_ref *ref;
  TREE_ASM_WRITTEN (node->decl) = 1;
  for (cgraph_edge *e = node->callers; e; e = e->next_caller)
    if (e->caller->thunk && !e->caller->inlined_to)
      mark_written (e->caller);
  FOR_EACH_ALIAS (node, ref)
    if (cgraph_node *a = dyn_cast<cgraph_node *> (ref->referring); !a->transparent_alias)
      mark_written (a);
}

entry *
find (const key128 &k)
{
  entry **e = old_entries ? old_entries->get (k.a > 1 ? k.a : 2) : NULL;
  return e && (*e)->key == k ? *e : NULL;
}

bool
begin (cgraph_node *node)
{
  now.known = false;
  now.raw = false;
  now.names.clear ();
  now.said = errorcount + warningcount + werrorcount;
  now.trampolines = trampolines_created;
  if (!pt_keys)
    {
      /* Before any function changes something.  */
      pt_keys = new hash_map<int_hash<unsigned, -1u, -2u>, key128>;
      varpool_node *v;
      FOR_EACH_VARIABLE (v)
	{
	  hasher h;
	  h.text (numbered (name_of (v->decl)) ? "." : name_of (v->decl));
	  pt_keys->put (DECL_PT_UID (v->decl), h.key ());
	  variable_key (v->decl);
	}
      cgraph_node *n;
      FOR_EACH_FUNCTION (n)
	if (!n->inlined_to)
	  function_key (n->decl);
    }
  timespec from, to;
  clock_gettime (CLOCK_THREAD_CPUTIME_ID, &from);
  {
    walker w;
    static const char *const show = getenv ("GCCPLUS_TRACE_BODY");
    if (show && !strcmp (show, name_of (node->decl)))
      w.trace = fopen (concat (path.c_str (), ".trace", NULL), "w");
    w.body (node);
    if (w.trace)
      fclose (w.trace);
    now.known = !w.bad && !w.raw;
    now.raw = w.raw;
    now.key = w.h.key ();
    now.names = w.names;
    static const bool trace = getenv ("GCCPLUS_TRACE_REUSE");
    if (trace)
      {
	fprintf (stderr, "key: %s %d", name_of (node->decl), now.known);
	for (int i = 0; i < w.part; i++)
	  fprintf (stderr, " %x", (unsigned) w.parts[i]);
	fprintf (stderr, " %x\n", (unsigned) now.key.a);
      }
  }
  clock_gettime (CLOCK_THREAD_CPUTIME_ID, &to);
  key_time += (to.tv_sec - from.tv_sec) * 1e3 + (to.tv_nsec - from.tv_nsec) / 1e6;
  if (!now.known)
    unknown++;
  entry *e = now.known ? find (now.key) : NULL;
  if (e && !check && take (node, e))
    {
      used->add (e);
      reused++;
      mark_written (node);
      free_dominance_info (CDI_DOMINATORS);
      free_dominance_info (CDI_POST_DOMINATORS);
      if (loops_for_fn (cfun))
	{
	  cfun->curr_properties &= ~PROP_loops;
	  loop_optimizer_finalize (cfun);
	}
      if (cfun->gimple_df)
	delete_tree_ssa (cfun);
      init_temp_slots ();
      free_after_parsing (cfun);
      free_after_compilation (cfun);
      return true;
    }
  compiled++;
  varasm_new_piece (true);
  app_disable ();
  file = asm_out_file;
  piece = NULL;
  asm_out_file = open_memstream (&piece, &piece_size);
  return false;
}

/* The code with numbers of labels that count from the first one, to compare it.  */
std::string
plain (const char *code, size_t size, const name_pairs &names)
{
  std::string out;
  hash_map<nofree_string_hash, int> numbers;
  const char *from = code;
  auto_vec<char *> all;
  words (code, code + size, [&] (const char *s, const char *e) { rename_word (s, e, names, out, from); }, [&] (const char *s, const char *e) {
    char *name = xstrndup (s, e - s);
    all.safe_push (name);
    bool there;
    int &n = numbers.get_or_insert (name, &there);
    if (!there)
      n = numbers.elements ();
    out.append (from, s - from).append (".L").append (std::to_string (n));
    from = e;
  });
  out.append (from, code + size - from);
  for (char *p : all)
    free (p);
  return out;
}

void
end (cgraph_node *node)
{
  if (!file)
    return;
  app_disable ();
  fclose (asm_out_file);
  asm_out_file = file;
  file = NULL;
  write_code (piece, piece_size, now.raw, vNULL);
  varasm_new_piece (true);
  late_keys->remove (node);
  tree before = current_function_decl;
  current_function_decl = node->decl;
  if (now.known && now.said == errorcount + warningcount + werrorcount
      && now.trampolines == trampolines_created && !memmem (piece, piece_size, ".LDFCM", 6))
    {
      entry e;
      memset (&e, 0, sizeof e);
      e.key = now.key;
      e.late = late_key (node);
      e.flags = flags_after (node);
      if (cgraph_rtl_info *i = cgraph_node::rtl_info (node->decl))
	{
	  e.boundary = i->preferred_incoming_stack_boundary;
	  static_assert (sizeof i->function_used_regs <= sizeof e.registers);
	  memcpy (e.registers, &i->function_used_regs, sizeof i->function_used_regs);
	}
      std::string symbols;
      hash_set<tree> seen;
      words (piece, piece + piece_size, [&] (const char *s, const char *t) {
	std::string name (s, t - s);
	tree id = maybe_get_identifier (name.c_str ());
	if (!id || seen.add (id))
	  return;
	symtab_node *n = startswith (name.c_str (), indirect) ? NULL : symtab_node::get_for_asmname (id);
	if (!n && !startswith (name.c_str (), indirect))
	  return;
	symbols += name;
	if (n && VAR_P (n->decl) && n->definition)
	  symbols += '=', symbols += std::to_string (DECL_ALIGN (n->decl));
	symbols += '\0';
      }, [] (const char *, const char *) {});
      const std::string facts = facts_of (node);
      e.names = now.names.size (), e.symbols = symbols.size (), e.facts = facts.size (), e.code = piece_size;
      if (check)
	if (entry *o = find (now.key))
	  {
	    used->add (o);
	    reused++;
	    const char *code = o->code_at ();
	    name_pairs pairs = vNULL;
	    const bool fit = pair_names ((const char *) (o + 1), o->names, now.names, pairs);
	    if (std::string a = plain (code, o->code, pairs), b = plain (piece, piece_size, vNULL); a != b || !fit)
	      {
		fprintf (stderr, "gccplus: other code for the same key: %s\n", name_of (node->decl));
		if (const char *dir = getenv ("GCCPLUS_CHECK_REUSE"); dir && *dir == '/')
		  {
		    static int n = 0;
		    for (int k = 0; k < 2; k++)
		      {
			char at[400];
			snprintf (at, sizeof at, "%s/%d.%d.%d.s", dir, (int) getpid (), n, k);
			if (FILE *f = fopen (at, "w"))
			  fwrite ((k ? b : a).data (), 1, (k ? b : a).size (), f), fclose (f);
		      }
		    n++;
		  }
	      }
	    current_function_decl = before;
	    free (piece);
	    return;
	  }
      const size_t at = made.size ();
      made.append ((const char *) &e, sizeof e).append (now.names).append (symbols).append (facts).append (piece, piece_size);
      made.resize (at + e.size ());
    }
  current_function_decl = before;
  free (piece);
}

} // anonymous namespace

/* After the last function.  */
static void
functions_done (void)
{
  if (!on)
    return;
  varasm_new_piece (false);
  /* The functions have their own copies of constants.  */
  varpool_node *v;
  FOR_EACH_VARIABLE (v)
    if (DECL_IN_CONSTANT_POOL (v->decl))
      {
	bool data = false;
	ipa_ref *ref;
	for (unsigned i = 0; !data && v->iterate_referring (i, ref); i++)
	  data = is_a<varpool_node *> (ref->referring);
	if (!data)
	  TREE_ASM_WRITTEN (v->decl) = 1;
      }
}

static key128 options_now;

static int
said (void)
{
  return errorcount + warningcount + werrorcount;
}

/* Before the optimizations.  */
static void
start (void)
{
  static bool done = false;
  if (std::exchange (done, true))
    return;
  if (!optimize || debug_info_level > DINFO_LEVEL_NONE || flag_generate_lto || flag_sanitize || flag_section_anchors
      || flag_verbose_asm || profile_flag || flag_branch_probabilities || flag_profile_values || flag_checking
      || profile_arc_flag || flag_split_stack || flag_stack_usage || !dwarf2out_do_cfi_asm () || flag_ipa_pta
      || flag_openmp || flag_openacc || time_report || mem_report || getenv ("GCCPLUS_NO_REUSE"))
    return;
  for (unsigned i = 1; i < save_decoded_options_count; i++)
    if (const char *s = save_decoded_options[i].orig_option_with_args_text; s && (startswith (s, "-fdump-") || startswith (s, "-fopt-info") || startswith (s, "-mindirect-branch")
								  || startswith (s, "-mfunction-return") || startswith (s, "-mharden-sls")))
      return;
  on = true;
  check = resident_test_switch ("GCCPLUS_CHECK_REUSE");
  options_now = options_key ();
  late_keys = new hash_map<cgraph_node *, key128>;
  type_keys = new tree_keys, variable_keys = new tree_keys, field_keys = new tree_keys, function_keys = new tree_keys;
}

/* A key for all of the file as it is before the optimizations.  False if something in it is unknown here.  */
bool
resident_reuse_unit (uint64_t *key, int *warnings)
{
  start ();
  if (!on)
    return false;
  whole_unit = true;
  unit_names = new hash_map<tree, unsigned>;
  hasher all;
  all.add (options_now);
  bool bad = false;
  auto common = [&] (walker &w, symtab_node *n) {
    w.h.add (n->force_output | n->forced_by_abi << 1 | n->address_taken << 2 | n->no_reorder << 3 | n->ref_by_asm << 4
	     | n->alias << 5 | n->transparent_alias << 6 | n->weakref << 7 | n->symver << 8);
    w.name (n->decl, name_of (n->decl));
    w.symbol (n, n->decl);
    if (n->alias)
      if (symtab_node *t = n->analyzed ? n->get_alias_target () : NULL)
	w.name (t->decl, name_of (t->decl));
      else if (tree t = n->alias_target)
	w.h.text (IDENTIFIER_POINTER (DECL_P (t) ? DECL_ASSEMBLER_NAME (t) : t));
  };
  cgraph_node *n;
  FOR_EACH_FUNCTION (n)
    if (!bad && n->definition && (n->analyzed || n->alias))
      {
	walker w;
	common (w, n);
	if (n->thunk)
	  {
	    w.h.add (function_key (n->decl));
	    if (thunk_info *i = thunk_info::get (n))
	      w.h.add (i->fixed_offset), w.h.add (i->virtual_value), w.h.add (i->indirect_offset),
		w.h.add (i->this_adjusting | i->virtual_offset_p << 1);
	    if (n->callees)
	      w.name (n->callees->callee->decl, name_of (n->callees->callee->decl));
	  }
	else if (!n->alias)
	  {
	    function *f = DECL_STRUCT_FUNCTION (n->decl);
	    if (!f || !f->cfg)
	      w.fail ("a function without blocks");
	    else
	      {
		push_cfun (f);
		tree before = current_function_decl;
		current_function_decl = n->decl;
		w.body (n);
		current_function_decl = before;
		pop_cfun ();
	      }
	  }
	bad = w.bad;
	all.add (w.h.key ());
      }
  varpool_node *v;
  FOR_EACH_VARIABLE (v)
    if (!bad && v->definition && (v->analyzed || v->alias))
      {
	walker w;
	w.in_function = false;
	common (w, v);
	w.variable (v->decl);
	if (tree init = DECL_INITIAL (v->decl))
	  if (init == error_mark_node)
	    w.h.add (91);
	  else
	    w.tree_1 (init);
	bad = w.bad;
	all.add (w.h.key ());
      }
  for (asm_node *a = symtab->first_asm_symbol (); a && !bad; a = safe_as_a<asm_node *> (a->next))
    if (TREE_CODE (a->asm_str) == STRING_CST)
      all.bytes (TREE_STRING_POINTER (a->asm_str), TREE_STRING_LENGTH (a->asm_str));
    else
      bad = true;
  whole_unit = false;
  delete unit_names;
  /* The optimizations change these.  */
  variable_keys->empty (), function_keys->empty ();
  key[0] = all.a, key[1] = all.b;
  *warnings = said ();
  return !bad;
}

/* Before the first function gets to its passes.  PLACE is for the file with the code.  */
void
resident_reuse_init (const char *place)
{
  if (getenv ("GCCPLUS_TRACE_REUSE"))
    {
      cgraph_node *n;
      FOR_EACH_FUNCTION (n)
	if (n->definition || n->inlined_to)
	  {
	    ipa_size_summary *s = ipa_size_summaries ? ipa_size_summaries->get (n) : NULL;
	    fprintf (stderr, "inline: %s in %s, size %d\n", name_of (n->decl), n->inlined_to ? name_of (n->inlined_to->decl) : "-",
		     s ? s->self_size : -1);
	  }
    }
  start ();
  if (!on)
    return;
  path = place;
  file_head head = { "gccfun7", options_now };
  made.assign ((const char *) &head, sizeof head);
  used = new hash_set<entry *>;
  int fd = open (place, O_RDONLY | O_CLOEXEC);
  struct stat s;
  if (fd >= 0 && !fstat (fd, &s) && s.st_size > (off_t) sizeof head)
    {
      old_text = (char *) mmap (NULL, s.st_size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, fd, 0);
      old_size = s.st_size;
      if (old_text != MAP_FAILED && !memcmp (old_text, &head, sizeof head))
	{
	  old_entries = new hash_map<int_hash<uint64_t, 0, 1>, entry *>;
	  for (size_t at = sizeof head; at + sizeof (entry) <= old_size;)
	    {
	      entry *e = (entry *) (old_text + at);
	      if (e->size () > old_size - at)
		break;
	      old_entries->put (e->key.a > 1 ? e->key.a : 2, e);
	      at += e->size ();
	    }
	}
    }
  if (fd >= 0)
    close (fd);
  function_begin_hook = begin;
  function_end_hook = end;
  functions_done_hook = functions_done;
}

/* Writes the file for the next compiler.  */
void
resident_reuse_finish (void)
{
  if (!on || path.empty () || seen_error ())
    return;
  if (getenv ("GCCPLUS_TIMES"))
    fprintf (stderr, "functions: %d as before, %d compiled, %d without a key; keys %.0f ms\n", reused, compiled, unknown, key_time);
  if (old_entries && !compiled)
    return; /* it has all of them */
  char name[32];
  snprintf (name, sizeof name, ".%d", (int) getpid ());
  const std::string temporary = path + name;
  FILE *f = fopen (temporary.c_str (), "w");
  if (!f)
    return;
  fwrite (made.data (), 1, made.size (), f);
  if (old_entries)
    for (auto [k, e] : *old_entries)
      {
	const bool use = used->contains (e);
	if (!use && e->age >= 2)
	  continue;
	entry copy = *e;
	copy.age = use ? 0 : e->age + 1;
	fwrite (&copy, 1, sizeof copy, f);
	fwrite (e + 1, 1, e->size () - sizeof copy, f);
      }
  if (fclose (f) || rename (temporary.c_str (), path.c_str ()))
    unlink (temporary.c_str ());
}
