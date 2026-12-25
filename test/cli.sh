#!/bin/sh
# The command line tool: pipes, files, directories, errors.
# Usage: test/cli.sh [path/to/flickschusterei]
cd "$(dirname "$0")/.." || exit 1
BIN=${1:-$PWD/build/flickschusterei-asan}
export ASAN_OPTIONS=detect_leaks=0 LC_ALL=C
T=$(mktemp -d "${TMPDIR:-/tmp}/flick-cli.XXXXXX") && cd "$T" || exit 1
trap 'cd /; rm -r "$T"' EXIT
L=--level=max
n=0 bad=0
ok() { # NAME, then a command that must succeed
  name=$1; shift; n=$((n + 1))
  "$@" || { echo "FAIL cli: $name"; bad=$((bad + 1)); }
}
is() { [ "$1" = "$2" ] || { echo "  got: $1"; echo "  exp: $2"; return 1; }; }
status() { want=$1; shift; "$@" >out 2>err </dev/null; is $? "$want"; }
mode() { ls -l "$1" | cut -c1-10; }
page() { printf '<p class="a">x</p>\n<p>y</p>\n' >"$1"; }
MIN='<p class=a>x<p>y'

ok "pipe" is "$(printf '<b  id="x">a</b>' | "$BIN" $L)" '<b id=x>a</b>'
ok "- is standard input" is "$(printf '<b  id="x">a</b>' | "$BIN" $L -)" '<b id=x>a</b>'
ok "empty input" is "$("$BIN" $L </dev/null)" ''
page a.html
ok "file to standard output" is "$("$BIN" $L a.html)" "$MIN"
ok "options after the file" is "$("$BIN" $L a.html -l none)" "$(cat a.html)"
ok "output reaches the reader before the input ends" is \
  "$( (printf '<p>one</p><p>two</p><p>'; sleep 1; echo late >mark) | "$BIN" $L | { dd bs=6 count=1 2>/dev/null; [ -e mark ] && echo late; })" '<p>one'

"$BIN" $L -o b.html a.html; ok "-o" is "$(cat b.html)" "$MIN"
"$BIN" $L -o a.html a.html; ok "-o onto the input" is "$(cat a.html)" "$MIN"
ok "-o to a device" status 0 "$BIN" $L -o /dev/null a.html

page c.html; chmod 640 c.html
ok "-i prints nothing" is "$("$BIN" $L -i c.html 2>&1)" ''
ok "-i" is "$(cat c.html)" "$MIN"
ok "-i keeps the mode" is "$(mode c.html)" '-rw-r-----'
touch -t 202001010000 c.html
"$BIN" $L -i c.html; ok "a file without changes keeps its date" [ -z "$(find c.html -newer a.html)" ]
printf '<i b=1 a=2>x</i>' >s.html
"$BIN" $L -i s.html; ok "same size, other order" is "$(cat s.html)" '<i a=2 b=1>x</i>'
page d.html; "$BIN" $L --in-place=.orig d.html
ok "backup" is "$(cat d.html.orig; cat d.html)" "$(page p; cat p; echo "$MIN")"
page real.html; ln -s real.html link.html; "$BIN" $L -i link.html
ok "-i through a symlink" is "$([ -L link.html ] && cat real.html)" "$MIN"
page ./-x.html; "$BIN" $L -i -- -x.html; ok "-- ends the options" is "$(cat ./-x.html)" "$MIN"
page 'a b.html'; "$BIN" $L -iv 'a b.html' 2>err
ok "-iv reports" is "$(cat err)" 'a b.html: 28 -> 16 bytes (42.9 % smaller)'
ok "-iv leaves no backup" [ ! -e 'a b.htmlv' ]

mkdir -p site/sub; page site/i.html; page site/sub/j.HTM; page site/k.xhtml; page site/n.txt
"$BIN" $L -rn site 2>err
ok "-n sums up" is "$(tail -n 1 err)" 'total: 56 -> 32 bytes (42.9 % smaller)'
ok "-n changes nothing" cmp -s site/i.html site/k.xhtml
ln -s site public; "$BIN" $L -ri public
ok "-r" is "$(cat site/i.html site/sub/j.HTM)" "$MIN$MIN"
ok "-r takes HTML only" cmp -s site/k.xhtml site/n.txt
( cd site && "$BIN" $L -ri ./sub/ ); page site/sub/j.HTM; (cd site/sub && "$BIN" $L -ri ..)
ok "-r with .. and a slash" is "$(cat site/sub/j.HTM)" "$MIN"

# the pipe holds the tool up between its walk and its work: time to swap in symlinks
mkdir -p tree/a tree/b away; page tree/a/x.html; page tree/b/y.html; page away/x.html; page away/y.html
mkfifo hold; "$BIN" $L -ri hold tree 2>err & pid=$!
sleep 1; mv tree/a tree/c; ln -s ../away tree/a; rm tree/b/y.html; ln -s ../../away/y.html tree/b/y.html
: >hold; wait $pid; ok "-r reports what was swapped" [ $? = 1 ]
ok "-r follows no symlink swapped in" is "$(cat away/x.html away/y.html)" "$(page p.html; cat p.html p.html)"
ok "no temporary files left" is "$(find . -name '*.html.*' ! -name '*.orig')" ''

page e.html
ok "missing file" status 1 "$BIN" $L missing.html
ok "message" is "$(cat err)" 'flickschusterei: missing.html: No such file or directory'
"$BIN" $L -i missing.html e.html 2>/dev/null; ok "the other files are done anyway" is "$(cat e.html)" "$MIN"
ok "directory without -r" status 1 "$BIN" $L -i site
printf '\377\376<\000' >u.html
ok "UTF-16 is refused" status 1 "$BIN" $L -i u.html
ok "and left alone" is "$(wc -c <u.html | tr -d ' ')" 4
[ -e /dev/full ] && ok "full disk" status 1 sh -c '"$0" a.html >/dev/full' "$BIN"
if [ "$(id -u)" != 0 ]; then
  mkdir ro; page ro/f.html; chmod 555 ro
  ok "read-only directory" status 1 "$BIN" $L -i ro/f.html
  chmod 755 ro
fi
# W is a "compressor" that likes quotes
page q.html
ok "--compressor, original larger" is "$("$BIN" $L --compressor=cat q.html)" "$MIN"
W='x=$(cat); case $x in *\"*) echo 1;; *) echo 22;; esac'
ok "--compressor from a pipe" is "$("$BIN" $L --compressor="$W" <q.html)" "$(cat q.html)"
cp q.html q2.html; touch -t 202001010000 q2.html; "$BIN" $L -i --compressor="$W" q2.html e.html
ok "--compressor leaves the file alone" [ -z "$(find q2.html -newer q.html)" ]
ok "and the next one is minified again" is "$("$BIN" $L --compressor=cat e.html)" "$MIN"
ok "--compressor fails" status 1 "$BIN" $L --compressor=false q.html
ok "unknown option" status 2 "$BIN" $L --nope
ok "safe is the default" is "$("$BIN" d.html)" "$("$BIN" -l safe d.html)"
page p.html; ok "safe leaves tags alone" is "$("$BIN" p.html)" '<p class="a">x</p> <p>y</p> '
ok "the order does not matter" is "$("$BIN" --disable=attr-quotes -l max p.html)" '<p class="a">x<p>y'
ok "unknown level" status 2 "$BIN" -l high p.html
ok "unknown mode" status 2 "$BIN" $L -w none a.html
ok "unknown feature" status 2 "$BIN" $L --disable=x a.html
ok "bad number" status 2 "$BIN" $L --max-tag=1k a.html
ok "several files without -i" status 2 "$BIN" $L a.html b.html
ok "-i without files" status 2 "$BIN" $L -i
ok "-i with -o" status 2 "$BIN" $L -i -o x a.html
ok "-r without -i" status 2 "$BIN" $L -r site
ok "--help" status 0 "$BIN" $L --help
ok "--version" status 0 "$BIN" $L --version

echo "cli: $((n - bad)) of $n passed"
[ $bad = 0 ]
