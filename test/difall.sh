#!/bin/sh
# DOM diff of every corpus file in the two whitespace modes
cd "$(dirname "$0")"
for f in corpus/${1:-*}.html; do
  r=$(node diff.mjs "$f" aggressive 2>&1 | cut -c1-${W:-700}); [ "$r" = "same DOM" ] || echo "$f [aggressive]: $r"
  r=$(node diff.mjs "$f" collapse --whitespace collapse 2>&1 | cut -c1-${W:-700}); [ "$r" = "same DOM" ] || echo "$f [collapse]: $r"
done
