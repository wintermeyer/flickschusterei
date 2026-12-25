# Flickschusterei

Minifies HTML inside the web server, as the response streams out, or as a
command line tool for files and pipes. One C99 core without dependencies,
wrapped as an nginx filter module, an Apache 2.4 output filter and a program. In
the server it handles whatever produces the HTML: static files, PHP, Rails
behind a proxy, SSI.

Up to level `standard` the core holds one tag at most. Level `max` also collects
each script, up to 1 MiB, to rename its variables. The output is
never longer than the input.

## What it brings

The home page of The New York Times, 1,571,327 bytes of HTML, through four
minifiers. *Transfer* is what travels to the visitor: servers compress HTML,
the browser unpacks it, and these numbers are the page after Brotli. *Saved* is
how much smaller that download gets. *Time* is what the minifier needs for the
page, and the last column sets it against Flickschusterei at `max`.

| | Page | Transfer (Brotli) | Saved | Time | Time, `max` = 100 % |
|---|---:|---:|---:|---:|---:|
| original | 1,571,327 | 167,389 | | | |
| **Flickschusterei, `safe`** (default) | 1,570,496 | 167,574 | -0.1 % | 0.29 ms | 6 % |
| **Flickschusterei, `standard`** | 1,537,941 | 163,814 | 2.1 % | 1.33 ms | 29 % |
| **Flickschusterei, `max`** | 1,399,683 | 159,342 | **4.8 %** | 4.54 ms | 100 % |
| minify-html, HTML only | 1,549,247 | 167,257 | 0.1 % | 4.1 ms | 90 % |
| minify-html, with CSS and JS | 1,411,509 | 162,662 | 2.8 % | 13.3 ms | 293 % |
| tdewolff/minify, with CSS and JS | 1,403,081 | 159,890 | 4.5 % | 17.6 ms | 388 % |
| html-minifier-terser, HTML only | 1,550,331 | 167,106 | 0.2 % | 74.2 ms | 1,634 % |
| html-minifier-terser, with CSS and JS | 1,404,000 | 159,529 | 4.7 % | 678 ms | 14,938 % |

All of them keep the 142 comments that this page needs: React, Vue and Svelte
find their place in server-rendered HTML by comments like `<!---->` and
`<!--[-->`. Left to themselves the other tools delete every comment, and the
page no longer hydrates. That bug buys them up to 320 bytes. For a page
without such a framework, the same contest with every comment removed:

| | Page | Transfer (Brotli) | Saved | Time | Time, `max` = 100 % |
|---|---:|---:|---:|---:|---:|
| **Flickschusterei, `max`, `comments all`** | 1,398,422 | 159,147 | **4.9 %** | 4.55 ms | 100 % |
| minify-html, with CSS and JS | 1,410,019 | 162,646 | 2.8 % | 13.5 ms | 297 % |
| tdewolff/minify, with CSS and JS | 1,401,591 | 159,597 | 4.7 % | 17.5 ms | 385 % |
| html-minifier-terser, with CSS and JS | 1,402,839 | 159,209 | 4.9 % | 698 ms | 15,347 % |

What that means:

- **It gives the smallest download both ways,** 187 bytes ahead of
  html-minifier-terser with the comments and 62 without them.
- **It is the fastest by far.** The tool that comes closest in size needs 149
  times as long. Only minify-html without CSS and JavaScript is a little
  quicker than `max`, and it saves 0.1 %.
- **`safe` does nothing for this page.** It finds 831 spare bytes, and Brotli
  happens to pack the shorter page 185 bytes worse. The command line tool can
  rule that out ([Never larger](#never-larger)).
- **Your page may gain more.** The Times serves mostly script, and well built
  already. At `max` the download of a PHP manual page shrinks by 9.0 %, that of
  tagesschau.de by 9.5 %.

Snapshot of 2026-11-03 from the Internet Archive, Apple M4, one core, Brotli
quality 5, a usual setting for pages compressed on the fly;
`node bench/compare.mjs nyt` reproduces it.

## Levels

You choose how far it goes. The default touches as little as possible.

| Level | What goes | What to expect |
|---|---|---|
| `safe` (default) | comments, repeated whitespace in text | tags, scripts and styles stay as they are, byte for byte |
| `standard` | also quotes, optional tags, default attributes, comments and whitespace in CSS, JavaScript and JSON | valid HTML, the same document tree |
| `max` | also whitespace next to block elements, end tags the parser closes anyway (`lenient`), shorter scripts (local variables renamed) and SVG paths | looks the same unless the layout uses the gap between blocks; read [Things to know](#things-to-know) first |

Start with `safe`, go to `standard`, and try `max` on a test system.

### Switching things off

Every feature has a switch that wins over the level. To leave JavaScript alone,
byte for byte, but do everything else:

```sh
flickschusterei -l max --disable=js,attr-js index.html
```
```nginx
flickschusterei_level max;
flickschusterei_js off;        # <script>, whatever the other js_ switches say
flickschusterei_attr_js off;   # onclick="" and the like
```
```apache
FlickschustereiLevel max
FlickschustereiFeatures -js -attr_js
```

To minify scripts but keep every name in them, switch off only `js_rename`. The
same works for `css` and `attr_css`, `json`, the `svg_` features and all others
in the [table](#nginx).

## Command line

```sh
make && sudo make install                   # program and manual page

flickschusterei index.html > small.html     # one file, level safe
flickschusterei -l max index.html > s.html  # go further
curl -s https://example.com/ | flickschusterei | brotli -c > page.html.br
flickschusterei -rn public/                 # what would a whole site save?
flickschusterei -riv public/                # do it, all .html and .htm files
flickschusterei --in-place=.orig index.html # keep the original
```

It reads standard input when no file is given and passes a pipe on as it
arrives. `-i` swaps each file in one step, keeps its mode, and does not touch
files that would not change. Messages go to standard error; the exit status is 0,
1 if a file failed, or 2 for wrong usage. `man flickschusterei` has the rest.

### Never larger

The output never has more bytes than the input. A compressor can still turn fewer
bytes into more, by chance. On the 31 test pages that happened to `safe` only, on 7
of them, by 578 bytes at most. If you name the compressor, both versions go
through it, and the original comes out when the result would be larger:

```sh
flickschusterei -ri -l max --compressor='brotli -c' public/
```

The server modules cannot do that: they send the start of a page before they have
seen its end.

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
  Up to `standard` JavaScript loses comments and whitespace, no more.
- shortens scripts at `max`: local variables get short names (`js_rename`),
  `if(a){b()}` becomes `if(a)b()` and `true` becomes `!0` (`js_syntax`),
  `{"a":1}` becomes `{a:1}` (`js_rewrite`), and strings get the quotes that need
  fewer backslashes (`js_quotes`).
- shortens SVG at `max`: path data (`svg_path`), `<path></path>` (`svg_close`)
  and the `xmlns` that HTML ignores (`svg_xmlns`).
- sorts attributes: `class` first, values that never repeat last. That helps
  Brotli.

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
| `flickschusterei_max_script_size` | `1m` | longer scripts are not collected, so `js_rename` and `js_syntax` skip them |
| `flickschusterei_<feature> on\|off` | from the level | |

`safe` and `standard` collapse whitespace, `max` is `aggressive`; comments are
`safe` in all three. A location inherits the level and the single settings
separately, and a single setting wins over the level.

| Features | On from |
|---|---|
| `control_comments` | `safe` |
| `attr_quotes`, `attr_empty`, `attr_bool`, `attr_default`, `attr_class`, `attr_css`, `attr_js`, `attr_entities`, `entities`, `self_close`, `end_tags`, `start_tags`, `css`, `js`, `json`, `sort_attrs`, `lowercase` | `standard` |
| `lenient`, `js_rewrite`, `js_quotes`, `js_rename`, `js_syntax`, `svg_path`, `svg_close`, `svg_xmlns` | `max` |
| `sort_class`, `keep_newlines`, `keep_bang_comments` | never |

### Logging what it does

Nothing is logged unless you ask for it. Five variables describe each minified
response:

| Variable | |
|---|---|
| `$flickschusterei_bytes_in` | bytes of HTML that came in |
| `$flickschusterei_bytes_out` | bytes that went out |
| `$flickschusterei_saved` | the difference in percent of the input, like `10.9` |
| `$flickschusterei_ratio` | input divided by output, like `$gzip_ratio` |
| `$flickschusterei_time_ms` | time spent in the minifier, in milliseconds, like `4.541` |

```nginx
log_format flickschusterei '$uri $flickschusterei_bytes_in $flickschusterei_bytes_out '
                           '$flickschusterei_saved $flickschusterei_time_ms';
access_log /var/log/nginx/flickschusterei.log flickschusterei if=$flickschusterei_bytes_in;
```

`if=` leaves out the responses that were not minified. The sizes are those
before gzip or Brotli, so the download shrinks by less than `saved` says;
`$gzip_ratio` and `$bytes_sent` in the same line show what remains. The time
is that of the minifier alone, not of the request.

## Apache

```sh
apache/build.sh /path/to/apxs
```

```apache
LoadModule flickschusterei_module modules/mod_flickschusterei.so
Flickschusterei On
FlickschustereiLevel standard
FlickschustereiFeatures -js_rename +sort_class
```

Also `FlickschustereiWhitespace`, `FlickschustereiComments`, `FlickschustereiTypes`, `FlickschustereiKeepComment`,
`FlickschustereiMaxTagSize` and `FlickschustereiMaxScriptSize`. The filter runs after `mod_include` and
`mod_substitute` and before `mod_deflate`. Setting the environment variable
`no-flickschusterei` skips a request.

To log what it does, read the notes it leaves on each minified response. They
mean the same as the [nginx variables](#logging-what-it-does):

```apache
LogFormat "%U %{flickschusterei-bytes-in}n %{flickschusterei-bytes-out}n %{flickschusterei-saved}n %{flickschusterei-time-ms}n" flickschusterei
CustomLog logs/flickschusterei.log flickschusterei "expr=-n note('flickschusterei-bytes-in')"
```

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
- The `js_` features (level `max`) keep what a script does, not how it is spelled.
  Turn them off if something reads the text of a script, such as a scraper that
  cuts JSON out of `window.data = {…}`.
- `js_rename` never touches globals, exports or a script with `eval` or `with`.
  But `f.name` and `f.toString()` of a local function give other results, and
  code that finds its arguments by their names breaks (AngularJS 1 without
  `$inject`; names that start with `$` stay).
- A script that `js_rename` or `js_syntax` works on is sent when its end tag has
  arrived, not bit by bit.
- From `standard` on, JavaScript is read by a lexer, not a parser. A line that starts
  with a regular expression literal, after a line like `let x` without a
  semicolon, is taken for a division, and runs of spaces in the literal shrink.
- `Content-Length` goes, and a strong `ETag` becomes weak.
- `<!--flickschusterei:off-->` and `<!--flickschusterei:on-->` switch it off
  for a region.
- Tested with gzip and `mod_deflate`. ngx_brotli is untested; the Brotli numbers
  here come from compressing the output of the command line tool.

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
`HTMLDocumentParserFastPath.cpp`. On NEON `text_copy` goes one step further:
every byte it stops at lies below 64, so one lookup in a table of 64 bytes
classifies a block.

`make checkasm` compares each assembler version with its C reference at every
length up to 300 bytes, with input and output ending right before an unreadable
page. The test suite and the fuzzer also demand the same output bytes from
both. `test/x86.sh` runs all of it for x86-64 under qemu-user.

Time per call on an Apple M4 (`build/checkasm-bench --bench`):

| Kernel | 32 bytes, C | 32 bytes, NEON | 1,024 bytes, C | 1,024 bytes, NEON |
|---|---:|---:|---:|---:|
| `text_copy` | 14.0 ns | 3.0 ns (4.6x) | 374.5 ns | 34.0 ns (11.0x) |
| `copy_until` | 9.9 ns | 2.5 ns (4.0x) | 277.9 ns | 28.3 ns (9.8x) |
| `attr_span` | 10.2 ns | 3.2 ns (3.1x) | 274.7 ns | 36.6 ns (7.5x) |

Real pages gain less, because their pieces are short: half of all attribute
values in the corpus are 13 bytes or less, half of all text runs 4 or less.
A kernel for whitespace runs was dropped, it made no measurable difference.

Whole pages at level `max`, same binary, `--cpu c` against NEON (`node bench/kernels.mjs`,
one core, 16 KiB chunks). The pages take turns, so that the branch predictor
cannot learn one by heart, and the fastest pass of each counts:

| Page | Bytes | Saved | C | NEON | Gain |
|---|---:|---:|---:|---:|---:|
| spiegel.de | 1,854,849 | 3.4 % | 3.80 ms | 3.26 ms | 17 % |
| tagesschau.de | 1,627,237 | 30.4 % | 1.82 ms | 1.24 ms | 47 % |
| nytimes.com | 1,571,327 | 10.9 % | 4.96 ms | 4.75 ms | 4 % |
| heise.de | 912,729 | 3.3 % | 1.24 ms | 0.94 ms | 33 % |
| bbc.com/news | 386,723 | 3.5 % | 0.46 ms | 0.35 ms | 29 % |
| Wikipedia article (en) | 372,595 | 5.9 % | 0.48 ms | 0.39 ms | 25 % |
| GitHub repository page | 369,748 | 7.0 % | 0.56 ms | 0.47 ms | 19 % |
| Apache manual page | 315,224 | 12.6 % | 0.57 ms | 0.41 ms | 38 % |
| Python manual page | 257,722 | 7.1 % | 0.48 ms | 0.40 ms | 22 % |
| apple.com | 253,564 | 7.4 % | 0.40 ms | 0.33 ms | 24 % |
| MDN article | 214,573 | 21.5 % | 0.30 ms | 0.25 ms | 22 % |
| wordpress.org | 185,833 | 5.8 % | 0.32 ms | 0.27 ms | 19 % |
| nginx documentation | 157,542 | 29.2 % | 0.25 ms | 0.18 ms | 33 % |
| PHP manual page | 122,079 | 23.4 % | 0.21 ms | 0.17 ms | 22 % |
| Hacker News | 32,241 | 14.2 % | 0.06 ms | 0.05 ms | 11 % |
| all 31 pages | 11,494,821 | 10.4 % | 20.74 ms | 17.36 ms | 20 % |

That is 554 MB/s in C and 662 MB/s with NEON. The parser behind `js_rename` and
`js_syntax` is C and takes 25 % of the time. Pages with long attribute values
and long runs of text gain most; a page of short tags spends its time in the
tag parser, which is C. The x86-64 code is checked for correctness only: there
are no x86 timings yet.

## Size

The same 31 pages (`test/fetch-corpus.sh`), in bytes. Run `make bench` to
reproduce.

| | raw | Brotli | saved after Brotli | time |
|---|---:|---:|---:|---:|
| original | 11,494,821 | 1,528,622 | | |
| Flickschusterei, `safe` | 11,224,959 | 1,510,396 | 1.2 % | 5.20 ms |
| Flickschusterei, `standard` | 10,640,593 | 1,492,272 | 2.4 % | 9.84 ms |
| Flickschusterei, `max` | 10,298,790 | 1,476,515 | 3.4 % | 17.4 ms |
| minify-html 0.18.1, HTML only | 10,598,396 | 1,500,171 | 1.9 % | 70.8 ms |
| minify-html 0.18.1, with CSS and JS | 10,428,386 | 1,492,574 | 2.4 % | 95.6 ms |
| tdewolff/minify 2.24.8, with CSS and JS | 10,335,893 | 1,495,396 | 2.2 % | 128 ms |
| html-minifier-terser 7.2, HTML only | 10,929,926 | 1,501,549 | 1.8 % | 1,214 ms |
| html-minifier-terser 7.2, with CSS and JS | 10,746,199 | 1,489,696 | 2.5 % | 2,682 ms |
| *every comment removed:* | | | | |
| Flickschusterei, `max` and `comments all` | 10,262,097 | 1,473,706 | 3.6 % | 17.4 ms |
| minify-html 0.18.1, with CSS and JS | 10,386,324 | 1,488,135 | 2.6 % | 95.5 ms |
| tdewolff/minify 2.24.8, with CSS and JS | 10,293,529 | 1,490,530 | 2.5 % | 128 ms |
| html-minifier-terser 7.2, with CSS and JS | 10,710,892 | 1,486,894 | 2.7 % | 2,682 ms |

Most of these pages arrive minified already, so the totals understate what a
hand-written template gains. In the upper rows every tool keeps the comments
that frameworks hydrate by (`bench/tools.mjs`); minify-html and tdewolff/minify
can only keep all comments or none. The other tools need the whole document in
memory.

Either way it gives the smallest download on 26 of the 31 pages
(`node bench/pages.mjs`). On phoenixframework.org and zeit.de another tool is
up to 9 bytes ahead, on hexdocs.pm and svelte.dev 65, on the Cloudflare page of
stackoverflow.com 124.

### Where another tool is ahead, and why that stays

A minifier runs on every response, unattended, on pages its author has never
seen. So Flickschusterei only makes a change when the bytes in front of it
show that the page stays the same, and leaves a script alone when they do not.
The other tools go further in three places, and each is a risk they take for
you:

- **Comments.** They delete all of them. A page rendered by React, Vue or
  Svelte then no longer hydrates. `comments safe`, the default, keeps the
  comments that look like markers.
- **`\u003C` in strings.** They write every one as `<`. If `/script` follows,
  the script ends right there and the rest of the string becomes markup, which
  is what the escape was put there to prevent. Flickschusterei writes `<` only
  where that cannot happen.
- **Moving code.** html-minifier-terser puts constants and functions where
  they are used, which is its lead on hexdocs.pm and most of its lead in
  scripts elsewhere. To do that terser assumes things about the program that
  it cannot check, and lists them in its README under "Compiler assumptions":
  among them that `toString()` and `valueOf()` have no side effects and that
  reading or writing a property has none. A script that breaks one of them
  behaves differently afterwards, without a warning. `js_rename` and
  `js_syntax` share a single one with it, that nobody reads the name or the
  source text of a function, and none of the others.

The 124 bytes on the Cloudflare page come from tdewolff/minify writing a Base64
image as text. Nothing is known to be wrong with that. It means decoding
content and writing it again under other escaping rules, for one page of 31,
and a mistake there is a missing image
([more ideas left out](docs/transformations.md#looked-at-and-left-out)).

### What the bolder features add

Corpus totals and the time of the core (`node bench/features.mjs`, Apple M4,
one core, 16 KiB chunks):

| | raw | Brotli | time | throughput |
|---|---:|---:|---:|---:|
| `safe` | 11,224,959 | 1,510,396 | 5.15 ms | 2,231 MB/s |
| `standard` | 10,640,593 | 1,492,272 | 9.71 ms | 1,184 MB/s |
| `max` | 10,298,790 | 1,476,515 | 17.47 ms | 658 MB/s |
| `max` without `js_rename` | 10,306,260 | 1,477,501 | 16.80 ms | 684 MB/s |
| `max` without `js_syntax` | 10,301,137 | 1,476,525 | 17.35 ms | 662 MB/s |
| `max` without `js_rewrite` | 10,437,269 | 1,480,306 | 17.14 ms | 671 MB/s |
| `max` without `svg_path` | 10,351,953 | 1,480,038 | 15.64 ms | 735 MB/s |
| `max` without `lenient` | 10,343,538 | 1,478,829 | 17.12 ms | 671 MB/s |
| `max` without `entities` | 10,313,037 | 1,477,308 | 17.35 ms | 663 MB/s |

The scripts of these pages are mostly minified already, so `js_rename` finds
little. Most of the gain of
`js_rewrite` comes from nytimes.com, which embeds its data as one large object.
Timings vary by a few percent between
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
JavaScript ASTs (acorn, eslint-scope) and the CSS tokens (css-tree), for 230 hand-written
cases and the corpus at all three levels and in two more configurations. Under AddressSanitizer each input
is also cut into small chunks and must give the same bytes as in one piece.
`make fuzz` mutates corpus pages and checks the same. `make soup` throws random
strings of tags, CSS and JavaScript tokens at it, and random programs. `test/servers.sh` builds both
modules and compares what nginx and Apache deliver with the command line tool.
`test/cli.sh`, part of `make test`, covers the tool itself, and
`test/switches.mjs` every feature alone and every feature left out.

`node test/test262.mjs DIR` runs the ECMAScript conformance tests (a checkout of
tc39/test262) before and after minifying: 23,706 tests, no difference.
