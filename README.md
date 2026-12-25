# Flickschusterei

Minifies HTML inside the web server, as the response streams out, or as a
command line tool for files and pipes. One C99 core without dependencies,
wrapped as an nginx filter module, an Apache 2.4 output filter and a program. In
the server it handles whatever produces the HTML: static files, PHP, Rails
behind a proxy, SSI.

The core never buffers a document. It holds one tag at most, and every
transformation only removes bytes.

## What it brings

The home page of The New York Times, 1,571,327 bytes of HTML, through four
minifiers. *Transfer* is what a visitor downloads: the page after gzip. The last
column is the computing time for a million page views.

| | Page | Transfer | Saved per visit | Time per page | A million views |
|---|---:|---:|---:|---:|---:|
| original | 1,571,327 | 232,591 | | | |
| **Flickschusterei** | 1,452,071 | 224,986 | 7,605 bytes | 1.29 ms | 22 min |
| minify-html, HTML only | 1,547,757 | 230,557 | 2,034 bytes | 4.1 ms | 1 h 8 min |
| minify-html, with CSS and JS | 1,410,019 | 225,101 | 7,490 bytes | 13.7 ms | 3 h 48 min |
| tdewolff/minify, with CSS and JS | 1,401,591 | 222,015 | 10,576 bytes | 17.7 ms | 4 h 55 min |
| html-minifier-terser, HTML only | 1,549,170 | 230,764 | 1,827 bytes | 74 ms | 20 h 38 min |
| html-minifier-terser, with CSS and JS | 1,402,839 | 222,026 | 10,565 bytes | 678 ms | 7 days 20 h |

What that means:

- **Pages made for each visitor:** use Flickschusterei. It saves 3.3 % of the
  transfer, 7.6 GB per million views of this page, and takes 1.29 ms. It starts
  sending while the page still comes in; the others wait for the whole page.
- **Files built once:** time hardly matters there, and tdewolff/minify gets the
  page 2,971 bytes smaller, because it also rewrites the JavaScript.
  Flickschusterei leaves names and expressions as they are.
- **Your page may gain more.** The Times serves a page that is mostly script
  and well built already. A PHP manual page shrinks by 22.9 %, the nginx
  documentation by 29.2 % ([all pages](#assembler)).

Snapshot of 2026-11-03 from the Internet Archive, Apple M4, one core, gzip -6;
`make bench` and `node bench/compare.mjs nyt` reproduce it.

## Command line

```sh
make && sudo make install                   # program and manual page

flickschusterei index.html > small.html     # one file
curl -s https://example.com/ | flickschusterei | gzip > page.html.gz
flickschusterei -rn public/                 # what would a whole site save?
flickschusterei -riv public/                # do it, all .html and .htm files
flickschusterei --in-place=.orig index.html # keep the original
```

It reads standard input when no file is given and passes a pipe on as it
arrives. `-i` swaps each file in one step, keeps its mode, and does not touch
files that would not change. Messages go to standard error; the exit status is 0,
1 if a file failed, or 2 for wrong usage. `man flickschusterei` has the rest.

## What it does

- Collapses whitespace, and drops it at block boundaries in `aggressive` mode.
- Removes comments, but keeps hydration markers (`<!--$-->`, `<!---->`,
  `<!--[-->`) and conditional comments in `safe` mode.
- Drops optional start and end tags (`</p>`, `</li>`, `<body>`).
- Shortens attributes: quotes, empty values, booleans, default `type`s,
  `&quot;` inside a value (`"{&quot;a&quot;:1}"` becomes `'{"a":1}'`).
- Writes `&amp;`, `&gt;` and quote references as the character where
  the parser reads it the same (`href="?a=1&amp;b=2"` becomes `href=?a=1&b=2`).
- Leans on the parser's error recovery (`lenient`): an end tag goes when the
  next end tag closes its element anyway, and at the end of the document.
  `<section><div><span>x</span></div></section>` becomes
  `<section><div><span>x</section>`.
- Minifies inline CSS, JavaScript and JSON with its own streaming lexers.
  JavaScript loses comments and whitespace, and `\u002F` in a string becomes
  `/` where that is safe; nothing is renamed.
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
| spiegel.de | 1,854,849 | 3.0 % | 2.13 ms | 1.60 ms | 33 % |
| tagesschau.de | 1,627,237 | 27.1 % | 1.30 ms | 0.73 ms | 79 % |
| nytimes.com | 1,571,327 | 7.6 % | 1.68 ms | 1.46 ms | 15 % |
| heise.de | 912,729 | 2.8 % | 0.87 ms | 0.58 ms | 50 % |
| bbc.com/news | 386,723 | 3.3 % | 0.37 ms | 0.28 ms | 33 % |
| Wikipedia article (en) | 372,595 | 5.7 % | 0.44 ms | 0.34 ms | 28 % |
| GitHub repository page | 369,748 | 5.5 % | 0.40 ms | 0.31 ms | 30 % |
| Apache manual page | 315,224 | 12.6 % | 0.55 ms | 0.39 ms | 40 % |
| Python manual page | 257,722 | 7.0 % | 0.45 ms | 0.36 ms | 24 % |
| apple.com | 253,564 | 6.8 % | 0.25 ms | 0.19 ms | 28 % |
| MDN article | 214,573 | 21.3 % | 0.26 ms | 0.21 ms | 23 % |
| wordpress.org | 185,833 | 5.2 % | 0.20 ms | 0.15 ms | 29 % |
| nginx documentation | 157,542 | 29.2 % | 0.24 ms | 0.18 ms | 34 % |
| PHP manual page | 122,079 | 22.9 % | 0.18 ms | 0.16 ms | 18 % |
| Hacker News | 32,241 | 14.2 % | 0.06 ms | 0.05 ms | 14 % |
| all 31 pages | 11,494,821 | 9.1 % | 12.86 ms | 9.60 ms | 34 % |

That is 894 MB/s in C and 1,197 MB/s with NEON. Pages with long attribute values
and long runs of text gain most; a page of short tags spends its time in the
tag parser, which is C. The x86-64 code is checked for correctness only: there
are no x86 timings yet.

## Size

The same 31 pages (`test/fetch-corpus.sh`), in bytes. Run `make bench` to
reproduce.

| | raw | gzip -6 | brotli -5 | time |
|---|---:|---:|---:|---:|
| original | 11,494,821 | 1,904,390 | 1,528,622 |  |
| Flickschusterei, defaults | 10,452,651 | 1,836,451 | 1,486,383 | 9.62 ms |
| Flickschusterei, `comments all` | 10,416,003 | 1,833,304 | 1,483,535 | 9.61 ms |
| minify-html 0.18.1, HTML only | 10,556,334 | 1,845,554 | 1,495,325 | 72.3 ms |
| minify-html 0.18.1, with CSS and JS | 10,386,324 | 1,836,080 | 1,488,135 | 99.2 ms |
| tdewolff/minify 2.24.8, with CSS and JS | 10,293,529 | 1,827,629 | 1,490,530 | 133 ms |
| html-minifier-terser 7.2, HTML only | 10,894,619 | 1,856,938 | 1,498,982 | 1,226 ms |
| html-minifier-terser 7.2, with CSS and JS | 10,710,892 | 1,843,440 | 1,486,894 | 2,646 ms |

Most of these pages arrive minified already, so the totals understate what a
hand-written template gains. minify-html removes every comment, so `comments
all` is the like-for-like row. The other tools need the whole document in memory.

### What `entities` and `lenient` add

Both came from reading how Chrome's parser treats input, and from comparing
the output with minify-html. Corpus totals with each one switched off, and the
time of the core (`node bench/features.mjs`, Apple M4, one core, 16 KiB
chunks):

| | raw | gzip -6 | brotli -5 | time | throughput |
|---|---:|---:|---:|---:|---:|
| defaults | 10,452,651 | 1,836,451 | 1,486,383 | 9.63 ms | 1,194 MB/s |
| without `lenient` | 10,495,158 | 1,839,633 | 1,488,759 | 9.19 ms | 1,250 MB/s |
| without `entities` | 10,466,898 | 1,837,395 | 1,487,402 | 9.52 ms | 1,207 MB/s |
| without both | 10,509,343 | 1,840,571 | 1,489,459 | 9.10 ms | 1,264 MB/s |

Together they take 56,692 bytes off the raw size (0.5 %), 4,120 after gzip
and 3,076 after brotli, for 6 % more time. Dropped end tags compress well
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

`make test` parses input and output with parse5 and compares the DOM (with scripting on and off), the
JavaScript ASTs (acorn) and the CSS tokens (css-tree), for 157 hand-written
cases and the corpus in four configurations. Under AddressSanitizer each input
is also cut into small chunks and must give the same bytes as in one piece.
`make fuzz` mutates corpus pages and checks the same. `make soup` throws random
strings of tags, CSS and JavaScript tokens at it. `test/servers.sh` builds both
modules and compares what nginx and Apache deliver with the command line tool.
`test/cli.sh`, part of `make test`, covers the tool itself.
