#!/bin/sh
# Build mod_flickschusterei.so with apxs. Usage: apache/build.sh [path/to/apxs]
# Install afterwards with: cp apache/mod_flickschusterei.so "$(apxs -q LIBEXECDIR)"/
set -e
cd "$(dirname "$0")"
APXS=${1:-apxs}
T=$(mktemp -d)
cp mod_flickschusterei.c ../src/flick.c ../src/flick.h ../src/flick_js.c ../src/flick_js.h ../src/flick_dsp.c ../src/flick_dsp.h \
   ../src/aarch64/flick_neon.S ../src/x86/flick_x86.S "$T"/
# libtool does not take .S files, so the assembler kernels are compiled first
# and handed over as objects (each file is empty on the other architecture)
CC=$("$APXS" -q CC)
(cd "$T" && $CC -c -fPIC flick_neon.S flick_x86.S \
 && "$APXS" -c -Wc,-O2 -o mod_flickschusterei.la mod_flickschusterei.c flick.c flick_js.c flick_dsp.c flick_neon.o flick_x86.o)
cp "$T"/.libs/mod_flickschusterei.so .
rm -rf "$T"
echo "built $(pwd)/mod_flickschusterei.so"
