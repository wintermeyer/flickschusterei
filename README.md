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
- `Content-Length` goes, and a strong `ETag` becomes weak.
- `<!--flickschusterei:off-->` and `<!--flickschusterei:on-->` switch it off
  for a region.
- Tested with gzip and `mod_deflate`. ngx_brotli is untested.

## Assembler

Four inner loops exist twice, the way FFmpeg does it: a C reference that is
always built, and hand-written assembler that replaces it at run time when the
CPU has the instructions. NEON on aarch64; SSE2, SSSE3 and AVX2 on x86-64.
`-DFLICK_NO_ASM` builds C only, and so does every other architecture.

| Kernel | Job | Assembler |
|---|---|---|
| `text_span` | how much text passes through unchanged | NEON, SSE2, AVX2 |
| `ws_span` | length of a whitespace run | NEON, SSE2, AVX2 |
| `find_set` | first byte out of a set | NEON, SSSE3, AVX2 |
| `class_or` | what an attribute value contains, in one pass | NEON, SSSE3, AVX2 |

`make checkasm` compares each assembler version with its C reference at every
length up to 300 bytes, with the input ending right before an unreadable page.
The test suite and the fuzzer also demand the same output bytes from both.
`test/x86.sh` runs all of it for x86-64 under qemu-user.

Time per call on an Apple M4 (`build/checkasm-bench --bench`):

| Kernel | 32 bytes, C | 32 bytes, NEON | 1,024 bytes, C | 1,024 bytes, NEON |
|---|---:|---:|---:|---:|
| `text_span` | 12.8 ns | 3.2 ns (4.0x) | 359.1 ns | 81.9 ns (4.4x) |
| `ws_span` | 11.0 ns | 2.5 ns (4.4x) | 318.0 ns | 39.5 ns (8.1x) |
| `find_set` | 10.2 ns | 2.0 ns (5.2x) | 281.6 ns | 31.7 ns (8.9x) |
| `class_or` | 5.4 ns | 1.7 ns (3.1x) | 172.5 ns | 36.4 ns (4.7x) |

Below 16 bytes the assembler has nothing to do and the C code runs behind one
more call, which costs 1 to 2 ns.

Whole pages, same binary, `--cpu c` against NEON (`node bench/kernels.mjs`,
one core, 16 KiB chunks, best of five):

| Page | Bytes | Saved | C | NEON | Gain |
|---|---:|---:|---:|---:|---:|
| spiegel.de | 1,854,849 | 3.0 % | 2.44 ms | 2.10 ms | 17 % |
| tagesschau.de | 1,627,237 | 27.2 % | 1.46 ms | 1.01 ms | 45 % |
| heise.de | 912,729 | 2.8 % | 0.90 ms | 0.74 ms | 21 % |
| bbc.com/news | 386,723 | 3.3 % | 0.46 ms | 0.42 ms | 11 % |
| Wikipedia article (en) | 372,595 | 6.1 % | 0.50 ms | 0.46 ms | 10 % |
| GitHub repository page | 369,748 | 5.5 % | 0.40 ms | 0.35 ms | 11 % |
| Apache manual page | 315,224 | 12.6 % | 0.56 ms | 0.51 ms | 11 % |
| Python manual page | 257,722 | 7.0 % | 0.55 ms | 0.54 ms | 3 % |
| apple.com | 253,564 | 6.8 % | 0.23 ms | 0.20 ms | 12 % |
| MDN article | 214,573 | 21.3 % | 0.36 ms | 0.34 ms | 5 % |
| wordpress.org | 185,833 | 5.1 % | 0.35 ms | 0.33 ms | 5 % |
| PHP manual page | 122,079 | 22.9 % | 0.19 ms | 0.18 ms | 4 % |
| Hacker News | 32,241 | 14.2 % | 0.07 ms | 0.07 ms | 1 % |
| all 30 pages | 9,923,494 | 9.3 % | 12.42 ms | 10.79 ms | 15 % |

That is 799 MB/s in C and 919 MB/s with NEON. Pages with long attribute values
and long runs of text gain most; a page of short tags spends its time in the
tag parser, which is C. The x86-64 code is checked for correctness only: there
are no x86 timings yet.

## Size

The same 30 pages (`test/fetch-corpus.sh`), in bytes. Run `make bench` to
reproduce.

| | raw | gzip -6 | brotli -5 |
|---|---:|---:|---:|
| original | 9,923,494 | 1,671,799 | 1,361,233 |
| Flickschusterei, defaults | 9,002,208 | 1,611,653 | 1,325,399 |
| Flickschusterei, `comments all` | 8,966,821 | 1,608,726 | 1,322,721 |
| minify-html 0.18.1, HTML only | 9,008,577 | 1,614,997 | 1,328,271 |
| minify-html 0.18.1, with CSS and JS | 8,976,305 | 1,610,979 | 1,325,489 |
| html-minifier-terser 7.2, HTML only | 9,345,449 | 1,626,174 | 1,332,061 |
| html-minifier-terser 7.2, with CSS and JS | 9,308,053 | 1,621,414 | 1,327,685 |

Most of these pages arrive minified already, so the totals understate what a
hand-written template gains. minify-html removes every comment, so `comments
all` is the like-for-like row. In the same run minify-html took 69 ms for the
corpus and html-minifier-terser 1,132 ms; both need the whole document in
memory.

### What `entities` and `lenient` add

Both came from reading how Chrome's parser treats input, and from comparing
the output with minify-html. Corpus totals with each one switched off, and the
time of the core (`node bench/features.mjs`, Apple M4, one core, 16 KiB
chunks):

| | raw | gzip -6 | brotli -5 | time | throughput |
|---|---:|---:|---:|---:|---:|
| defaults | 9,002,208 | 1,611,653 | 1,325,399 | 10.46 ms | 948 MB/s |
| without `lenient` | 9,040,624 | 1,614,566 | 1,326,750 | 10.42 ms | 952 MB/s |
| without `entities` | 9,019,236 | 1,612,664 | 1,326,103 | 10.35 ms | 959 MB/s |
| without both | 9,057,590 | 1,615,568 | 1,327,589 | 10.14 ms | 978 MB/s |

Together they take 55,382 bytes off the raw size (0.6 %), 3,915 after gzip
and 2,190 after brotli, for 3 % more time. Dropped end tags compress well
anyway, which is why the compressed gain is small. Timings vary by a few
percent between runs; the table above and the page table come from different
runs.

## Tests

```sh
test/fetch-corpus.sh   # once
make test              # needs Node.js
make fuzz
test/x86.sh            # needs Docker
```

`make test` parses input and output with parse5 and compares the DOM, the
JavaScript ASTs (acorn) and the CSS tokens (css-tree), for 130 hand-written
cases and the corpus in four configurations. Under AddressSanitizer each input
is also cut into small chunks and must give the same bytes as in one piece.
`make fuzz` mutates corpus pages and checks the same. `node test/soup.mjs`
throws random strings of tags, text and comments at it and compares the DOM.
