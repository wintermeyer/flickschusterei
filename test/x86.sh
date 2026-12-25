#!/bin/sh
# Run the kernel tests for x86-64 on any host: checkasm, a short fuzz run, and
# every corpus page through each instruction set, which must give the same
# bytes as plain C. Cross-compiles in a container and runs under qemu-user,
# whose "max" CPU has SSSE3 and AVX2. Needs Docker.
set -e
cd "$(dirname "$0")/.."
ARCH=$(docker version --format '{{.Server.Arch}}')
docker run --rm -e FUZZ --platform "linux/$ARCH" -v "$PWD":/src:ro debian:stable-slim sh -c '
set -e
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null
apt-get install -y -qq gcc-x86-64-linux-gnu libc6-dev-amd64-cross qemu-user >/dev/null 2>&1
cp -r /src/src /src/tools /tmp/
mkdir -p /tmp/test
cd /tmp
ln -s /src/test/corpus test/corpus
X="x86_64-linux-gnu-gcc -O2 -static"
S="src/flick.c src/flick_js.c src/flick_dsp.c src/x86/flick_x86.S"
$X -Wall -Wextra -o flick $S tools/flickschusterei.c & a=$!
$X -o checkasm $S tools/checkasm.c & b=$!
$X -o fuzz $S tools/fuzz.c & c=$!
wait $a; wait $b; wait $c
Q="qemu-x86_64 -cpu max"
echo "cpu: $($Q ./flick --cpus)"

# the parts below run side by side; each one leaves a file when it is done
checkasm() { $Q ./checkasm > checkasm.log 2>&1 && touch checkasm.ok; }
fuzz() { $Q ./fuzz $((${FUZZ:-30000} / 2)) $1 test/corpus/*.html > fuzz$1.log 2>&1 && touch fuzz$1.ok; }
corpus() {
  for f in test/corpus/*.html; do
    a=$($Q ./flick --level max --cpu c "$f" | md5sum); b=$($Q ./flick --level max --cpu $1 --chunk 4093 "$f" | md5sum)
    [ "$a" = "$b" ] || { echo "MISMATCH $1 $f" > corpus-$1.log; return; }
  done
  echo "$1: corpus identical to C" > corpus-$1.log
  touch corpus-$1.ok
}
checkasm & corpus ssse3 & corpus avx2 & fuzz 1 & fuzz 2 &
wait
cat *.log
for part in checkasm corpus-ssse3 corpus-avx2 fuzz1 fuzz2; do
  [ -e $part.ok ] || { echo "FAILED: $part"; exit 1; }
done
echo "heise: $($Q ./flick --level max test/corpus/heise.html | md5sum | cut -c1-32)"
'
