# Flickschusterei

Minifies HTML inside the web server, as the response streams out. One C99 core
without dependencies, wrapped as an nginx filter module and an Apache 2.4 output
filter. It handles whatever produces the HTML: static files, PHP, Rails behind a
proxy, SSI.

The core never buffers a document. It holds one tag at most, and every
transformation only removes bytes.

## What it does

- Collapses whitespace, and drops it at block boundaries in `aggressive` mode.
- Removes comments, but keeps hydration markers (`<!--$-->`, `<!---->`,
  `<!--[-->`) and conditional comments in `safe` mode.
- Drops optional start and end tags (`</p>`, `</li>`, `<body>`).
- Shortens attributes: quotes, empty values, booleans, default `type`s,
  `&quot;` inside a value (`"{&quot;a&quot;:1}"` becomes `'{"a":1}'`).
- Writes `&amp;`, `&lt;`, `&gt;` and quote references as the character where
  the parser reads it the same (`href="?a=1&amp;b=2"` becomes `href=?a=1&b=2`).
- Leans on the parser's error recovery (`lenient`): an end tag goes when the
  next end tag closes its element anyway, and at the end of the document.
  `<section><div><span>x</span></div></section>` becomes
  `<section><div><span>x</section>`.
- Minifies inline CSS, JavaScript and JSON with its own streaming lexers.
  JavaScript loses comments and whitespace only; nothing is renamed.
- Sorts attributes by name, which helps gzip and brotli.

`<pre>` and `<textarea>` keep their whitespace. SVG and MathML keep their case
and `/>`.

## nginx

```sh
./configure --with-compat --with-cc-opt=-O2 --add-dynamic-module=/path/to/flickschusterei/nginx
make modules
```

`--add-module` links it statically. Both builds place the filter after SSI,
`sub_filter` and `charset`, and before gzip.

```nginx
load_module modules/ngx_http_flickschusterei_filter_module.so;

http {
    flickschusterei on;
    gzip on;
}
```

| Directive | Default | |
|---|---|---|
| `flickschusterei on\|off` | `off` | |
| `flickschusterei_types` | `text/html` | MIME types to process |
| `flickschusterei_whitespace off\|collapse\|aggressive` | `aggressive` | |
| `flickschusterei_comments keep\|safe\|all` | `safe` | |
| `flickschusterei_keep_comment PREFIX` | | keep comments starting with PREFIX |
| `flickschusterei_bypass VALUE` | | skip when VALUE is non-empty and not `0` |
| `flickschusterei_max_tag_size` | `256k` | longer tags pass through untouched |
| `flickschusterei_<feature> on\|off` | see below | |

Features, all on unless marked: `attr_quotes`, `attr_empty`, `attr_bool`,
`attr_default`, `attr_class`, `attr_css`, `attr_js`, `attr_entities`,
`entities`, `lenient`, `self_close`, `end_tags`, `start_tags`, `css`, `js`, `json`, `sort_attrs`,
`lowercase`, `control_comments`, `sort_class` (off), `keep_newlines` (off),
`keep_bang_comments` (off).

`$flickschusterei_bytes_in`, `$flickschusterei_bytes_out` and
`$flickschusterei_ratio` are available for the access log.

## Apache

```sh
apache/build.sh /path/to/apxs
```

```apache
LoadModule flickschusterei_module modules/mod_flickschusterei.so
Flickschusterei On
FlickschustereiWhitespace aggressive
FlickschustereiComments safe
FlickschustereiFeatures -js +sort_class
```

Also `FlickschustereiTypes`, `FlickschustereiKeepComment` and
`FlickschustereiMaxTagSize`. The filter runs after `mod_include` and
`mod_substitute` and before `mod_deflate`. Setting the environment variable
`no-flickschusterei` skips a request.

## Things to know

- `aggressive` removes the whitespace between block elements. A layout that
  relies on the gap between `inline-block` blocks changes; `collapse` keeps the
  DOM exact.
- With `lenient` the output no longer validates: it contains parse errors
  that every HTML parser recovers from in the same, specified way. Turn it off
  for consumers that are not HTML parsers, and when something appends markup
  to the response after this filter. [docs/transformations.md](docs/transformations.md)
  lists every rule it relies on.
- `flickschusterei_comments all` breaks pages hydrated by React, Vue or Svelte.
- A response that already carries a `Content-Encoding` is skipped. Behind a
  compressing upstream, send it `proxy_set_header Accept-Encoding ""`
- JavaScript is read by a lexer, not a parser. A line that starts
  with a regular expression literal, after a line like `let x` without a
  semicolon, is taken for a division, and runs of spaces in the literal shrink.
- `Content-Length` goes, and a strong `ETag` becomes weak.
- `<!--flickschusterei:off-->` and `<!--flickschusterei:on-->` switch it off
  for a region.
- Tested with gzip and `mod_deflate`. ngx_brotli is untested.

## Assembler

Three inner loops exist twice, the way FFmpeg does it: a C reference that is
always built, and hand-written assembler that replaces it at run time when the
CPU has the instructions. NEON on aarch64; SSSE3 and AVX2 on x86-64.
`-DFLICK_NO_ASM` builds C only, and so does every other architecture.

| Kernel | Job |
|---|---|
| `text_copy` | copies text up to the first byte that whitespace collapsing or a reference changes |
| `copy_until` | copies up to the first byte out of a set: strings, JSON, CSS |
| `attr_span` | finds the closing quote and notes what the value contains, in one pass |

The copying kernels store each block while they scan it, and sets whose members
differ in their low nibble need one table lookup instead of two. Both ideas
come from the browsers: Firefox's `htmlaccel.h` and WebKit's
`HTMLDocumentParserFastPath.cpp`.

`make checkasm` compares each assembler version with its C reference at every
length up to 300 bytes, with input and output ending right before an unreadable
page. The test suite and the fuzzer also demand the same output bytes from
both. `test/x86.sh` runs all of it for x86-64 under qemu-user.

Time per call on an Apple M4 (`build/checkasm-bench --bench`):

| Kernel | 32 bytes, C | 32 bytes, NEON | 1,024 bytes, C | 1,024 bytes, NEON |
|---|---:|---:|---:|---:|
| `text_copy` | 13.5 ns | 3.0 ns (4.5x) | 358.8 ns | 43.3 ns (8.3x) |
| `copy_until` | 10.3 ns | 2.5 ns (4.1x) | 267.6 ns | 27.9 ns (9.6x) |
| `attr_span` | 10.2 ns | 3.2 ns (3.2x) | 267.8 ns | 36.1 ns (7.4x) |

Real pages gain less, because their pieces are short: half of all attribute
values in the corpus are 13 bytes or less, half of all text runs 4 or less.
A kernel for whitespace runs was dropped, it made no measurable difference.

Whole pages, same binary, `--cpu c` against NEON (`node bench/kernels.mjs`,
one core, 16 KiB chunks). The pages take turns, so that the branch predictor
cannot learn one by heart, and the fastest pass of each counts:

| Page | Bytes | Saved | C | NEON | Gain |
|---|---:|---:|---:|---:|---:|
| spiegel.de | 1,854,849 | 3.0 % | 1.98 ms | 1.56 ms | 26 % |
| tagesschau.de | 1,627,237 | 27.2 % | 1.15 ms | 0.66 ms | 75 % |
| heise.de | 912,729 | 2.8 % | 0.78 ms | 0.55 ms | 41 % |
| bbc.com/news | 386,723 | 3.3 % | 0.33 ms | 0.25 ms | 32 % |
| Wikipedia article (en) | 372,595 | 6.1 % | 0.40 ms | 0.33 ms | 23 % |
| GitHub repository page | 369,748 | 5.5 % | 0.35 ms | 0.28 ms | 26 % |
| Apache manual page | 315,224 | 12.6 % | 0.50 ms | 0.35 ms | 41 % |
| Python manual page | 257,722 | 7.0 % | 0.41 ms | 0.35 ms | 17 % |
| apple.com | 253,564 | 6.8 % | 0.22 ms | 0.17 ms | 29 % |
| MDN article | 214,573 | 21.3 % | 0.24 ms | 0.20 ms | 20 % |
| wordpress.org | 185,833 | 5.2 % | 0.18 ms | 0.14 ms | 31 % |
| PHP manual page | 122,079 | 22.9 % | 0.17 ms | 0.15 ms | 15 % |
| Hacker News | 32,241 | 14.2 % | 0.05 ms | 0.04 ms | 11 % |
| all 30 pages | 9,923,494 | 9.3 % | 10.13 ms | 7.62 ms | 33 % |

That is 979 MB/s in C and 1,303 MB/s with NEON. Pages with long attribute values
and long runs of text gain most; a page of short tags spends its time in the
tag parser, which is C. The x86-64 code is checked for correctness only: there
are no x86 timings yet.

## Size

The same 30 pages (`test/fetch-corpus.sh`), in bytes. Run `make bench` to
reproduce.

| | raw | gzip -6 | brotli -5 |
|---|---:|---:|---:|
| original | 9,923,494 | 1,671,799 | 1,361,233 |
| Flickschusterei, defaults | 9,002,080 | 1,611,634 | 1,324,952 |
| Flickschusterei, `comments all` | 8,966,693 | 1,608,707 | 1,322,286 |
| minify-html 0.18.1, HTML only | 9,008,577 | 1,614,997 | 1,328,271 |
| minify-html 0.18.1, with CSS and JS | 8,976,305 | 1,610,979 | 1,325,489 |
| html-minifier-terser 7.2, HTML only | 9,345,449 | 1,626,174 | 1,332,061 |
| html-minifier-terser 7.2, with CSS and JS | 9,308,053 | 1,621,414 | 1,327,685 |

Most of these pages arrive minified already, so the totals understate what a
hand-written template gains. minify-html removes every comment, so `comments
all` is the like-for-like row. In the same run minify-html took 66 ms for the
corpus and html-minifier-terser 1,106 ms (HTML only); both need the whole document in
memory.

### What `entities` and `lenient` add

Both came from reading how Chrome's parser treats input, and from comparing
the output with minify-html. Corpus totals with each one switched off, and the
time of the core (`node bench/features.mjs`, Apple M4, one core, 16 KiB
chunks):

| | raw | gzip -6 | brotli -5 | time | throughput |
|---|---:|---:|---:|---:|---:|
| defaults | 9,002,080 | 1,611,634 | 1,324,952 | 7.43 ms | 1,336 MB/s |
| without `lenient` | 9,040,496 | 1,614,550 | 1,326,761 | 7.11 ms | 1,396 MB/s |
| without `entities` | 9,019,108 | 1,612,645 | 1,325,706 | 7.33 ms | 1,354 MB/s |
| without both | 9,057,462 | 1,615,553 | 1,327,573 | 6.99 ms | 1,420 MB/s |

Together they take 55,382 bytes off the raw size (0.6 %), 3,919 after gzip
and 2,621 after brotli, for 6 % more time. Dropped end tags compress well
anyway, which is why the compressed gain is small. Timings vary by a few
percent between runs; the table above and the page table come from different
runs.

## Tests

```sh
test/fetch-corpus.sh   # once
make test              # needs Node.js
make fuzz
make soup
test/x86.sh            # needs Docker
test/servers.sh        # needs Docker
```

`make test` parses input and output with parse5 and compares the DOM, the
JavaScript ASTs (acorn) and the CSS tokens (css-tree), for 146 hand-written
cases and the corpus in four configurations. Under AddressSanitizer each input
is also cut into small chunks and must give the same bytes as in one piece.
`make fuzz` mutates corpus pages and checks the same. `make soup` throws random
strings of tags, CSS and JavaScript tokens at it. `test/servers.sh` builds both
modules and compares what nginx and Apache deliver with the command line tool.
