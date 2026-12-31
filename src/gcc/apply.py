"""Adds the hooks of resident.cc to a GCC 16.2 source tree. Usage: apply.py TREE"""
import pathlib, shutil, sys
tree, here = pathlib.Path(sys.argv[1]), pathlib.Path(__file__).parent


def edit(name, *pairs):
    path = tree / name
    text = path.read_text(encoding='utf-8', errors='surrogateescape')
    for old, new in pairs:
        if text.count(old) != 1:
            sys.exit(f'{name}: {text.count(old)} matches of {old[:70]!r}')
        text = text.replace(old, new)
    with open(path, 'w', newline='\n', encoding='utf-8', errors='surrogateescape') as f:
        f.write(text)


for f in ('resident.cc', 'resident.h', 'resident-memory.cc'):
    shutil.copy(here / f, tree / 'gcc/cp' / f)
edit('gcc/cp/Make-lang.in', ('\tcp/reflect.o cp/rtti.o \\\n', '\tcp/reflect.o cp/resident.o cp/resident-memory.o cp/rtti.o \\\n'))
edit('gcc/cp/parser.cc',
     ('/* The parser.  */\nstatic cp_parser *cp_parser_new (cp_lexer *);\n',
      '#include "resident.h"\n\nextern int cpp_open_braces;\nextern unsigned cpp_outer_block;\n\n/* The parser.  */\nstatic cp_parser *cp_parser_new (cp_lexer *);\nstatic cp_lexer *cp_lexer_fill (cp_lexer *);\nstatic void cp_parser_new_bodies (cp_parser *);\n'),
     ('  cp_token token;\n\n  /* It\'s possible that parsing the first pragma will load a PCH file,',
      '  cp_token token;\n\n  resident_init ();\n\n  /* It\'s possible that parsing the first pragma will load a PCH file,'),
     ('  cp_token *tok = lexer->buffer->quick_push (token);\n\n  uintptr_t filter = 0;\n  if (modules_p ())\n    filter = module_token_cdtor (parse_in, filter);\n',
      '  lexer->buffer->quick_push (token);\n'),
     ('  the_parser = cp_parser_new (lexer);\n\n  unsigned raw_data_tokens = 0;',
      '''  the_parser = cp_parser_new (lexer);
  return cp_lexer_fill (lexer);
}

/* Read tokens after the first one, up to the end of the file or of a layer.  */

static cp_lexer *
cp_lexer_fill (cp_lexer *lexer)
{
  cp_token *tok = &lexer->buffer->last ();
  uintptr_t filter = 0;
  if (modules_p ())
    filter = module_token_cdtor (parse_in, filter);

  unsigned raw_data_tokens = 0;'''),
     ('''      if (tok->type == CPP_PRAGMA_EOL)
	cp_lexer_handle_early_pragma (lexer);

      tok = vec_safe_push (lexer->buffer, cp_token ());
''', '''      if (tok->type == CPP_PRAGMA_EOL)
	cp_lexer_handle_early_pragma (lexer);

      if (tok->type == CPP_OPEN_BRACE && !cpp_open_braces++)
	cpp_outer_block++;
      else if (tok->type == CPP_CLOSE_BRACE && cpp_open_braces)
	cpp_open_braces--;
      tok = vec_safe_push (lexer->buffer, cp_token ());
      if (resident_at_step)
	{
	  tok->type = CPP_EOF;
	  tok->keyword = RID_MAX;
	  tok->location = tok[-1].location;
	  break;
	}
'''),
     ('''      if (token->type == CPP_EOF)
	break;

      if (modules_p ())
	{
	  /* Top-level module''', '''      if (token->type == CPP_EOF)
	{
	  if (!resident_step ())
	    break;
	  /* Later code can still refer to the old tokens.  */
	  override_libcpp_locations = false;
	  cp_lexer *lexer = parser->lexer;
	  lexer->buffer = NULL;
	  lexer->next_token = lexer->last_token = NULL;
	  vec_alloc (lexer->buffer, CP_LEXER_BUFFER_SIZE);
	  cp_lexer_get_preprocessor_token (C_LEX_STRING_NO_JOIN,
					   lexer->buffer->quick_push (cp_token ()));
	  cp_lexer_fill (lexer);
	  if (resident_has_bodies ())
	    cp_parser_new_bodies (parser);
	  continue;
	}

      if (modules_p ())
	{
	  /* Top-level module'''))
edit('gcc/toplev.cc',
     ('      asm_out_file = NULL;\n    }\n', '      asm_out_file = NULL;\n    }\n  if (compiled_hook)\n    compiled_hook ();\n'),
     ('static void\nfinalize ()\n', '/* Called when all code is written.  */\nvoid (*compiled_hook) (void);\n\nstatic void\nfinalize ()\n'))
edit('gcc/cgraphunit.cc',
     ('static void\nanalyze_functions (bool first_time)\n{',
      '/* Whether another file of the program emits a function that this one uses.  */\nbool (*symtab_elsewhere_hook) (symtab_node *);\n\nstatic void\nanalyze_functions (bool first_time)\n{'),
     ('		if (edge->callee->definition\n		    && (!DECL_EXTERNAL (edge->callee->decl)\n',
      '		if (!(symtab_elsewhere_hook && symtab_elsewhere_hook (edge->callee))\n		    && edge->callee->definition\n		    && (!DECL_EXTERNAL (edge->callee->decl)\n'),
     ('	    if (ref->referred->definition\n		&& (!DECL_EXTERNAL (ref->referred->decl)\n',
      '	    if (!(symtab_elsewhere_hook && symtab_elsewhere_hook (ref->referred))\n		&& ref->referred->definition\n		&& (!DECL_EXTERNAL (ref->referred->decl)\n'))
edit('gcc/cgraphunit.cc',
     ('  bitmap_obstack_release (NULL);\n  mark_functions_to_output ();\n', '  bitmap_obstack_release (NULL);\n  if (symtab_optimized_hook)\n    symtab_optimized_hook ();\n  mark_functions_to_output ();\n'),
     ('bool (*symtab_elsewhere_hook) (symtab_node *);\n', 'bool (*symtab_elsewhere_hook) (symtab_node *);\n/* Called after all optimizations of the whole file.  */\nvoid (*symtab_optimized_hook) (void);\n'))
edit('gcc/ggc-page.cc',
     ('/* Allocate SIZE bytes of anonymous memory, preferably near PREF,\n', '''/* In a process that forks, memory comes from large pages.  A new process leaves the rest of its parent's pages alone, as
   each page that it writes to would be a copy.  */
static char *large_next, *large_end;
static bool use_large;
static const size_t large_page = 2 << 20;
static unsigned long started_orders[2];	/* that have a page of this process, by bit */

void
ggc_start_process (void)
{
  use_large = true;
  large_next = (char *) (((uintptr_t) large_next + large_page - 1) & -large_page);
  if (large_next > large_end)
    large_next = large_end;
#ifdef USING_MALLOC_PAGE_GROUPS
#error "needs mmap"
#endif
  for (int i = 0; i < num_free_list; i++)
    G.free_lists[i].free_pages = NULL;
  started_orders[0] = started_orders[1] = 0;
}

static char *
alloc_large (size_t size)
{
  if (!use_large || size > 8 * large_page)
    return NULL;
  if ((size_t) (large_end - large_next) < size)
    {
      const size_t room = 16 * large_page;
      char *p = (char *) mmap (NULL, room + large_page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (p == (char *) MAP_FAILED)
	return NULL;
      large_next = (char *) (((uintptr_t) p + large_page - 1) & -large_page);
      large_end = large_next + room;
      madvise (large_next, room, MADV_HUGEPAGE);
    }
  char *p = large_next;
  large_next += size;
  return p;
}

/* Allocate SIZE bytes of anonymous memory, preferably near PREF,
'''),
     ('alloc_anon (char *pref ATTRIBUTE_UNUSED, size_t size, bool check)\n{\n', '''alloc_anon (char *pref ATTRIBUTE_UNUSED, size_t size, bool check)
{
  if (char *p = alloc_large (size))
    {
      G.bytes_mapped += size;
      return p;
    }
'''),
     ('  if (entry == NULL || entry->num_free_objects == 0)\n    {\n      struct page_entry *new_entry;\n', '''  if (entry == NULL || entry->num_free_objects == 0
      || (use_large && !(started_orders[order / 64] >> (order % 64) & 1)))
    {
      struct page_entry *new_entry;
      if (use_large)
	started_orders[order / 64] |= 1ul << (order % 64);
'''))
edit('gcc/except.cc', ('  if (crtl->nothrow\n      && (cgraph_node::get', '  /* The server replaces functions one by one, so that callers must not rely on this.  */\n  extern void (*compiled_hook) (void);\n  if (crtl->nothrow && !(compiled_hook && !optimize)\n      && (cgraph_node::get'))
edit('libcpp/files.cc',
     ('search_path_head (cpp_reader *pfile, const char *fname, int angle_brackets,\n\t\t  enum include_type type, bool suppress_diagnostic)\n{\n',
      'search_path_head (cpp_reader *pfile, const char *fname, int angle_brackets,\n\t\t  enum include_type type, bool suppress_diagnostic)\n{\n  /* Set below.  */\n  extern void (*cpp_included_hook) (const char *from, const char *to);\n'),
     ('bool\n_cpp_stack_include (cpp_reader *pfile,', '''/* Called for each #include, also if the file is not read again.  */
void (*cpp_included_hook) (const char *from, const char *to);

/* A header can be included inside of extern "C" { } or a namespace, which
   changes what it declares.  The lexer counts the braces that are open, and the
   blocks that begin outside of all others.  */
int cpp_open_braces;
unsigned cpp_outer_block;

/* FILE is not read again.  That is wrong if the first time was in another block,
   maybe for another source file.  An error makes the server compile this one
   without shared headers.  The headers of the system and of GCC say
   extern "C" themselves.  */
static void
check_block (cpp_reader *pfile, _cpp_file *file)
{
  const unsigned block = cpp_open_braces > 0 ? cpp_outer_block : 0;
  if (cpp_included_hook && file->path && file->block != block
      && !(pfile->buffer && pfile->buffer->sysp)
      && strncmp (file->path, "/usr/", 5)
      && !strstr (file->path, "/lib/gcc/") && !strstr (file->path, "/include/c++/"))
    cpp_error (pfile, CPP_DL_ERROR,
	       "%s was included before in another block", file->path);
}

/* Whether FILE was read before under another path and has nothing new.  An
   editor can have replaced it since: it is another inode then, with other text,
   but the server decides when a layer reads it again.  */
static bool
known_by_other_path (cpp_reader *pfile, _cpp_file *file, bool import)
{
  if (file->stack_count || file->err_no || !file->st.st_ino)
    return false;
  _cpp_file *found = NULL;
  char *real = NULL;
  for (_cpp_file *f = pfile->all_files; f && !found; f = f->next_file)
    {
      if (f == file || !f->stack_count)
	continue;
      if (f->st.st_ino == file->st.st_ino && f->st.st_dev == file->st.st_dev)
	found = f;
      else if (f->path && !filename_cmp (lbasename (f->path),
					 lbasename (file->path)))
	{
	  if (!real)
	    real = lrealpath (file->path);
	  char *other = lrealpath (f->path);
	  if (!filename_cmp (real, other))
	    found = f;
	  free (other);
	}
    }
  free (real);
  return found && is_known_idempotent_file (pfile, found, import);
}

bool\n_cpp_stack_include (cpp_reader *pfile,'''),
     ('  if (type == IT_DEFAULT && file == NULL)\n    return false;\n',
      '  if (type == IT_DEFAULT && file == NULL)\n    return false;\n  if (cpp_included_hook && file && file->path && pfile->buffer && pfile->buffer->file)\n    cpp_included_hook (pfile->buffer->file->path, file->path);\n'
      '  if (cpp_included_hook && file && type != IT_CMDLINE && known_by_other_path (pfile, file, type == IT_IMPORT))\n    {\n      check_block (pfile, file);\n      return false;\n    }\n'),
     ('  if (is_known_idempotent_file (pfile, file, type == IT_IMPORT))\n    return false;\n\n  /* Check C++ module include translation.  */\n', '  if (is_known_idempotent_file (pfile, file, type == IT_IMPORT))\n    {\n      check_block (pfile, file);\n      return false;\n    }\n  if (!file->stack_count)\n    file->block = cpp_open_braces > 0 ? cpp_outer_block : 0;\n\n  /* Check C++ module include translation.  */\n'),
     ('struct _cpp_file\n{\n', 'struct _cpp_file\n{\n  /* The block around the first #include, 0 if none.  */\n  unsigned block;\n\n'),
     ('  if (IS_ABSOLUTE_PATH (fname) || *fname == \'\\0\')\n    return &pfile->no_search_path;\n\n  /* pfile->buffer is NULL when',
      '  if (IS_ABSOLUTE_PATH (fname) || *fname == \'\\0\'\n      || (cpp_included_hook && type == IT_CMDLINE))\n    return &pfile->no_search_path;\n\n  /* pfile->buffer is NULL when'))
edit('gcc/cp/name-lookup.cc',
     ('#include "c-family/name-hint.h"\n', '#include "c-family/name-hint.h"\n#include "resident.h"\n'),
     ('			  bool suggest_misspellings)\n{\n  /* First, search', '			  bool suggest_misspellings)\n{\n  if (resident_active)\n    return name_hint ();\n  /* First, search'),
     ('  gcc_assert (TREE_CODE (name) == IDENTIFIER_NODE);\n\n  /* Look up function-like macros first;', '  gcc_assert (TREE_CODE (name) == IDENTIFIER_NODE);\n  if (resident_active)\n    return name_hint ();\n\n  /* Look up function-like macros first;'))
edit('gcc/cgraph.cc',
     ('  if (first_clone && !first_clone->inlined_to)\n    return first_clone;\n\n  cgraph_node *node = cgraph_node::create (decl);\n', '  if (first_clone && first_clone->previous == first_clone)\n    symtab_wake_1 (first_clone);\n  if (first_clone && !first_clone->inlined_to)\n    return first_clone;\n\n  cgraph_node *node = cgraph_node::create (decl);\n'),
     ('cgraph_node *\ncgraph_node::get_create (tree decl)\n', 'extern void symtab_wake_1 (symtab_node *);\n\ncgraph_node *\ncgraph_node::get_create (tree decl)\n'),
     ('			   bool indir_unknown_callee, bool cloning_p)\n{\n', '			   bool indir_unknown_callee, bool cloning_p)\n{\n  extern void symtab_wake_1 (symtab_node *);\n  if (callee && callee->previous == callee)\n    symtab_wake_1 (callee);\n'))
edit('gcc/symtab.cc',
     ('  symtab->unregister (this);\n', '  extern void symtab_wake_1 (symtab_node *);\n  if (previous == this)\n    symtab_wake_1 (this);\n  symtab->unregister (this);\n'),
     ('symtab_node::create_reference (symtab_node *referred_node,\n			       enum ipa_ref_use use_type, gimple *stmt)\n{\n', 'symtab_node::create_reference (symtab_node *referred_node,\n			       enum ipa_ref_use use_type, gimple *stmt)\n{\n  extern void symtab_wake_1 (symtab_node *);\n  if (referred_node->previous == referred_node)\n    symtab_wake_1 (referred_node);\n'))
edit('gcc/varpool.cc',
     ('  gcc_checking_assert (VAR_P (decl));\n  if (node)\n    return node;\n', '  gcc_checking_assert (VAR_P (decl));\n  extern void symtab_wake_1 (symtab_node *);\n  if (node && node->previous == node)\n    symtab_wake_1 (node);\n  if (node)\n    return node;\n'))
edit('gcc/cp/pt.cc',
     ('#include "gcc-rich-location.h"\n', '#include "gcc-rich-location.h"\n#include "resident.h"\n'),
     ('	DECL_EXTERNAL (result) = 0;\n    }\n\n  /* If EXTERN_P,', '	{\n	  DECL_EXTERNAL (result) = 0;\n	  resident_instantiated_before (result);\n	}\n    }\n\n  /* If EXTERN_P,'),
     ('	  bool complete = tinst_complete_p (tinst);\n', '	  bool complete = tinst_complete_p (tinst) || resident_skip (tinst->maybe_get_node ());\n'))
edit('gcc/cp/typeck.cc', ('#include "gimplify.h"\n', '#include "gimplify.h"\n#include "resident.h"\n'),
     ('      tree orig_class = DECL_CONTEXT (fn);\n      tree binfo = binfo_or_else (orig_class, fn_class);\n',
      '      tree orig_class = DECL_CONTEXT (fn);\n      tree binfo = binfo_or_else (orig_class, fn_class);\n      resident_member_slot (fn);\n'))
edit('gcc/cp/optimize.cc', ('static tree\ncdtor_comdat_group (', 'extern tree cdtor_comdat_group (tree, tree);\n\ntree\ncdtor_comdat_group ('))
edit('gcc/cp/decl2.cc',
     ('/* This routine is called at the end of compilation.\n',
      '''/* The work of c_parse_final_cleanups that is the same for every file with these headers.  A layer does it once for its
   functions.  Members of classes that are no templates keep their linkage open, as it can depend on where the key method
   is.  */

extern void symtab_sleep (void);
extern bool (*symtab_stays_awake) (tree);

static tree
find_ptrmem_r (tree *tp, int *, void *)
{
  return TREE_CODE (*tp) == PTRMEM_CST ? *tp : NULL_TREE;
}

/* lower_var_init has to find it.  */

static bool
has_ptrmem (tree decl)
{
  return DECL_INITIAL (decl)
	 && cp_walk_tree_without_duplicates (&DECL_INITIAL (decl), find_ptrmem_r, NULL);
}

/* The virtual tables of the layers with consteval functions.  Constant evaluation in the files still reads these entries,
   so clear_consteval_vfns gets them at the end of each file.  */

static vec<tree> layer_consteval_vtables;

void
resident_prepare_functions (void)
{
  symtab_stays_awake = has_ptrmem;
  symtab_node *node;
  /* The virtual tables that no key method decides about, which instantiates the functions in them.  */
  at_eof = 1;
  for (bool again = true; again;)
    {
      again = false;
      tree t;
      for (unsigned i = keyed_classes->length (); keyed_classes->iterate (--i, &t);)
	if ((CLASSTYPE_TEMPLATE_INSTANTIATION (t) ? !CLASSTYPE_EXPLICIT_INSTANTIATION (t)
	     : !CLASSTYPE_KEY_METHOD (t) && !CLASSTYPE_INTERFACE_KNOWN (t))
	    && maybe_emit_vtables (t, layer_consteval_vtables))
	  {
	    again = true;
	    keyed_classes->unordered_remove (i);
	  }
      if (again)
	instantiate_pending_templates (0);
    }
  symtab->process_same_body_aliases ();
  symtab->cpp_implicit_aliases_done = false; /* more can follow */
  FOR_EACH_SYMBOL (node)
    if (!is_a <varpool_node *> (node) || !DECL_HARD_REGISTER (node->decl))
      DECL_ASSEMBLER_NAME (node->decl);
  at_eof = 1;
  for (unsigned i = 0; i < vec_safe_length (deferred_fns); i++)
    {
      tree decl = (*deferred_fns)[i];
      if (!DECL_SAVED_TREE (decl) || !DECL_INITIAL (decl))
	continue;
      if (!DECL_INTERFACE_KNOWN (decl) && !DECL_TEMPLOID_INSTANTIATION (decl)
	  && !(DECL_DECLARED_INLINE_P (decl) && DECL_NONGNU_INLINE_P (decl) && TREE_PUBLIC (decl)))
	continue;
      import_export_decl (decl);
      if (TREE_ASM_WRITTEN (decl)) /* its clones have the code */
	continue;
      cgraph_node *n = cgraph_node::get_create (decl);
      /* Without a linkage so far, a template function has no thunks.  */
      if (n->definition)
	emit_associated_thunks (decl);
      if (DECL_NOT_REALLY_EXTERN (decl) && DECL_COMDAT (decl) && n->definition)
	{
	  if (n->cpp_implicit_alias)
	    n = n->get_alias_target ();
	  n->call_for_symbol_thunks_and_aliases (clear_decl_external, NULL, true);
	  if (n->same_comdat_group)
	    for (cgraph_node *next = dyn_cast<cgraph_node *> (n->same_comdat_group);
		 next && next != n; next = dyn_cast<cgraph_node *> (next->same_comdat_group))
	      next->call_for_symbol_thunks_and_aliases (clear_decl_external, NULL, true);
	}
    }
  /* What c_parse_final_cleanups has nothing left to do for goes from its lists.  */
  unsigned kept = 0;
  for (unsigned i = 0; i < vec_safe_length (deferred_fns); i++)
    {
      tree decl = (*deferred_fns)[i];
      cgraph_node *n = cgraph_node::get (decl);
      if (n && n->cpp_implicit_alias)
	n = n->get_alias_target ();
      if (!DECL_SAVED_TREE (decl) || !DECL_INITIAL (decl) || !DECL_INTERFACE_KNOWN (decl)
	  || !(TREE_ASM_WRITTEN (decl)
	       || (n && n->definition
		   && (DECL_REALLY_EXTERN (decl) || (!DECL_EXTERNAL (n->decl) && !DECL_EXTERNAL (decl))))))
	(*deferred_fns)[kept++] = decl;
    }
  vec_safe_truncate (deferred_fns, kept);
  kept = 0;
  for (unsigned i = 0; i < vec_safe_length (pending_statics); i++)
    {
      tree decl = (*pending_statics)[i];
      varpool_node *v = varpool_node::get (decl);
      /* A member that is only declared: its definition does not come by this list, except in templates.  */
      if (v && v->definition ? DECL_EXTERNAL (decl) || !DECL_SIZE (decl)
	  : !(DECL_IN_AGGR_P (decl) && !DECL_TEMPLATE_INFO (decl)))
	(*pending_statics)[kept++] = decl;
      else
	DECL_DEFER_OUTPUT (decl) = 0;
    }
  vec_safe_truncate (pending_statics, kept);
  /* The same for wrapup_namespace_globals.  */
  kept = 0;
  for (unsigned i = 0; i < vec_safe_length (static_decls); i++)
    {
      tree decl = (*static_decls)[i];
      varpool_node *v = VAR_P (decl) ? varpool_node::get (decl) : NULL;
      if (VAR_P (decl) && !(v && v->definition && DECL_SIZE (decl) && !DECL_EXTERNAL (decl)))
	(*static_decls)[kept++] = decl;
      else if (HAS_DECL_ASSEMBLER_NAME_P (decl))
	DECL_DEFER_OUTPUT (decl) = 0;
    }
  vec_safe_truncate (static_decls, kept);
  symtab_sleep ();
  at_eof = 2;
  process_and_check_pending_immediate_escalating_fns ();
  at_eof = 0;
}

/* This routine is called at the end of compilation.
'''),
     ('	      if (node->cpp_implicit_alias)\n		node = node->get_alias_target ();\n\n	      node->call_for_symbol_thunks_and_aliases (clear_decl_external,\n							NULL, true);\n',
      '	      if (node->cpp_implicit_alias)\n		node = node->get_alias_target ();\n\n	      if (resident_active && !DECL_EXTERNAL (decl) && !DECL_EXTERNAL (node->decl) && node->definition)\n		continue; /* done in resident_prepare_functions */\n	      node->call_for_symbol_thunks_and_aliases (clear_decl_external,\n							NULL, true);\n'))
edit('gcc/cp/decl2.cc',
     ('  clear_consteval_vfns (consteval_vtables);\n', '  clear_consteval_vfns (consteval_vtables);\n  clear_consteval_vfns (layer_consteval_vtables);\n'),
     ('	  if (consteval_only_p (decl)\n	      || var_finalized_p (decl)\n	      || DECL_REALLY_EXTERN (decl)\n	      /* Don\'t write it out if we haven\'t seen a definition.  */\n	      || DECL_IN_AGGR_P (decl))\n',
      '	  /* var_finalized_p makes an entry in the symbol table, which the debug\n	     information needs.  */\n	  if ((resident_active && debug_info_level == DINFO_LEVEL_NONE\n	       && (DECL_IN_AGGR_P (decl) || DECL_REALLY_EXTERN (decl)))\n	      || consteval_only_p (decl)\n	      || var_finalized_p (decl)\n	      || DECL_REALLY_EXTERN (decl)\n	      /* Don\'t write it out if we haven\'t seen a definition.  */\n	      || DECL_IN_AGGR_P (decl))\n'),
     ('#include "gcc-rich-location.h"\n', '#include "gcc-rich-location.h"\n#include "resident.h"\n'),
     ('      if (tree vars = prune_vars_needing_no_initialization (&static_aggregates))\n', '      resident_filter_init (&static_aggregates);\n      if (tree vars = prune_vars_needing_no_initialization (&static_aggregates))\n'),
     ('  tree vars = prune_vars_needing_no_initialization (&tls_aggregates);\n', '  resident_filter_init (&tls_aggregates);\n  tree vars = prune_vars_needing_no_initialization (&tls_aggregates);\n'))
edit('gcc/cgraphunit.cc',
     ('bool (*symtab_elsewhere_hook) (symtab_node *);\n', 'bool (*symtab_elsewhere_hook) (symtab_node *);\n/* Called before the first analysis.  */\nvoid (*symtab_prepare_hook) (void);\n'),
     ('  /* Analysis adds static variables that in turn adds references to new functions.\n', '  if (first_time && symtab_prepare_hook)\n    symtab_prepare_hook ();\n\n  /* Analysis adds static variables that in turn adds references to new functions.\n'),
     ('static void\nanalyze_functions (bool first_time)\n{', '''/* Whether nothing knows NODE, a function of a header that this file does not use.  */

static bool
unknown_function_p (symtab_node *node)
{
  cgraph_node *f = dyn_cast <cgraph_node *> (node);
  return f && !f->aux && !f->callers && !f->callees && !f->indirect_calls
	 && !f->clones && !f->clone_of && !f->ref_by_asm
	 && !f->num_references () && !f->referred_to_p ()
	 && !f->function_version () && !f->in_init_priority_hash
	 && !f->thunk && !f->alias;
}

/* Take the functions that nothing knows out of the list of symbols.  They
   are not written to, as each of these pages would be a copy of one that the
   compilers of all files share.  They stay in memory, and the declarations
   still know them.  */

static void
leave_unknown_functions (void)
{
  symtab_node *last = NULL, *next;
  for (symtab_node *node = symtab->first_symbol (); node; node = next)
    {
      next = safe_as_a <symtab_node *> (node->next);
      bool leave = unknown_function_p (node);
      if (leave && node->same_comdat_group)
	for (symtab_node *n = node->same_comdat_group; n != node && leave;
	     n = n->same_comdat_group)
	  leave = unknown_function_p (n);
      if (leave)
	{
	  symtab->cgraph_count--;
	  node->next = NULL;
	  node->previous = node; /* as if it slept */
	  continue;
	}
      if (node->previous != last)
	node->previous = last;
      if (!last)
	symtab->nodes = node;
      else if (last->next != node)
	last->next = node;
      last = node;
    }
  if (!last)
    symtab->nodes = NULL;
  else if (last->next)
    last->next = NULL;
}

/* Functions of headers that nothing knows sleep: a layer takes them out of the
   list of symbols once, so that no compiler walks over them.  The first one
   that wants to use such a function wakes it.  It points to itself.  */

static bool stay_asleep;
static auto_vec<symtab_node *> sleepers;

void
symtab_wake_1 (symtab_node *node)
{
  if (stay_asleep)
    {
      /* GCC removes functions that the analysis did not reach.  A later use
	 makes a new node, without a definition.  This one becomes the same.  */
      if (getenv ("GCCPLUS_LATE"))
	fprintf (stderr, "gccplus: late: %s\\n", node->dump_name ());
      node->remove_from_same_comdat_group ();
      if (cgraph_node *f = dyn_cast <cgraph_node *> (node))
	{
	  f->remove_all_referring ();
	  f->reset ();
	  f->alias = f->cpp_implicit_alias = false;
	}
    }
  node->previous = NULL;
  node->next = symtab->nodes;
  if (symtab->nodes)
    symtab->nodes->previous = node;
  symtab->nodes = node;
  if (is_a <cgraph_node *> (node))
    symtab->cgraph_count++;
  /* The table of assembler names lacks it if GCC made the table from the list
     in the meantime.  */
  if (symtab->assembler_name_hash && !node->previous_sharing_asm_name)
    if (tree name = DECL_ASSEMBLER_NAME (node->decl))
      {
	symtab_node **slot = symtab->assembler_name_hash->find_slot_with_hash
	  (name, asmname_hasher::hash (node), INSERT);
	if (*slot != node)
	  {
	    node->next_sharing_asm_name = *slot;
	    if (*slot)
	      (*slot)->previous_sharing_asm_name = node;
	    *slot = node;
	  }
      }
  if (stay_asleep)
    return;
  /* Its other names, and what is in the same COMDAT group.  */
  ipa_ref *ref;
  for (unsigned i = 0; node->iterate_reference (i, ref); i++)
    if (ref->referred->previous == ref->referred)
      symtab_wake_1 (ref->referred);
  for (unsigned i = 0; node->iterate_referring (i, ref); i++)
    if (ref->referring->previous == ref->referring)
      symtab_wake_1 (ref->referring);
  symtab_node *mate = node->same_comdat_group;
  if (mate && mate->previous == mate)
    symtab_wake_1 (mate);
}

/* NODE, the other names of its function, and what is in the same COMDAT group.
   False if one of them has to stay in the list.  */

static bool
collect_sleepers (symtab_node *node, auto_vec<symtab_node *> &all)
{
  all.truncate (0);
  all.safe_push (node);
  if (!node->definition)
    /* Only declared so far: whoever defines or uses it asks for its node.  */
    return !node->alias && !node->analyzed && !node->aux && !node->ref_by_asm
	   && !node->force_output && !node->same_comdat_group
	   && !node->num_references () && !node->referred_to_p ()
	   && !node->in_init_priority_hash
	   && unknown_function_p (node)
	   && !dyn_cast <cgraph_node *> (node)->dispatcher_function
	   && DECL_ASSEMBLER_NAME_SET_P (node->decl);
  for (unsigned i = 0; i < all.length (); i++)
    {
      symtab_node *n = all[i];
      if (n->previous == n)
	continue;
      cgraph_node *f = dyn_cast <cgraph_node *> (n);
      if (!f || f->aux || f->callers || f->callees || f->indirect_calls
	  || f->clones || f->clone_of || f->ref_by_asm || f->thunk
	  || f->function_version () || f->in_init_priority_hash
	  || !f->definition || f->needed_p ()
	  || !DECL_ASSEMBLER_NAME_SET_P (f->decl)
	  || (f->alias ? !f->cpp_implicit_alias || !f->analyzed : f->analyzed)
	  || !(DECL_EXTERNAL (f->decl) ? DECL_DECLARED_INLINE_P (f->decl)
	       : DECL_COMDAT (f->decl)))
	return false;
      auto add = [&] (symtab_node *other)
	{
	  if (!all.contains (other))
	    all.safe_push (other);
	};
      ipa_ref *ref;
      for (unsigned j = 0; n->iterate_reference (j, ref); j++)
	if (ref->use != IPA_REF_ALIAS)
	  return false;
	else
	  add (ref->referred);
      for (unsigned j = 0; n->iterate_referring (j, ref); j++)
	if (ref->use != IPA_REF_ALIAS)
	  return false;
	else
	  add (ref->referring);
      if (n->same_comdat_group)
	add (n->same_comdat_group);
      if (all.length () > 32)
	return false;
    }
  return true;
}

static void
fall_asleep (symtab_node *node)
{
  if (node->previous)
    node->previous->next = node->next;
  else
    symtab->nodes = safe_as_a <symtab_node *> (node->next);
  if (node->next)
    node->next->previous = node->previous;
  node->next = NULL;
  node->previous = node;
  sleepers.safe_push (node);
  if (is_a <cgraph_node *> (node))
    symtab->cgraph_count--;
}

/* Whether the front end still has work for a variable at the end of the file.  */
bool (*symtab_stays_awake) (tree);

void
symtab_sleep (void)
{
  symtab_node *node, *next;
  auto_vec<symtab_node *> all;
  /* As analyze_functions does it.  */
  FOR_EACH_SYMBOL (node)
    if (node->cpp_implicit_alias && node->analyzed)
      node->fixup_same_cpp_alias_visibility (node->get_alias_target ());
  for (node = symtab->first_symbol (); node; node = next)
    {
      next = safe_as_a <symtab_node *> (node->next);
      if (varpool_node *v = dyn_cast <varpool_node *> (node))
	{
	  if ((!v->definition || (DECL_COMDAT (v->decl) && !v->needed_p ()))
	      && !(symtab_stays_awake && symtab_stays_awake (v->decl))
	      && !v->alias && !v->analyzed && !v->aux
	      && !v->ref_by_asm && !v->force_output && !v->num_references ()
	      && !v->referred_to_p () && !v->same_comdat_group
	      && !v->in_init_priority_hash && !DECL_HARD_REGISTER (v->decl)
	      && debug_info_level == DINFO_LEVEL_NONE)
	    fall_asleep (v);
	  continue;
	}
      if (!collect_sleepers (node, all))
	continue;
      for (symtab_node *n : all)
	if (n->previous != n)
	  {
	    if (n == next)
	      next = safe_as_a <symtab_node *> (n->next);
	    fall_asleep (n);
	  }
    }
}

/* For work that looks for functions in the list.  */

bool
symtab_asleep (unsigned i, symtab_node **node)
{
  if (i >= sleepers.length ())
    return false;
  *node = sleepers[i]->previous == sleepers[i] ? sleepers[i] : NULL;
  return true;
}

void
symtab_wake_all (void)
{
  for (symtab_node *node : sleepers)
    if (node->previous == node)
      symtab_wake_1 (node);
}

static void\nanalyze_functions (bool first_time)\n{'''),
     ('static void\nenqueue_node (symtab_node *node)\n{\n', 'extern void symtab_wake_1 (symtab_node *);\n\nstatic void\nenqueue_node (symtab_node *node)\n{\n  if (node->previous == node)\n    symtab_wake_1 (node);\n'),
     ('  build_type_inheritance_graph ();\n', '  if (!symtab_prepare_hook || optimize) /* else nothing asks for it */\n    build_type_inheritance_graph ();\n'),
     ('  if (symtab->dump_file)\n    fprintf (symtab->dump_file, "\\nRemoving unused symbols:");\n',
      '  if (first_time && symtab_prepare_hook && !symtab->dump_file)\n    {\n      if (!optimize)\n	leave_unknown_functions ();\n      stay_asleep = true;\n    }\n\n  if (symtab->dump_file)\n    fprintf (symtab->dump_file, "\\nRemoving unused symbols:");\n'))
edit('gcc/cp/parser.cc',
     ('/* Parse an init-declarator.\n', '''/* In header mode: the main file has functions of headers from their names on, each with its new body.  */

static void
cp_parser_new_bodies (cp_parser *parser)
{
  cp_lexer *lexer = parser->lexer;
  while (tree fn = resident_next_body ())
    {
      void *p = obstack_alloc (&declarator_obstack, 0);
      /* The parameters and what follows them have not changed.  */
      if (cp_lexer_next_token_is_keyword (lexer, RID_OPERATOR))
	{
	  cp_lexer_consume_token (lexer);
	  if (cp_lexer_next_token_is (lexer, CPP_OPEN_PAREN))
	    cp_lexer_consume_token (lexer), cp_lexer_consume_token (lexer);
	}
      while (cp_lexer_next_token_is_not (lexer, CPP_OPEN_BRACE))
	{
	  if (cp_lexer_next_token_is (lexer, CPP_EOF) || cp_lexer_next_token_is_keyword (lexer, RID_TRY))
	    whole_file ("a function of an unusual form");
	  if (cp_lexer_next_token_is (lexer, CPP_OPEN_PAREN))
	    {
	      cp_lexer_consume_token (lexer);
	      if (cp_parser_skip_to_closing_parenthesis (parser, false, false, true) != 1)
		whole_file ("a function of an unusual form");
	    }
	  else
	    cp_lexer_consume_token (lexer);
	}
      /* The names in the body.  */
      cp_lexer_save_tokens (lexer);
      int depth = 0;
      cpp_ttype last = CPP_EOF;
      do
	{
	  cp_token *token = cp_lexer_consume_token (lexer);
	  if (token->type == CPP_OPEN_BRACE)
	    depth++;
	  else if (token->type == CPP_CLOSE_BRACE)
	    depth--;
	  else if (token->type == CPP_EOF)
	    whole_file ("a function of an unusual form");
	  else if (token->type == CPP_NAME && last != CPP_DOT && last != CPP_DEREF && last != CPP_SCOPE)
	    resident_check_name (fn, token->u.value);
	  last = token->type;
	}
      while (depth);
      cp_lexer_rollback_tokens (lexer);
      tree ns = decl_namespace_context (fn);
      push_nested_namespace (ns);
      push_unparsed_function_queues (parser);
      start_preparsed_function (fn, NULL_TREE, SF_PRE_PARSED | SF_INCLASS_INLINE);
      cp_parser_function_definition_after_declarator (parser, /*inline_p=*/true);
      pop_unparsed_function_queues (parser);
      pop_nested_namespace (ns);
      resident_check_body (fn);
      obstack_free (&declarator_obstack, p);
    }
}

/* In function mode, at the start of the body of a function outside of any class: skips the body if it has not changed.  The
   object from before the edit has the code.  Returns false if the function has to compile, and sets *EDITED if because of
   an edit.  */

static bool
cp_parser_skip_old_body (cp_parser *parser, cp_decl_specifier_seq *specs,
			 cp_declarator *declarator, tree attributes, tree *decl, bool *edited)
{
  if (!resident_function_mode || !resident_in_main (cp_lexer_peek_token (parser->lexer)->location)
      || processing_template_decl || parser->num_template_parameter_lists
      || processing_specialization || processing_explicit_instantiation
      || !at_namespace_scope_p ()
      || decl_spec_seq_has_spec_p (specs, ds_constexpr)
      || decl_spec_seq_has_spec_p (specs, ds_consteval)
      || decl_spec_seq_has_spec_p (specs, ds_inline)
      || (specs->type && TYPE_P (specs->type) && type_uses_auto (specs->type))
      || lookup_attribute ("always_inline", attributes)
      || cp_parser_uncommitted_to_tentative_parse_p (parser))
    return false;
  cp_lexer *lexer = parser->lexer;
  const location_t from = cp_lexer_peek_token (lexer)->location;
  cp_lexer_save_tokens (lexer);
  bool good = true;
  if (cp_lexer_next_token_is (lexer, CPP_COLON))
    do
      {
	cp_lexer_consume_token (lexer);
	while (cp_lexer_next_token_is_not (lexer, CPP_OPEN_PAREN)
	       && cp_lexer_next_token_is_not (lexer, CPP_OPEN_BRACE)
	       && cp_lexer_next_token_is_not (lexer, CPP_SEMICOLON)
	       && cp_lexer_next_token_is_not (lexer, CPP_EOF))
	  cp_lexer_consume_token (lexer);
	if (cp_lexer_next_token_is (lexer, CPP_OPEN_PAREN))
	  {
	    cp_lexer_consume_token (lexer);
	    good = cp_parser_skip_to_closing_parenthesis (parser, false, false, true) == 1;
	  }
	else if (cp_lexer_next_token_is (lexer, CPP_OPEN_BRACE))
	  {
	    cp_lexer_consume_token (lexer);
	    good = cp_parser_skip_to_closing_brace (parser);
	    if (good)
	      cp_lexer_consume_token (lexer);
	  }
	else
	  good = false;
	if (good && cp_lexer_next_token_is (lexer, CPP_ELLIPSIS))
	  cp_lexer_consume_token (lexer);
      }
    while (good && cp_lexer_next_token_is (lexer, CPP_COMMA));
  good = good && cp_lexer_next_token_is (lexer, CPP_OPEN_BRACE);
  location_t to = from;
  if (good)
    {
      cp_lexer_consume_token (lexer);
      good = cp_parser_skip_to_closing_brace (parser);
      to = cp_lexer_peek_token (lexer)->location;
    }
  if (!good || (*edited = resident_body_changed (from, to)))
    {
      cp_lexer_rollback_tokens (lexer);
      return false;
    }
  cp_lexer_consume_token (lexer);
  cp_lexer_commit_tokens (lexer);
  *decl = error_mark_node;
  cp_declarator *id = declarator;
  while (id && id->kind != cdk_id)
    id = id->declarator;
  /* One with a qualified name has a declaration already.  */
  if (id && !id->u.id.qualifying_scope)
    {
      tree pushed_scope = NULL_TREE;
      *decl = start_decl (declarator, specs, SD_UNINITIALIZED, NULL_TREE, attributes, &pushed_scope);
      if (*decl && *decl != error_mark_node)
	{
	  cp_finish_decl (*decl, NULL_TREE, false, NULL_TREE, 0);
	  suppress_warning (*decl);
	}
      if (pushed_scope)
	pop_scope (pushed_scope);
    }
  return true;
}

/* Parse an init-declarator.
'''),
     ('	  else\n	    decl =\n	      (cp_parser_function_definition_from_specifiers_and_declarator\n	       (parser, decl_specifiers, prefix_attributes, declarator));\n',
      '''	  else if (bool edited = false;
		   !cp_parser_skip_old_body (parser, decl_specifiers, declarator,
					     prefix_attributes, &decl, &edited))
	    {
	      decl =
		(cp_parser_function_definition_from_specifiers_and_declarator
		 (parser, decl_specifiers, prefix_attributes, declarator));
	      if (edited)
		resident_edited (decl);
	    }
'''))
# Pages that a compiler does not write to stay shared with the layer
edit('gcc/gimplify.cc',
     ('void\ngimplify_type_sizes (tree type, gimple_seq *list_p)\n{\n  if (type == NULL || type == error_mark_node)\n    return;\n',
      '''/* True if there is nothing to do for the sizes of the main variant TYPE and its
   variants: all are constants, and the same.  */

static bool
constant_type_sizes_p (tree type)
{
  auto constant = [] (tree t) { return !t || TREE_CODE (t) == INTEGER_CST; };
  if (!TYPE_SIZE (type) || !constant (TYPE_SIZE (type))
      || !constant (TYPE_SIZE_UNIT (type)))
    return false;
  bool range = false;
  switch (TREE_CODE (type))
    {
    case INTEGER_TYPE:
    case ENUMERAL_TYPE:
    case BOOLEAN_TYPE:
      range = true;
      if (!constant (TYPE_MIN_VALUE (type)) || !constant (TYPE_MAX_VALUE (type)))
	return false;
      break;
    case ARRAY_TYPE:
      {
	tree element = TYPE_MAIN_VARIANT (TREE_TYPE (type));
	tree domain = TYPE_DOMAIN (type);
	if (!TYPE_SIZES_GIMPLIFIED (element) && !constant_type_sizes_p (element))
	  return false;
	if (domain && !TYPE_SIZES_GIMPLIFIED (TYPE_MAIN_VARIANT (domain))
	    && !constant_type_sizes_p (TYPE_MAIN_VARIANT (domain)))
	  return false;
	break;
      }
    case RECORD_TYPE:
    case UNION_TYPE:
      /* A class of C++ has no member of variable size.  */
      for (tree field = TYPE_FIELDS (type); field; field = DECL_CHAIN (field))
	if (TREE_CODE (field) == FIELD_DECL
	    && (!constant (DECL_FIELD_OFFSET (field))
		|| !constant (DECL_SIZE (field))
		|| !constant (DECL_SIZE_UNIT (field))))
	  return false;
      break;
    case POINTER_TYPE:
    case REFERENCE_TYPE:
      break;
    default:
      return false;
    }
  for (tree t = TYPE_NEXT_VARIANT (type); t; t = TYPE_NEXT_VARIANT (t))
    if (TYPE_SIZE (t) != TYPE_SIZE (type)
	|| TYPE_SIZE_UNIT (t) != TYPE_SIZE_UNIT (type)
	|| (range && (TYPE_MIN_VALUE (t) != TYPE_MIN_VALUE (type)
		      || TYPE_MAX_VALUE (t) != TYPE_MAX_VALUE (type))))
      return false;
  return true;
}

/* Whether no type is ever freed.  */
bool types_stay;

void
gimplify_type_sizes (tree type, gimple_seq *list_p)
{
  if (type == NULL || type == error_mark_node)
    return;
  if (!TYPE_SIZES_GIMPLIFIED (TYPE_MAIN_VARIANT (type)))
    {
      /* The types that this process has checked.  Nothing is collected while
	 headers are shared, so that an address stays that of its type.  */
      static tree checked[1 << 12];
      tree main = TYPE_MAIN_VARIANT (type);
      tree *seen = &checked[((uintptr_t) main >> 3) * 0x9e3779b97f4a7c15ull >> 52];
      if (*seen == main && types_stay)
	return;
      if (constant_type_sizes_p (main))
	{
	  *seen = main;
	  return;
	}
    }
'''))
edit('gcc/cgraphunit.cc',
     ("	  && DECL_EXTERNAL (node->decl))\n	TREE_READONLY (node->decl) = 0;\n", "	  && DECL_EXTERNAL (node->decl) && TREE_READONLY (node->decl))\n	TREE_READONLY (node->decl) = 0;\n"),
     ("      node->aux = NULL;\n    }\n  for (;node; node = safe_as_a<symtab_node *>(node->next))\n    node->aux = NULL;\n",
      "      if (node->aux)\n	node->aux = NULL;\n    }\n  for (;node; node = safe_as_a<symtab_node *>(node->next))\n    if (node->aux)\n      node->aux = NULL;\n"))
edit('gcc/ggc-page.cc',
     ("  unsigned char order;\n", "  unsigned char order;\n\n  /* The process that allocated the page: 1 more than its parent.  */\n  unsigned process;\n"),
     ("  entry->order = order;\n", "  entry->order = order;\n  entry->process = this_process;\n"),
     ("  page_entry *pe = lookup_page_table_entry (p);\n  size_t order = pe->order;\n  size_t size = OBJECT_SIZE (order);\n\n  if (GATHER_STATISTICS)\n    ggc_free_overhead (p);\n",
      "  page_entry *pe = lookup_page_table_entry (p);\n  if (pe->process != this_process)\n    return;\n  size_t order = pe->order;\n  size_t size = OBJECT_SIZE (order);\n\n  if (GATHER_STATISTICS)\n    ggc_free_overhead (p);\n"),
     ("static unsigned long started_orders[2];", "static unsigned this_process;\nstatic unsigned long started_orders[2];"),
     ("  use_large = true;\n", "  use_large = true;\n  this_process++;\n"))

# The list of all files that a compiler looked for
edit('libcpp/files.cc',
     ('static bool\nopen_file (_cpp_file *file)\n{\n', '''static bool open_file_1 (_cpp_file *);
static FILE *inputs;
static bool inputs_asked;

/* From now on the list goes to PATH.  */
void
cpp_list_inputs (const char *path)
{
  if (inputs)
    fclose (inputs);
  inputs = path ? fopen (path, "ae") : NULL;
  inputs_asked = true;
}

static bool
open_file (_cpp_file *file)
{
  const bool found = open_file_1 (file);
  if (!inputs_asked)
    cpp_list_inputs (getenv ("GCCPLUS_INPUTS"));
  if (inputs)
    {
      fprintf (inputs, "%c%s\\n", found ? '+' : '-', file->path);
      fflush (inputs);
    }
  return found;
}

static bool
open_file_1 (_cpp_file *file)
{
'''),
     ('_cpp_file *\n_cpp_find_file (cpp_reader *pfile, const char *fname, cpp_dir *start_dir,\n		int angle_brackets, _cpp_find_file_kind kind, location_t loc)\n{\n', '''static _cpp_file *find_file_1 (cpp_reader *, const char *, cpp_dir *, int,
				_cpp_find_file_kind, location_t);

/* The list also says if the main file is included again.  */
_cpp_file *
_cpp_find_file (cpp_reader *pfile, const char *fname, cpp_dir *start_dir,
		int angle_brackets, _cpp_find_file_kind kind, location_t loc)
{
  _cpp_file *file = find_file_1 (pfile, fname, start_dir, angle_brackets,
				 kind, loc);
  if (inputs && file && file == pfile->main_file)
    {
      fprintf (inputs, "=%s\\n", file->path);
      fflush (inputs);
    }
  return file;
}

static _cpp_file *
find_file_1 (cpp_reader *pfile, const char *fname, cpp_dir *start_dir,
	     int angle_brackets, _cpp_find_file_kind kind, location_t loc)
{
'''))

# A compiler that waits below the last #include of its file, see resident_wait in resident.cc
edit('libcpp/lex.cc',
     ('      if (buffer->next_line < buffer->rlimit)\n	{\n	  _cpp_clean_line (pfile);\n	  return true;\n	}\n',
      '''      if (cpp_split_at && !buffer->prev && !lexing_raw_string
	  && !pfile->state.skipping && !pfile->state.parsing_args
	  && !pfile->state.in_directive && !pfile->state.in_deferred_pragma
	  && !pfile->context->prev
	  && buffer->next_line < buffer->rlimit /* the end counts lines in its own way */
	  && (size_t) (buffer->next_line - buffer->buf) >= cpp_split_at)
	{
	  cpp_split_at = 0;
	  cpp_split_now = true;
	  return false;
	}

      if (buffer->next_line < buffer->rlimit)
	{
	  _cpp_clean_line (pfile);
	  return true;
	}
'''),
     ('	      /* Now pop the buffer that _cpp_get_fresh_line did not.  */\n	      _cpp_pop_buffer (pfile);\n',
      '	      /* Now pop the buffer that _cpp_get_fresh_line did not.  */\n	      if (!cpp_split_now)\n		_cpp_pop_buffer (pfile);\n'),
     ('static bool get_fresh_line_impl (cpp_reader *pfile);\n', '''static bool get_fresh_line_impl (cpp_reader *pfile);

/* Where the main file splits: the first line that starts at this place or later
   ends the tokens for now.  */
size_t cpp_split_at;
bool cpp_split_now;

/* The place of the split.  */
size_t
cpp_split_place (cpp_reader *pfile)
{
  return pfile->buffer->next_line - pfile->buffer->buf;
}

/* Continue with what PATH contains now.  False if the text before the split is
   not the same any more.  */
bool
cpp_split_continue (cpp_reader *pfile, const char *path)
{
  cpp_buffer *buffer = pfile->buffer;
  const size_t place = buffer->next_line - buffer->buf;
  FILE *f = fopen (path, "rb");
  if (!f)
    return false;
  fseek (f, 0, SEEK_END);
  const long size = ftell (f);
  rewind (f);
  if (size < 0 || (size_t) size <= place)
    {
      fclose (f);
      return false;
    }
  /* As _cpp_convert_input does it.  */
  uchar *text = XNEWVEC (uchar, size + 64);
  const size_t got = fread (text, 1, size, f);
  fclose (f);
  if (got != (size_t) size || memcmp (text, buffer->buf, place))
    return false;
  memset (text + size, 0, 64);
  if (size && text[size - 1] == '\\r')
    text[size] = '\\r';
  else
    text[size] = '\\n';
  buffer->buf = text;
  buffer->next_line = text + place;
  buffer->rlimit = text + size;
  return true;
}
'''))
edit('gcc/cp/parser.cc',
     ('      cp_lexer_get_preprocessor_token (C_LEX_STRING_NO_JOIN, tok);\n    }\n\n  XDELETEVEC (raw_data_buf);\n',
      '''      cp_lexer_get_preprocessor_token (C_LEX_STRING_NO_JOIN, tok);
      /* The file can only split between two declarations.  */
      while (tok->type == CPP_EOF && resident_split_token ())
	{
	  int depth = 0;
	  for (cp_token *t = lexer->buffer->address (); t < tok; t++)
	    if (t->type == CPP_OPEN_BRACE || t->type == CPP_OPEN_PAREN)
	      depth++;
	    else if (t->type == CPP_CLOSE_BRACE || t->type == CPP_CLOSE_PAREN)
	      depth--;
	  if (depth == 0 && tok != lexer->buffer->address ()
	      && (tok[-1].type == CPP_SEMICOLON || tok[-1].type == CPP_CLOSE_BRACE
		  || tok[-1].type == CPP_PRAGMA_EOL))
	    break;
	  if (getenv ("GCCPLUS_SPLIT_WHY"))
	    fprintf (stderr, "no split at line %d: depth %d, token %d\\n", LOCATION_LINE (tok->location), depth, tok == lexer->buffer->address () ? -1 : (int) tok[-1].type);
	  resident_split_later ();
	  cp_lexer_get_preprocessor_token (C_LEX_STRING_NO_JOIN, tok);
	}
    }

  XDELETEVEC (raw_data_buf);
'''))
edit('gcc/toplev.cc',
     ('  if (compiled_hook)\n    compiled_hook ();\n', '  if (compiled_hook)\n    compiled_hook ();\n  if (written_hook)\n    written_hook ();\n'),
     ('void (*compiled_hook) (void);\n\nstatic void\nfinalize ()', 'void (*compiled_hook) (void);\n/* The same, without any other effect on the code.  */\nvoid (*written_hook) (void);\n\nstatic void\nfinalize ()'))
# Unoptimized code has few kinds of instructions, so the register costs of most are known from an earlier one.
edit('gcc/ira-costs.cc',
     ('''  int hard_regno_index[FIRST_PSEUDO_REGISTER];
};
''', '''  int hard_regno_index[FIRST_PSEUDO_REGISTER];
  /* A hash of the classes.  */
  uint64_t number;
};
'''),
     ('''complete_cost_classes (cost_classes_t classes_ptr)
{
''', '''complete_cost_classes (cost_classes_t classes_ptr)
{
  classes_ptr->number = classes_ptr->num;
  for (int i = 0; i < classes_ptr->num; i++)
    classes_ptr->number = (classes_ptr->number + classes_ptr->classes[i] + 1) * 0x9e3779b97f4a7c15ull;
'''),
     ('#include "ira-int.h"\n', '#include "ira-int.h"\n#include "diagnostic-core.h"\n'),
     ('''	a = ira_curr_regno_allocno_map [REGNO (op)];
	if (! ALLOCNO_BAD_SPILL_P (a) && insn_allows_mem[i] == 0)
''', '''	a = ira_curr_regno_allocno_map [REGNO (op)];
	if (insn_allows_mem[i] == 0)
	  no_mem_operands |= 1 << i;
	if (! ALLOCNO_BAD_SPILL_P (a) && insn_allows_mem[i] == 0)
'''),
     ('''static int frequency;
''', '''static int frequency;

/* The operands of the current insn that allow no memory in some call of record_reg_classes.  */
static unsigned no_mem_operands;
'''),
     ('''  /* Check for commutative in a separate loop so everything will have
     been initialized.  We must do this even if one operand is a
     constant--see addsi3 in m68k.md.  */
''', '''  known_costs *known = NULL;
  if (!optimize && !pref && !ira_dump_file && find_known_costs (insn, modes, &known))
    return;
  no_mem_operands = 0;

  /* Check for commutative in a separate loop so everything will have
     been initialized.  We must do this even if one operand is a
     constant--see addsi3 in m68k.md.  */
'''),
     ('''  record_reg_classes (recog_data.n_alternatives, recog_data.n_operands,
		      recog_data.operand, modes,
		      constraints, insn, pref);
}
''', '''  record_reg_classes (recog_data.n_alternatives, recog_data.n_operands,
		      recog_data.operand, modes,
		      constraints, insn, pref);
  if (known)
    keep_known_costs (known);
}
'''),
     ('''/* Wrapper around REGNO_OK_FOR_INDEX_P, to allow pseudo registers.  */
''', '''/* What record_reg_classes found for an insn without optimization, where nothing but the operands counts.  With
   GCCPLUS_CHECK_COSTS, all are found again, and a difference is an error.  */
struct known_costs
{
  struct
  {
    int code, frequency, speed, operands;
    struct { int kind, mode, own_mode, same, detail; HOST_WIDE_INT value; } op[4];
  } key;
  unsigned no_mem;
  bool hit;
  int *costs;
};
static known_costs all_known_costs[2048];
static tree known_costs_target;

static int
known_costs_classes (int i)
{
  rtx op = recog_data.operand[i];
  return REG_P (op) && REGNO (op) >= FIRST_PSEUDO_REGISTER ? regno_cost_classes[REGNO (op)]->num : -1;
}

/* A number for the form of an address: all pseudos count as one, and all offsets.  */
static bool
address_shape (rtx x, uint64_t *shape)
{
  auto add = [&] (uint64_t v) { *shape = (*shape ^ (v + 1)) * 0x9e3779b97f4a7c15ull; *shape ^= *shape >> 29; };
  add (GET_CODE (x));
  add (GET_MODE (x));
  switch (GET_CODE (x))
    {
    case REG:
      add (MIN (REGNO (x), FIRST_PSEUDO_REGISTER));
      return true;
    case CONST_INT:
      return IN_RANGE (INTVAL (x), -1000000, 1000000);
    case SYMBOL_REF:
      add (SYMBOL_REF_FLAGS (x));
      return true;
    case CONST:
      return address_shape (XEXP (x, 0), shape);
    case MULT:
    case ASHIFT:
      if (!CONST_INT_P (XEXP (x, 1)))
	return false;
      add (INTVAL (XEXP (x, 1)));
      return address_shape (XEXP (x, 0), shape);
    case PLUS:
      return address_shape (XEXP (x, 0), shape) && address_shape (XEXP (x, 1), shape);
    default:
      return false;
    }
}

/* Whether the costs of INSN are known, or not of interest because no operand is a pseudo.  Otherwise *PLACE is where
   to keep them, or null.  */
static bool
find_known_costs (rtx_insn *insn, machine_mode *modes, known_costs **place)
{
  static const bool check = getenv ("GCCPLUS_CHECK_COSTS");
  const int n = recog_data.n_operands;
  bool any = false;
  for (int i = 0; i < n; i++)
    any |= known_costs_classes (i) >= 0;
  if (!any)
    {
      for (int i = 0; i < n; i++)
	if (modes[i] != VOIDmode && have_regs_of_mode[modes[i]])
	  ira_init_register_move_cost_if_necessary (modes[i]);
      return true;
    }
  if (n > 4 || INSN_CODE (insn) < 0)
    return false;

  decltype (known_costs::key) key;
  memset (&key, 0, sizeof key);
  key.code = INSN_CODE (insn);
  key.frequency = frequency;
  key.speed = optimize_bb_for_speed_p (BLOCK_FOR_INSN (insn)) * 2 + allocno_p;
  key.operands = n;
  for (int i = 0; i < n; i++)
    {
      auto &k = key.op[i];
      rtx op = recog_data.operand[i];
      k.mode = modes[i];
      k.own_mode = GET_MODE (op);
      k.same = i;
      for (int j = 0; j < i; j++)
	if (rtx_equal_p (recog_data.operand[j], op))
	  {
	    k.same = j;
	    break;
	  }
      if (REG_P (op) && REGNO (op) >= FIRST_PSEUDO_REGISTER)
	{
	  k.kind = 1;
	  k.detail = find_reg_note (insn, REG_DEAD, op) != NULL_RTX;
	  k.value = regno_cost_classes[REGNO (op)]->number;
	}
      else if (REG_P (op))
	k.kind = 2, k.value = REGNO (op);
      else if (CONST_INT_P (op))
	k.kind = 3, k.value = INTVAL (op);
      else if (MEM_P (op) && MEM_ADDR_SPACE (op) == ADDR_SPACE_GENERIC)
	{
	  uint64_t shape = 0;
	  if (!address_shape (XEXP (op, 0), &shape))
	    return false;
	  k.kind = 4;
	  k.detail = MEM_ALIGN (op) * 2 + MEM_VOLATILE_P (op);
	  k.value = shape;
	}
      else
	return false;
    }

  /* Other options for a function can change all costs.  */
  if (tree target = DECL_FUNCTION_SPECIFIC_TARGET (current_function_decl); target != known_costs_target)
    {
      known_costs_target = target;
      for (known_costs &k : all_known_costs)
	k.key.operands = 0;
    }
  known_costs *k = &all_known_costs[iterative_hash (&key, sizeof key, 0) % ARRAY_SIZE (all_known_costs)];
  if (memcmp (&k->key, &key, sizeof key))
    {
      k->key = key;
      k->hit = false;
      *place = k;
      return false;
    }
  if (check)
    {
      k->hit = true;
      *place = k;
      return false;
    }
  const int *from = k->costs;
  for (int i = 0; i < n; i++)
    if (int classes = known_costs_classes (i); classes >= 0)
      {
	op_costs[i]->mem_cost = *from++;
	memcpy (op_costs[i]->cost, from, classes * sizeof (int));
	from += classes;
	if (allocno_p && (k->no_mem >> i & 1))
	  ALLOCNO_BAD_SPILL_P (ira_curr_regno_allocno_map[REGNO (recog_data.operand[i])]) = true;
      }
  return true;
}

/* Keep the costs that record_reg_classes found.  With a check, compare them when they were known.  */
static void
keep_known_costs (known_costs *k)
{
  auto_vec<int, 128> all;
  for (int i = 0; i < k->key.operands; i++)
    if (int classes = known_costs_classes (i); classes >= 0)
      {
	all.safe_push (op_costs[i]->mem_cost);
	for (int c = 0; c < classes; c++)
	  all.safe_push (op_costs[i]->cost[c]);
      }
  const size_t size = all.length () * sizeof (int);
  if (k->hit && (memcmp (k->costs, all.address (), size) || (allocno_p && k->no_mem != no_mem_operands)))
    internal_error ("the costs of insn code %d differ from the known ones", k->key.code);
  k->costs = XRESIZEVEC (int, k->costs, all.length ());
  memcpy (k->costs, all.address (), size);
  k->no_mem = no_mem_operands;
}

/* Wrapper around REGNO_OK_FOR_INDEX_P, to allow pseudo registers.  */
'''))
# With optimization, code from before the edit for functions that reach their passes as before.  See resident-reuse.cc.
shutil.copy(here / 'resident-reuse.cc', tree / 'gcc/resident-reuse.cc')
edit('gcc/Makefile.in', ('\tresource.o \\\n', '\tresident-reuse.o \\\n\tresource.o \\\n'))
edit('gcc/cgraphunit.cc',
     ('/* Expand function specified by node.  */\n', '/* Whether there is code for a function already, and what follows its code.  */\nbool (*function_begin_hook) (cgraph_node *);\nvoid (*function_end_hook) (cgraph_node *);\nvoid (*functions_done_hook) (void);\n\n/* Expand function specified by node.  */\n'),
     ('  /* Perform all tree transforms and optimizations.  */\n\n  /* Signal the start of passes.  */\n  invoke_plugin_callbacks (PLUGIN_ALL_PASSES_START, NULL);\n\n  execute_pass_list (cfun, g->get_passes ()->all_passes);\n',
      '  const bool there = function_begin_hook && function_begin_hook (this);\n\n  /* Perform all tree transforms and optimizations.  */\n\n  /* Signal the start of passes.  */\n  invoke_plugin_callbacks (PLUGIN_ALL_PASSES_START, NULL);\n\n  if (!there)\n    execute_pass_list (cfun, g->get_passes ()->all_passes);\n'),
     ('  assemble_thunks_and_aliases ();\n  release_body ();\n}\n', '  if (!there)\n    assemble_thunks_and_aliases ();\n  if (function_end_hook)\n    function_end_hook (this);\n  release_body ();\n}\n'),
     ('  timevar_stop (TV_CGRAPH_FUNC_EXPANSION);\n\n  output_variables ();\n', '  timevar_stop (TV_CGRAPH_FUNC_EXPANSION);\n  if (functions_done_hook)\n    functions_done_hook ();\n\n  output_variables ();\n'))
edit('gcc/varasm.cc',
     ('static GTY(()) int const_labelno;\n', """static GTY(()) int const_labelno;

/* Each function has its own copies of the constants, and names all of its sections in full.  */

static bool pieces;
static vec<tree> piece_constants;
static int piece_labels;
static hashval_t const_hash_1 (const tree);

/* A number for the name of EXP that does not depend on the functions before, as the order of some code depends on it.  */

static int
label_of_constant (tree exp)
{
  static hash_set<int_hash<int, -1, -2>> taken;
  int n = 0x20000000 | (const_hash_1 (exp) & 0x1fffffff);
  while (taken.add (n))
    n = 0x20000000 | ((n + 1) & 0x1fffffff);
  return n;
}

void
varasm_new_piece (bool more)
{
  piece_labels = 0x10000000;
  for (tree decl : piece_constants)
    TREE_ASM_WRITTEN (decl) = TREE_ASM_WRITTEN (DECL_INITIAL (decl)) = 0;
  piece_constants.truncate (0);
  in_section = NULL;
  pieces = more;
}
"""),
     ('  labelno = const_labelno++;\n', '  labelno = pieces ? label_of_constant (exp) : const_labelno++;\n'),
     ('  desc->labelno = const_labelno;\n', '  int &labelno = pieces ? piece_labels : const_labelno;\n  desc->labelno = labelno;\n'),
     ('  ASM_GENERATE_INTERNAL_LABEL (label, "LC", const_labelno);\n  ++const_labelno;\n', '  ASM_GENERATE_INTERNAL_LABEL (label, "LC", labelno);\n  ++labelno;\n'),
     ('  in_section = new_section;\n\n  switch (SECTION_STYLE (new_section))\n', '  in_section = new_section;\n  if (pieces)\n    new_section->common.flags &= ~SECTION_DECLARED;\n\n  switch (SECTION_STYLE (new_section))\n'),
     ('  TREE_ASM_WRITTEN (decl) = TREE_ASM_WRITTEN (exp) = 1;\n', '  TREE_ASM_WRITTEN (decl) = TREE_ASM_WRITTEN (exp) = 1;\n  if (pieces)\n    piece_constants.safe_push (decl);\n'),
     ('  pool = (targetm.use_blocks_for_constant_p (mode, x)\n', '  pool = (!pieces && targetm.use_blocks_for_constant_p (mode, x)\n'),
     ('  if (!crtl->uses_const_pool && n_deferred_constants == 0)\n    return;\n', '  if (!pieces && !crtl->uses_const_pool && n_deferred_constants == 0)\n    return;\n'))
# The type that a number of an alias set was made for.
edit('gcc/alias.cc',
     ('static GTY (()) vec<alias_set_entry *, va_gc> *alias_sets;\n', """static GTY (()) vec<alias_set_entry *, va_gc> *alias_sets;

static GTY (()) vec<tree, va_gc> *alias_set_types;

static void
note_alias_set (alias_set_type set, tree type)
{
  if (set <= 0)
    return;
  if (vec_safe_length (alias_set_types) <= (unsigned) set)
    vec_safe_grow_cleared (alias_set_types, set + 1);
  if (!(*alias_set_types)[set])
    (*alias_set_types)[set] = type;
}

tree
type_of_alias_set (alias_set_type set)
{
  return set > 0 && (unsigned) set < vec_safe_length (alias_set_types) ? (*alias_set_types)[set] : NULL_TREE;
}

int
number_of_alias_sets (void)
{
  return vec_safe_length (alias_set_types);
}
"""),
     ('	      set = new_alias_set ();\n	      TYPE_ALIAS_SET (p) = set;\n', '	      set = new_alias_set ();\n	      TYPE_ALIAS_SET (p) = set;\n	      note_alias_set (set, p);\n'),
     ('  TYPE_ALIAS_SET (t) = set;\n\n  /* If this is an aggregate type or a complex type, we must record any\n', '  TYPE_ALIAS_SET (t) = set;\n  note_alias_set (set, t);\n\n  /* If this is an aggregate type or a complex type, we must record any\n'))
# What a function that need not compile again does to memory, for its callers.
edit('gcc/ipa-modref.cc',
     ('/* Called when a new function is inserted to callgraph late.  */\n\nvoid\nmodref_summaries::insert (', """/* The summary of NODE that later functions use; with FRESH a new one instead of it, or none.  */

modref_summary *
modref_summary_of (cgraph_node *node, int fresh)
{
  if (!optimization_summaries)
    {
      if (fresh <= 0)
	return NULL;
      optimization_summaries = modref_summaries::create_ggc (symtab);
    }
  if (!fresh)
    return optimization_summaries->get (node);
  optimization_summaries->remove (node);
  return fresh > 0 ? optimization_summaries->get_create (node) : NULL;
}

/* Called when a new function is inserted to callgraph late.  */

void
modref_summaries::insert ("""))
edit('gcc/cp/parser.cc',
     ('  the_parser = NULL;\n\n  finish_translation_unit ();\n}\n', '''  the_parser = NULL;

  finish_translation_unit ();
}

/* After the end of the file: new bodies for functions of it.  */

void
resident_parse_bodies (void)
{
  override_libcpp_locations = false;
  cp_token token;
  cp_lexer_get_preprocessor_token (C_LEX_STRING_NO_JOIN, &token);
  cp_lexer *lexer = cp_lexer_alloc ();
  lexer->buffer->quick_push (token);
  cp_lexer_fill (lexer);
  the_parser = cp_parser_new (lexer);
  push_deferring_access_checks (flag_access_control ? dk_no_deferred : dk_no_check);
  cp_parser_new_bodies (the_parser);
  pop_deferring_access_checks ();
  the_parser = NULL;
}
'''))
edit('gcc/cp/pt.cc',
     ('static GTY(()) struct pending_template *last_pending_template;\n', 'static GTY(()) struct pending_template *last_pending_template;\n\nconst void *\nresident_last_template (void)\n{\n  return last_pending_template;\n}\n\nconst char *\nresident_last_template_name (void)\n{\n  tree t = last_pending_template->tinst->maybe_get_node ();\n  return t && DECL_P (t) ? decl_as_string (t, TFF_DECL_SPECIFIERS) : "a class";\n}\n\n/* Trees that the collector does not find elsewhere.  */\nstatic GTY(()) tree kept_trees;\n\ntree *\nresident_kept_trees (void)\n{\n  return &kept_trees;\n}\n'))
edit('gcc/tree-inline.cc',
     ('static bool\nexpand_call_inline (', '/* Called when a copy of a function goes into another one.  */\nvoid (*symtab_inlined_hook) (tree);\n\nstatic bool\nexpand_call_inline ('),
     ('  if (gimple_block (stmt))\n    (*debug_hooks->outlining_inline_function) (fn);\n', '  if (gimple_block (stmt))\n    (*debug_hooks->outlining_inline_function) (fn);\n  if (symtab_inlined_hook)\n    symtab_inlined_hook (fn);\n'))
edit('gcc/ipa.cc',
     ('bool\nsymbol_table::remove_unreachable_nodes (FILE *file)\n{\n', '/* Whether functions stay that nothing calls any more.  */\nbool symtab_keep_all = false;\n\nbool\nsymbol_table::remove_unreachable_nodes (FILE *file)\n{\n  if (symtab_keep_all)\n    return false;\n'))
edit('gcc/ipa-inline-transform.cc',
     ('void\nclone_inlined_nodes (', 'extern bool symtab_keep_all;\n\nvoid\nclone_inlined_nodes ('),
     ('      if (!e->callee->callers->next_caller\n', '      if (!symtab_keep_all && !e->callee->callers->next_caller\n'),
     ('	  if (!alias->callers\n', '	  if (!symtab_keep_all && !alias->callers\n'))
edit('gcc/cgraph.cc',
     ('void\ncgraph_node::release_body (', '/* Whether a function without a body still has its parameters.  */\nbool symtab_keep_arguments = false;\n\nvoid\ncgraph_node::release_body ('),
     ('      if (!keep_arguments)\n', '      if (!keep_arguments && !symtab_keep_arguments)\n'))
# A compiler that stays has no bodies any more, but the evaluation has its own copy.
edit('gcc/cp/constexpr.cc',
     ('static tree\ncxx_bind_parameters_in_call (', 'extern bool resident_goes_on;\n\nstatic tree\ncxx_bind_parameters_in_call ('),
     ('  tree parms = DECL_ARGUMENTS (fun);\n', '  tree parms = DECL_ARGUMENTS (fun);\n  if (!parms && resident_goes_on)\n    if (constexpr_fundef *def = retrieve_constexpr_fundef (fun))\n      parms = def->parms;\n'),
     ('      else if (!DECL_SAVED_TREE (fun))\n', '      else if (!DECL_SAVED_TREE (fun) && !(resident_goes_on && new_call.fundef && new_call.fundef->body))\n'))
# When the early passes have changed each function, before the first pass that looks at all of them.
edit('gcc/cgraphunit.cc',
     ('static void\nipa_passes (void)\n{\n', '/* Called after the early passes.  */\nvoid (*symtab_early_hook) (void);\n\nstatic void\nipa_passes (void)\n{\n'),
     ('      execute_ipa_pass_list (passes->all_small_ipa_passes);\n      if (seen_error ())\n\treturn;\n', '      execute_ipa_pass_list (passes->all_small_ipa_passes);\n      if (seen_error ())\n\treturn;\n      if (symtab_early_hook)\n\tsymtab_early_hook ();\n'))
# The same for the whole file: if it is as before when the optimizations start, its object is too.
edit('gcc/cgraphunit.cc',
     ('void\nsymbol_table::compile (void)\n{\n  if (seen_error ())\n    return;\n', '/* Whether the object of an earlier compiler has what this file makes.  */\nbool (*symtab_unit_hook) (void);\n\nvoid\nsymbol_table::compile (void)\n{\n  if (seen_error () || (symtab_unit_hook && symtab_unit_hook ()))\n    return;\n'))
