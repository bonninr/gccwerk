#!/bin/bash
# Applies src/gcc again to the source tree. Files that stay the same keep their time, so make skips them
cd ${W:-/root/gccplus}/src || exit 1; F="gcc/cgraphunit.cc gcc/cgraph.cc gcc/symtab.cc gcc/varpool.cc gcc/ggc-page.cc gcc/gimplify.cc gcc/cp/Make-lang.in gcc/cp/parser.cc gcc/cp/decl2.cc gcc/cp/optimize.cc gcc/cp/pt.cc gcc/cp/name-lookup.cc gcc/toplev.cc gcc/except.cc gcc/ira-costs.cc gcc/varasm.cc gcc/alias.cc libcpp/files.cc libcpp/lex.cc"; K=$(mktemp -d)
for f in $F; do cp -p gcc/$f $K/$(basename $f); cp gcc.orig/$f gcc/$f; done
python3 "$(dirname "$(readlink -f "$0")")/../src/gcc/apply.py" gcc; c=$?
for f in $F; do cmp -s gcc/$f $K/$(basename $f) && cp -p $K/$(basename $f) gcc/$f || echo "changed $f"; done; exit $c
