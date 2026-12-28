# Benchmarks

## Size and time

31 real pages (`test/fetch-corpus.sh`), in bytes. Run `make bench` to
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

## Where another tool is ahead, and why that stays

A minifier runs on every response, unattended, on pages its author has never
seen. So Flickschusterei only makes a change when the bytes in front of it
show that the page stays the same, and leaves a script alone when they do not.
The other tools go further in three places, and each is a risk they take for
you:

- **Comments.** minify-html and tdewolff/minify delete the markers that React,
  Vue and Svelte hydrate by, unless you tell them to keep every comment.
  html-minifier-terser does so with `removeComments`, unless you list the
  exceptions yourself. Flickschusterei tells markers from prose by default
  (`comments safe`).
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
([more ideas left out](transformations.md#looked-at-and-left-out)).

## What the bolder features add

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
