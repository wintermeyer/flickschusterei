#!/bin/sh
# Run the kernel tests for x86-64 on any host: checkasm, a short fuzz run, and
# every corpus page through each instruction set, which must give the same
# bytes as plain C. Cross-compiles in a container and runs under qemu-user,
# whose "max" CPU has SSSE3 and AVX2. Needs Docker.
set -e
cd "$(dirname "$0")/.."
ARCH=$(docker version --format '{{.Server.Arch}}')
docker run --rm --platform "linux/$ARCH" -v "$PWD":/src:ro debian:stable-slim sh -c '
set -e
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null
apt-get install -y -qq gcc-x86-64-linux-gnu libc6-dev-amd64-cross qemu-user make >/dev/null 2>&1
cp -r /src/src /src/tools /src/Makefile /tmp/ && mkdir -p /tmp/test && cd /tmp
ln -s /src/test/corpus test/corpus
X="x86_64-linux-gnu-gcc -O2 -static"
S="src/flick.c src/flick_dsp.c src/x86/flick_x86.S"
$X -Wall -Wextra -o flick $S tools/flickschusterei.c
$X -o checkasm $S tools/checkasm.c
$X -o fuzz $S tools/fuzz.c
Q="qemu-x86_64 -cpu max"
echo "cpu: $($Q ./flick --cpus)"
$Q ./checkasm
for cpu in sse2 ssse3 avx2; do
  for f in test/corpus/*.html; do
    a=$($Q ./flick --cpu c "$f" | md5sum); b=$($Q ./flick --cpu $cpu --chunk 4093 "$f" | md5sum)
    [ "$a" = "$b" ] || { echo "MISMATCH $cpu $f"; exit 1; }
  done
  echo "$cpu: corpus identical to C"
done
echo "heise: $($Q ./flick test/corpus/heise.html | md5sum | cut -c1-32)"
$Q ./fuzz ${FUZZ:-30000} 1 test/corpus/*.html
'
