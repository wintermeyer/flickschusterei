#!/bin/sh
# Build mod_flickschusterei.so with apxs. Usage: apache/build.sh [path/to/apxs]
# Install afterwards with: cp apache/mod_flickschusterei.so "$(apxs -q LIBEXECDIR)"/
set -e
cd "$(dirname "$0")"
APXS=${1:-apxs}
T=$(mktemp -d)
cp mod_flickschusterei.c ../src/*.[ch] ../src/*/*.S "$T"/
# libtool does not take .S files, so the assembler kernels are compiled first
# and handed over as objects (each file is empty on the other architecture)
CC=$("$APXS" -q CC)
(cd "$T" && $CC -c -fPIC flick*.S \
 && "$APXS" -c -Wc,-O2 -o mod_flickschusterei.la mod_flickschusterei.c flick*.c flick*.o)
cp "$T"/.libs/mod_flickschusterei.so .
rm -rf "$T"
echo "built $(pwd)/mod_flickschusterei.so"
