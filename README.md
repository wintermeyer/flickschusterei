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
| **Flickschusterei, `safe`** (default) | 1,570,496 | 232,099 | 492 bytes | 0.32 ms | 5 min |
| **Flickschusterei, `standard`** | 1,537,941 | 227,625 | 4,966 bytes | 1.26 ms | 21 min |
| **Flickschusterei, `max`** | 1,411,789 | 223,662 | 8,929 bytes | 1.47 ms | 25 min |
| minify-html, HTML only | 1,547,757 | 230,557 | 2,034 bytes | 4.1 ms | 1 h 8 min |
| minify-html, with CSS and JS | 1,410,019 | 225,101 | 7,490 bytes | 13.4 ms | 3 h 43 min |
| tdewolff/minify, with CSS and JS | 1,401,591 | 222,015 | 10,576 bytes | 17.6 ms | 4 h 53 min |
| html-minifier-terser, HTML only | 1,549,170 | 230,764 | 1,827 bytes | 75 ms | 20 h 45 min |
| html-minifier-terser, with CSS and JS | 1,402,839 | 222,026 | 10,565 bytes | 687 ms | 7 days 23 h |

What that means:

- **Pages made for each visitor:** use Flickschusterei. `max` saves 3.8 % of the
  transfer, 8.9 GB per million views of this page, and takes 1.47 ms. It starts
  sending while the page still comes in; the others wait for the whole page.
- **Files built once:** time hardly matters there, and tdewolff/minify gets the
  page 1,647 bytes smaller. It renames variables and rewrites expressions, which
  takes a full parser and the whole script. Flickschusterei does not.
- **Your page may gain more.** The Times serves a page that is mostly script
  and well built already. At `max` a PHP manual page shrinks by 22.9 %, the
  nginx documentation by 29.2 % ([all pages](#assembler)).

Snapshot of 2026-11-03 from the Internet Archive, Apple M4, one core, gzip -6;
`make bench` and `node bench/compare.mjs nyt` reproduce it.

## Levels

You choose how far it goes. The default touches as little as possible.

| Level | What goes | What to expect |
|---|---|---|
| `safe` (default) | comments, repeated whitespace in text | tags, scripts and styles stay as they are, byte for byte |
| `standard` | also quotes, optional tags, default attributes, comments and whitespace in CSS, JavaScript and JSON | valid HTML, the same document tree |
| `max` | also whitespace next to block elements, end tags the parser closes anyway (`lenient`), quotes of object keys and `\u002F` in scripts (`js_rewrite`) | looks the same unless the layout uses the gap between blocks; read [Things to know](#things-to-know) first |

Start with `safe`, go to `standard`, and try `max` on a test system. Every
single feature can be switched on or off on top of a level.

## Command line

```sh
make && sudo make install                   # program and manual page

flickschusterei index.html > small.html     # one file, level safe
flickschusterei -l max index.html > s.html  # go further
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

Depending on the level, it

- collapses whitespace, and drops it at block boundaries in `aggressive` mode.
- removes comments, but keeps hydration markers (`<!--$-->`, `<!---->`,
  `<!--[-->`) and conditional comments in `safe` mode.
- drops optional start and end tags (`</p>`, `</li>`, `<body>`).
- shortens attributes: quotes, empty values, booleans, default `type`s,
  `&quot;` inside a value (`"{&quot;a&quot;:1}"` becomes `'{"a":1}'`).
- writes `&amp;`, `&gt;` and quote references as the character where
  the parser reads it the same (`href="?a=1&amp;b=2"` becomes `href=?a=1&b=2`).
- leans on the parser's error recovery (`lenient`): an end tag goes when the
  next end tag closes its element anyway, and at the end of the document.
  `<section><div><span>x</span></div></section>` becomes
  `<section><div><span>x</section>`.
- minifies inline CSS, JavaScript and JSON with its own streaming lexers.
  JavaScript loses comments and whitespace; nothing is renamed.
- rewrites scripts a little (`js_rewrite`): `{"a":1}` becomes `{a:1}`, and
  `\u002F` in a string becomes `/` where that is safe.
- sorts attributes by name, which helps gzip and brotli.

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
    flickschusterei_level standard;
    gzip on;
}
```

| Directive | Default | |
|---|---|---|
| `flickschusterei on\|off` | `off` | |
| `flickschusterei_level safe\|standard\|max` | `safe` | see [Levels](#levels) |
| `flickschusterei_types` | `text/html` | MIME types to process |
| `flickschusterei_whitespace off\|collapse\|aggressive` | from the level | |
| `flickschusterei_comments keep\|safe\|all` | from the level | |
| `flickschusterei_keep_comment PREFIX` | | keep comments starting with PREFIX |
| `flickschusterei_bypass VALUE` | | skip when VALUE is non-empty and not `0` |
| `flickschusterei_max_tag_size` | `256k` | longer tags pass through untouched |
| `flickschusterei_<feature> on\|off` | from the level | |

`safe` and `standard` collapse whitespace, `max` is `aggressive`; comments are
`safe` in all three. A location inherits the level and the single settings
separately, and a single setting wins over the level.

| Features | On from |
|---|---|
| `control_comments` | `safe` |
| `attr_quotes`, `attr_empty`, `attr_bool`, `attr_default`, `attr_class`, `attr_css`, `attr_js`, `attr_entities`, `entities`, `self_close`, `end_tags`, `start_tags`, `css`, `js`, `json`, `sort_attrs`, `lowercase` | `standard` |
| `lenient`, `js_rewrite` | `max` |
| `sort_class`, `keep_newlines`, `keep_bang_comments` | never |

`$flickschusterei_bytes_in`, `$flickschusterei_bytes_out` and
`$flickschusterei_ratio` are available for the access log.

## Apache

```sh
apache/build.sh /path/to/apxs
```

```apache
LoadModule flickschusterei_module modules/mod_flickschusterei.so
Flickschusterei On
FlickschustereiLevel standard
FlickschustereiFeatures -js +sort_class
```

Also `FlickschustereiWhitespace`, `FlickschustereiComments`, `FlickschustereiTypes`, `FlickschustereiKeepComment` and
`FlickschustereiMaxTagSize`. The filter runs after `mod_include` and
`mod_substitute` and before `mod_deflate`. Setting the environment variable
`no-flickschusterei` skips a request.

## Things to know

- Text in elements with the CSS property `white-space: pre` or `pre-wrap` is
  collapsed like any other; only `<pre>` and `<textarea>` are known to be
  special. `flickschusterei_whitespace off` or a `flickschusterei:off` comment helps.
- `aggressive` (level `max`) removes the whitespace between block elements. A layout that
  relies on the gap between `inline-block` blocks changes; `collapse` keeps the
  DOM exact.
- With `lenient` (level `max`) the output no longer validates: it contains parse errors
  that every HTML parser recovers from in the same, specified way. Turn it off
  for consumers that are not HTML parsers, and when something appends markup
  to the response after this filter. [docs/transformations.md](docs/transformations.md)
  lists every rule it relies on.
- `flickschusterei_comments all` breaks pages hydrated by React, Vue or Svelte.
- A response that already carries a `Content-Encoding` is skipped. Behind a
  compressing upstream, send it `proxy_set_header Accept-Encoding ""`
- `js_rewrite` (level `max`) keeps what a script does, not how it is spelled.
  Turn it off if something reads the text of a script, such as a scraper that
  cuts JSON out of `window.data = {…}`.
- From `standard` on, JavaScript is read by a lexer, not a parser. A line that starts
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
| tagesschau.de | 1,627,237 | 27.1 % | 1.30 ms | 0.74 ms | 77 % |
| nytimes.com | 1,571,327 | 10.2 % | 1.85 ms | 1.64 ms | 13 % |
| heise.de | 912,729 | 2.8 % | 0.86 ms | 0.56 ms | 54 % |
| bbc.com/news | 386,723 | 3.3 % | 0.37 ms | 0.28 ms | 32 % |
| Wikipedia article (en) | 372,595 | 5.8 % | 0.44 ms | 0.34 ms | 29 % |
| GitHub repository page | 369,748 | 5.5 % | 0.39 ms | 0.31 ms | 28 % |
| Apache manual page | 315,224 | 12.6 % | 0.55 ms | 0.39 ms | 41 % |
| Python manual page | 257,722 | 7.0 % | 0.45 ms | 0.37 ms | 23 % |
| apple.com | 253,564 | 6.8 % | 0.24 ms | 0.18 ms | 32 % |
| MDN article | 214,573 | 21.3 % | 0.25 ms | 0.20 ms | 23 % |
| wordpress.org | 185,833 | 5.2 % | 0.20 ms | 0.14 ms | 46 % |
| nginx documentation | 157,542 | 29.2 % | 0.23 ms | 0.18 ms | 31 % |
| PHP manual page | 122,079 | 22.9 % | 0.18 ms | 0.15 ms | 27 % |
| Hacker News | 32,241 | 14.2 % | 0.06 ms | 0.05 ms | 10 % |
| all 31 pages | 11,494,821 | 9.4 % | 13.02 ms | 9.68 ms | 34 % |

That is 883 MB/s in C and 1,187 MB/s with NEON. Pages with long attribute values
and long runs of text gain most; a page of short tags spends its time in the
tag parser, which is C. The x86-64 code is checked for correctness only: there
are no x86 timings yet.

## Size

The same 31 pages (`test/fetch-corpus.sh`), in bytes. Run `make bench` to
reproduce.

| | raw | gzip -6 | brotli -5 | time |
|---|---:|---:|---:|---:|
| original | 11,494,821 | 1,904,390 | 1,528,622 |  |
| Flickschusterei, `safe` | 11,224,959 | 1,878,307 | 1,510,396 | 5.66 ms |
| Flickschusterei, `standard` | 10,640,425 | 1,846,038 | 1,494,129 | 9.30 ms |
| Flickschusterei, `max` | 10,410,377 | 1,835,063 | 1,485,812 | 9.84 ms |
| Flickschusterei, `max` and `comments all` | 10,373,729 | 1,831,903 | 1,482,901 | 9.86 ms |
| minify-html 0.18.1, HTML only | 10,556,334 | 1,845,554 | 1,495,325 | 71.1 ms |
| minify-html 0.18.1, with CSS and JS | 10,386,324 | 1,836,080 | 1,488,135 | 98.6 ms |
| tdewolff/minify 2.24.8, with CSS and JS | 10,293,529 | 1,827,629 | 1,490,530 | 130 ms |
| html-minifier-terser 7.2, HTML only | 10,894,619 | 1,856,938 | 1,498,982 | 1,204 ms |
| html-minifier-terser 7.2, with CSS and JS | 10,710,892 | 1,843,440 | 1,486,894 | 2,589 ms |

Most of these pages arrive minified already, so the totals understate what a
hand-written template gains. minify-html removes every comment, so `comments
all` is the like-for-like row. The other tools need the whole document in memory.

### What the bolder features add

Corpus totals and the time of the core (`node bench/features.mjs`, Apple M4,
one core, 16 KiB chunks):

| | raw | gzip -6 | brotli -5 | time | throughput |
|---|---:|---:|---:|---:|---:|
| `safe` | 11,224,959 | 1,878,307 | 1,510,396 | 5.67 ms | 2,029 MB/s |
| `standard` | 10,640,425 | 1,846,038 | 1,494,129 | 9.26 ms | 1,242 MB/s |
| `max` | 10,410,377 | 1,835,063 | 1,485,812 | 9.86 ms | 1,165 MB/s |
| `max` without `js_rewrite` | 10,539,256 | 1,838,996 | 1,488,648 | 9.63 ms | 1,194 MB/s |
| `max` without `lenient` | 10,452,884 | 1,838,271 | 1,487,832 | 9.45 ms | 1,216 MB/s |
| `max` without `entities` | 10,424,624 | 1,836,016 | 1,486,619 | 9.76 ms | 1,178 MB/s |

`js_rewrite` depends on the page: most of its gain comes from nytimes.com, which
embeds its data as one large object. Timings vary by a few percent between
runs; the tables come from different runs.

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
JavaScript ASTs (acorn) and the CSS tokens (css-tree), for 166 hand-written
cases and the corpus at all three levels and in two more configurations. Under AddressSanitizer each input
is also cut into small chunks and must give the same bytes as in one piece.
`make fuzz` mutates corpus pages and checks the same. `make soup` throws random
strings of tags, CSS and JavaScript tokens at it. `test/servers.sh` builds both
modules and compares what nginx and Apache deliver with the command line tool.
`test/cli.sh`, part of `make test`, covers the tool itself.
