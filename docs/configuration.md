# Configuration

Installation and a minimal setup are in the [README](../README.md#quick-start).

## Switching things off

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

## nginx

Configure with `--add-module` instead of `--add-dynamic-module` to link it
statically. Both builds place the filter after SSI,
`sub_filter` and `charset`, and before gzip.

| Directive | Default | |
|---|---|---|
| `flickschusterei on\|off` | `off` | |
| `flickschusterei_level safe\|standard\|max` | `safe` | see [Levels](../README.md#levels) |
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

Besides `Flickschusterei`, `FlickschustereiLevel` and `FlickschustereiFeatures`
there are `FlickschustereiWhitespace`, `FlickschustereiComments`, `FlickschustereiTypes`, `FlickschustereiKeepComment`,
`FlickschustereiMaxTagSize` and `FlickschustereiMaxScriptSize`. The filter runs after `mod_include` and
`mod_substitute` and before `mod_deflate`. Setting the environment variable
`no-flickschusterei` skips a request.

To log what it does, read the notes it leaves on each minified response. They
mean the same as the [nginx variables](#logging-what-it-does):

```apache
LogFormat "%U %{flickschusterei-bytes-in}n %{flickschusterei-bytes-out}n %{flickschusterei-saved}n %{flickschusterei-time-ms}n" flickschusterei
CustomLog logs/flickschusterei.log flickschusterei "expr=-n note('flickschusterei-bytes-in')"
```

## Never larger

The output never has more bytes than the input. A compressor can still turn fewer
bytes into more, by chance. On the 31 test pages that happened to `safe` only, on 7
of them, by 578 bytes at most. If you name the compressor, both versions go
through it, and the original comes out when the result would be larger:

```sh
flickschusterei -ri -l max --compressor='brotli -c' public/
```

The server modules cannot do that: they send the start of a page before they have
seen its end.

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
  to the response after this filter. [transformations.md](transformations.md)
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
- A script that `js_rename` or `js_syntax` works on is collected, up to 1 MiB, and
  sent when its end tag has arrived, not bit by bit.
- From `standard` on, JavaScript is read by a lexer, not a parser. A line that starts
  with a regular expression literal, after a line like `let x` without a
  semicolon, is taken for a division, and runs of spaces in the literal shrink.
- `Content-Length` goes, and a strong `ETag` becomes weak.
- `<!--flickschusterei:off-->` and `<!--flickschusterei:on-->` switch it off
  for a region.
- Tested with gzip and `mod_deflate`. ngx_brotli is untested; the Brotli numbers
  here come from compressing the output of the command line tool.
