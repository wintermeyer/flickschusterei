#!/bin/sh
# Corpus totals per configuration: raw, gzip -6, brotli -5 (typical on-the-fly
# levels). Shows what each feature is worth once the response is compressed.
cd "$(dirname "$0")"
FLICK=../build/flickschusterei
row() {
  name=$1; shift
  raw=0; gz=0; br=0
  for f in corpus/*.html; do
    if [ "$1" = ORIG ]; then cat "$f" > /tmp/flick.$$; else $FLICK "$@" "$f" > /tmp/flick.$$; fi
    raw=$((raw + $(wc -c < /tmp/flick.$$)))
    gz=$((gz + $(gzip -6 -c /tmp/flick.$$ | wc -c)))
    br=$((br + $(brotli -q 5 -c /tmp/flick.$$ | wc -c)))
  done
  rm -f /tmp/flick.$$
  printf '%-28s %10d %9d %9d\n' "$name" $raw $gz $br
}
printf '%-28s %10s %9s %9s\n' configuration raw gzip-6 brotli-5
row original ORIG
row default
row "collapse whitespace" --whitespace collapse
row "whitespace off" --whitespace off
row "+ keep-newlines" --enable keep-newlines
row "comments all" --comments all
row "comments keep" --comments keep
row "+ sort-class" --enable sort-class
for f in lenient entities attr-entities sort-attrs lowercase attr-quotes attr-empty attr-bool attr-default attr-class attr-css attr-js self-close end-tags start-tags css js json; do
  row "- $f" --disable $f
done
