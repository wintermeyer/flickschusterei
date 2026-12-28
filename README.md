# Flickschusterei

An HTML minifier for nginx, Apache and the command line.

HTML minifiers are a solution to a problem that should not exist in the first
place: HTML pages that are larger than they need to be. But we live in an
imperfect world. Many CMSs and other programs generate bloated HTML, which hurts
web performance. Flickschusterei is an HTML minifier so fast that you can add it
as a filter to nginx and Apache.

Flickschusterei is for you if you are a web performance freak: if every bit
counts and you want to serve the fastest page possible.

## Faster and smaller

Flickschusterei is late to the party. Similar tools have been around for years,
but they are much slower. We tested them all on 31 real pages, from Hacker News
to The New York Times, with CSS and JavaScript minification switched on:

| | HTML saved<br>(bigger is better) | Time per page<br>(smaller is better) | Relative time<br>(smaller is better) |
|---|---:|---:|---:|
| **Flickschusterei `max`** | **10.4 %** | **0.56 ms** | **100 %** |
| **Flickschusterei `standard`** | **7.4 %** | **0.32 ms** | **57 %** |
| [minify-html](https://github.com/wilsonzlin/minify-html) | 9.3 % | 3.1 ms | 550 % |
| [tdewolff/minify](https://github.com/tdewolff/minify) | 10.1 % | 4.1 ms | 740 % |
| [html-minifier-terser](https://github.com/terser/html-minifier-terser) | 6.5 % | 87 ms | 15,400 % |

**`max` saves the most HTML and is still five times as fast as the quickest of
the others.** After Brotli, `standard` already matches minify-html in a tenth of
the time.

Average of the 31 pages (371 KB of HTML each) on one core of an Apple M4,
*Relative time* compares with `max`. More in [benchmarks.md](docs/benchmarks.md).

## What it saves on real pages

Level `max` on an Apple M4, one core. *HTML saved* compares the page before
compression, *Download saved* the page after Brotli:

| Page | HTML in bytes | HTML saved | Download saved | Time |
|---|---:|---:|---:|---:|
| spiegel.de | 1,854,849 | 3.4 % | 1.6 % | 3.26 ms |
| tagesschau.de | 1,627,237 | 30.4 % | 9.5 % | 1.24 ms |
| nytimes.com | 1,571,327 | 10.9 % | 4.8 % | 4.75 ms |
| heise.de | 912,729 | 3.3 % | 1.3 % | 0.94 ms |
| bbc.com/news | 386,723 | 3.5 % | 1.6 % | 0.35 ms |
| Wikipedia article (en) | 372,595 | 5.9 % | 3.7 % | 0.39 ms |
| GitHub repository page | 369,748 | 7.0 % | 3.6 % | 0.47 ms |
| Apache manual page | 315,224 | 12.6 % | 9.3 % | 0.41 ms |
| Python manual page | 257,722 | 7.1 % | 4.8 % | 0.40 ms |
| apple.com | 253,564 | 7.4 % | 2.6 % | 0.33 ms |
| MDN article | 214,573 | 21.5 % | 7.7 % | 0.25 ms |
| wordpress.org | 185,833 | 5.8 % | 4.3 % | 0.27 ms |
| nginx documentation | 157,542 | 29.2 % | 5.8 % | 0.18 ms |
| PHP manual page | 122,079 | 23.4 % | 9.0 % | 0.17 ms |
| Hacker News | 32,241 | 14.2 % | 3.1 % | 0.05 ms |
| all 31 pages | 11,494,821 | 10.4 % | 3.4 % | 17.36 ms |

## Levels

You choose how far it goes. The default touches as little as possible.

| Level | What goes | What to expect |
|---|---|---|
| `safe` (default) | comments, repeated whitespace in text | tags, scripts and styles stay as they are, byte for byte |
| `standard` | also quotes, optional tags, default attributes, comments and whitespace in CSS, JavaScript and JSON | valid HTML, the same document tree |
| `max` | also whitespace next to block elements, end tags the parser closes anyway (`lenient`), shorter scripts (local variables renamed) and SVG paths | looks the same unless the layout uses the gap between blocks; read [Things to know](docs/configuration.md#things-to-know) first |

Start with `safe`, go to `standard`, and try `max` on a test system. Single
features can be [switched off](docs/configuration.md#switching-things-off).

## Quick start

### Command line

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

### nginx

```sh
./configure --with-compat --with-cc-opt=-O2 --add-dynamic-module=/path/to/flickschusterei/nginx
make modules
```

```nginx
load_module modules/ngx_http_flickschusterei_filter_module.so;

http {
    flickschusterei on;
    flickschusterei_level standard;
    gzip on;
}
```

[All directives](docs/configuration.md#nginx)

### Apache

```sh
apache/build.sh /path/to/apxs
```

```apache
LoadModule flickschusterei_module modules/mod_flickschusterei.so
Flickschusterei On
FlickschustereiLevel standard
FlickschustereiFeatures -js_rename +sort_class
```

[All directives](docs/configuration.md#apache)

## Before you switch it on

- `max` removes the whitespace between block elements. A layout that relies on
  the gap between `inline-block` blocks changes.
- `max` renames local variables in scripts. Code that reads the name or the
  source text of a function, or finds its arguments by their names, breaks.
- The setting `comments all` breaks pages hydrated by React, Vue or Svelte. No
  level turns it on.
- A response that is already compressed is skipped. Let nginx or Apache do the
  compressing.

[Things to know](docs/configuration.md#things-to-know) has the complete list.

## More

- [Configuration](docs/configuration.md): every directive and switch, logging
- [Transformations](docs/transformations.md): what goes, and why that is safe
- [Benchmarks](docs/benchmarks.md): the comparison with other tools in detail
- [Development](docs/development.md): assembler and tests

## License

[MIT](LICENSE)
