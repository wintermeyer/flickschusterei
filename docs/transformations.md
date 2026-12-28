# What Flickschusterei removes, and why that is safe

Every step below takes bytes away and leaves the DOM as it was. This file says
which rule of the HTML parser each step leans on, where the code is, and what
guards it. Two features go further and change scripts, not markup: `js_rename` and
`js_syntax` keep what a script does, not its text. The rules are quoted from the
[HTML Standard, parsing chapter](https://html.spec.whatwg.org/multipage/parsing.html)
(read on 2026-12-24) and were checked against Blink, Chrome's engine, in
`third_party/blink/renderer/core/html/parser/` on the `main` branch of the same
day. All current browsers implement the same algorithm, so what holds for
Chrome holds for Firefox and Safari.

Two kinds of steps exist:

- **Conforming.** The output is valid HTML. Everything except `lenient`; level
  `standard` has all of these but the `js_` and `svg_` features and `aggressive`
  whitespace.
- **Lenient.** The output contains parse errors that the standard tells every
  parser how to recover from. A validator complains, a browser builds the same
  tree. Feature `lenient`, on at level `max`.

## In short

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

## Conforming steps

| Step | Feature | Rule it uses |
|---|---|---|
| Whitespace collapsed, dropped next to block tags | `whitespace` | rendering, not parsing; `collapse` keeps the DOM exact |
| Comments removed | `comments` | comments are nodes nobody reads, except hydration markers, which `safe` keeps |
| `</p>`, `</li>`, `<body>` and friends omitted | `end_tags`, `start_tags` | "Optional tags" in the syntax chapter |
| `class="a"` becomes `class=a` | `attr_quotes` | unquoted attribute value syntax |
| `"{&quot;a&quot;:1}"` becomes `'{"a":1}'` | `attr_entities` | the other quote needs no escaping |
| `&amp;` `&gt;` and quotes decoded | `entities` | see below |
| `{"a":1}` becomes `{a:1}`, `\u002F` becomes `/`, `\u003C` becomes `<` | `js_rewrite` | see below; level `max` |
| CSS, JavaScript, JSON without comments and spare whitespace | `css`, `js`, `json` | their own token rules; nothing is renamed |
| `'it\'s'` becomes `"it's"` | `js_quotes` | same string value; level `max` |
| Local variables renamed | `js_rename` | see below; level `max` |
| `if(a){b()}` becomes `if(a)b()`, `true` becomes `!0` | `js_syntax` | see below; level `max` |
| `M 10 , 20 L 30 , 40` becomes `M10 20 30 40` | `svg_path` | see below; level `max` |
| `<path></path>` becomes `<path/>` | `svg_close` | "self-closing flag" in foreign content; level `max` |
| `xmlns` on `<svg>` dropped | `svg_xmlns` | the parser sets the namespace itself; level `max` |
| `class` first, `alt content href id src srcset title` last, the rest by name | `sort_attrs` | order means nothing; 1,988 bytes after Brotli on the corpus against the alphabet alone |

### `entities`

A character reference is only needed where the character itself would mean
something. The tokenizer decides that, and it is strict about very little.

In text (data state), only `<` and `&` are special. `html_tokenizer.cc`,
`kDataState`: `&` starts a reference, `<` a tag, everything else is emitted.
So in text:

    &gt;  &quot;  &#39;  &apos;  &#34;  &#x27;  &#x22;   become   >  "  '

`&lt;` and `&amp;` stay in text. Deciding about `&amp;` would need the bytes
after it, which may be in the next chunk.

In a quoted attribute value, `<` and `>` are ordinary, and so is the quote the
value is not wrapped in:

    title="a &gt; b, it&#39;s"   becomes   title="a > b, it's"

`&lt;` stays, although the parser would not mind. With scripting on, the content
of `<noscript>` is raw text up to the next `</noscript`, wherever it stands. A
decoded `&lt;/noscript&gt;` in an attribute would end it, and what follows
would run as markup. For the same reason a tag with a literal
`</noscript` in a value is passed on as it is.

`&amp;` becomes `&` where the text after it cannot be read as a reference
again. The standard's named character reference state has a rule for exactly
this ("for historical reasons"): inside an attribute, a name without `;` that
is followed by `=` or a letter or digit is not decoded. `html_entity_parser.cc`
has the same test. Flickschusterei uses it narrowly:

    href="/w?a=1&amp;b=2"      becomes   href=/w?a=1&b=2     name, then '='
    title="a &amp; b"          becomes   title="a & b"       no name at all
    title="&amp;copy; &amp;#39;"   stays                     would become © and '

Code: `decode_refs()` for attributes, `text_refs()` for text. A reference cut
in two by a chunk boundary waits for its second half (`text_ref_tail()`), so
the output never depends on how the response was chunked.

### CSS and JavaScript

A comment ends the token before it, so removing one must not join its
neighbours: `and/**/(` would become a function, `5/**/%` a percentage. Where
the two sides could join, `/**/` stays. The table `CSSB` in `flick.c` says
which bytes cannot. Whitespace goes around `>` and `~` too, but not before
`=` (`~=`) or after `-` (`-->`), and it stays around `+`, which `calc()` needs.

A line break in JavaScript stays where it may end a statement, and after a
number that ends in a dot (`1.`). A `.5` keeps its distance from the word before
it. U+00A0, U+FEFF, U+2028 and the other Unicode spaces count as whitespace
when the lexer decides whether a slash starts a regular expression.

`\u002F` in a string is a slash. Serializers write it so that the data they embed
cannot contain `</script>`, but use it for every slash. It becomes `/`, in JavaScript
and in JSON, unless a `<` or `pt` stands before it: `</script\u002F` would
turn into an end tag. Template literals keep it: a tag
function can see how they were written. nytimes.com has 16,503 of them.

`\u003C` is `<` in the same way, and other minifiers turn every one into `<`.
That can end the script: the HTML tokenizer looks at what follows a `<`. So it
becomes `<` only where no `!`, `sc`, `/sc` or `/no` follows, which leaves
`\u003C/script`, `\u003C/noscript`, `\u003Cscript` and `\u003C!--` as they
are; a `\u002F` right behind the new `<` stays too. svelte.dev has 286 of them.
Code: `esc_run()`, `lt_fits()`, feature `js_rewrite`.

### `{"a":1}` in JavaScript

A key that is a plain ASCII name (up to 40 characters) means the same without
its quotes, `__proto__` included. The lexer has to be sure that it looks at an
object: in `switch(x){case 1,"a":y}` the string is a value, and `a` would be a
variable. So it keeps one bit per open bracket. A `{` counts as an object only
after `=`, `(`, `[`, `,`, `?`, `&`, `|` or `return` on the same line, or after a
`:` that stands inside such a bracket. Everything else counts as a block, and
its strings stay. So do all keys of a script that starts with `{` or `[`: that
is data for `JSON.parse()` whose type was forgotten. `application/json` is never
touched. Code: `js_open()`, `JS_KEY`.

### Renaming local variables: `js_rename`

`src/flick_js.c` reads the whole script with a parser for ECMAScript, notes every
scope, and gives local variables the shortest name that is free in their scope and
in all scopes that use them. These keep their names:

- everything that is visible outside: globals, imports, exports, properties, labels;
- `arguments`, `undefined`, `require`, `exports`, `module` and names that start with
  `$`, which some code reads out of the source of a function;
- functions declared inside a block, and names shared by a parameter or `catch`
  and a `var`, where the scope depends on old rules.

A script stays as it is if it has `eval`, `with`, an HTML comment or an escaped name, if
it nests deeper than 256 levels, if it costs 20 times as much work as any real script
(`spend()`, against scripts written to stall a server), or if the parser does not understand it. A script
with a syntax error keeps the error.

### Shorter statements: `js_syntax`

The same parser removes braces around a single statement (not where an `else` would
change sides, nor around a declaration), brackets around whole values, trailing
commas, empty statements and the name of a function expression that nobody uses. It
joins neighbouring declarations (`var a;var b` to `var a,b`) and writes `!0`, `!1`,
`void 0`, `5e3` and `.5`. `undefined` is only replaced where it is the global one and
its value is read.

### SVG paths: `svg_path`

In `d` and `points` separators go where the next number cannot be read as part of the
last one, and a repeated command letter goes. The numbers stay as they are, and arc
flags keep their separators. A path that would shrink by less than 2 % stays: pages
often carry the same icon a second time in a script, and Brotli needs an exact copy.

### `</p>` without a `<p>`

`</p>` with no open `<p>` creates an empty element. In `<p><i>a<ul></ul></p>`
the `<ul>` has closed the paragraph already, with the `<i>` still open inside
it, so that `</p>` is written. Code: `close_p()`.

### `</head>`

It stays before anything that may stand in the head, such as `<link>` or
`<noscript>`. With scripting on, a `<noscript>` after `</head>` belongs to the
body; without the end tag it would move into the head.

## Lenient steps

### Attribute values without quotes

The syntax chapter forbids `"`, `'`, `=`, `<` and `` ` `` in an unquoted value.
The tokenizer does not care: in the unquoted attribute value state each of
them is a parse error and is appended to the value. Only whitespace and `>`
end it, and a value must not start with a quote, because that opens a quoted
value.

    data-x="a=b"  x="it's"  u="<"    become   data-x=a=b  x=it's  u=<
    y="a>b"  v="a b"  w="'a"         stay quoted

A trailing slash is harmless: `<a href=/docs/>` has the value `/docs/`, the
tag is not self-closing. Code: `C_ENDS` in `start_tag()`.

### End tags that the next end tag implies

    <section><div><span>text</span></div></section>
    <section><div><span>text</section>

For `</section>` the standard says: generate implied end tags, then "pop
elements from the stack of open elements until an HTML element with the same
tag name as the token has been popped". Whatever is still open inside the
section is closed with it. The same sentence stands in the rules for the end
tags of `address article aside blockquote button center details dialog dir div
dl fieldset figcaption figure footer header hgroup listing main menu nav ol
pre search section summary ul`, of `li`, `dd`, `dt`, `p`, `h1` to `h6`, and of
`td` and `th`.

So an end tag can go when the end tag written after it closes its element
anyway. The conditions, all checked in `pend_settle()` and `end_tag()`:

1. **Nothing in between.** Text or a start tag after the dropped tag would
   land inside the element. Dropped comments do not count. Whitespace counts
   unless `aggressive` mode drops it there anyway.
2. **The closer is the parent.** Both tags must match the top of the open
   element stack that Flickschusterei keeps. A stray or misnested end tag
   fails this test and everything is written as it came.
3. **Not the same name.** `</div></div>` stays: the parser pops until *a* div
   is gone, which would be the inner one. For the same reason no heading end
   tag is dropped before another heading's (`</h2>` closes any of `h1` to
   `h6`).
4. **No formatting elements.** `a b big code em font i nobr s small strike
   strong tt u` are left alone on both sides. The parser reopens them after a
   misnested end tag ("reconstruct the active formatting elements"), which
   would change the tree.
5. **An ordinary closer closes ordinary elements only.** For `</span>`,
   `</label>`, `</time>` and the like the rule is "any other end tag": walk up
   the stack, and give up at the first element of the special category. So
   `<span><time>x</time></span>` loses `</time>`, `<span><div>x</div></span>`
   keeps `</div>`.
6. **Nothing with a private rule.** `form`, `template`, `select`, `table` and
   its parts, `object`, `applet`, `marquee`, `button`, `ol`, `ul`, `noscript`,
   raw text elements, and SVG or MathML are never dropped. Some of them bound
   the "in scope" test, some have end tags that do not pop at all (`</form>`
   removes one node, `</body>` only switches the insertion mode).
7. **Elements left open inside are remembered.** If `</dd>` was omitted before
   `</dl>` and `</dl>` is then dropped before an outer `</dd>`, that outer tag
   would close the inner `dd`. Each waiting tag carries the set of elements
   still open inside it (`idset`), and the closer must not match any of them.
8. **`<li>` after a dropped tag.** A start tag `li`, `dd` or `dt` looks for an
   open item to close, and stops at a special element other than `address`,
   `div` and `p`. If such an element was dropped inside an item, the item's
   own end tag is written, not omitted (`is_stopper()`).

A tag that has to stay becomes the closer for the tags before it, so
`</span></div></div></section>` becomes `</div></section>`.

At the end of the document every waiting tag goes. The standard's last step
("The end") pops the whole stack; Blink does it in
`HTMLConstructionSite::ProcessEndOfFile` with `PopAll()`.

Up to 24 tags wait at a time. They are remembered as element ids, not as
bytes, and `FLICK_SLACK` in `flick.h` covers what a later call may still have
to write.

## Looked at and left out

| Idea | Why not |
|---|---|
| No renaming in scripts that are minified already | better on one page, worse on another, nothing in total |
| Quotes around font names, `<meta charset>` for `http-equiv` | no gain after Brotli |
| Base64 images to text | 124 bytes, on one page; content would be decoded and escaped anew |
| Constants and functions moved to where they are used | what terser gains by it rests on assumptions about the program that cannot be checked, see [benchmarks.md](benchmarks.md#where-another-tool-is-ahead-and-why-that-stays) |
| `<!doctypehtml>` | valid recovery, saves 1 byte per page |
| Closing `}` at the end of a style sheet | CSS closes open blocks at end of input; about 120 bytes on 9 MB |
| `0.5` to `.5` in CSS | same number token; about 200 bytes on 9 MB |
| `&amp;` in text | needs lookahead across chunks for about 840 bytes on 9 MB |
| Dropping `class=""`, as minify-html does | removes an attribute, so `[class]` selectors and scripts can tell |
| Shortening old doctypes to `<!doctype html>` | `document.doctype.publicId` changes, and transitional doctypes select limited-quirks mode |
| `&nbsp;` as a raw character | only right if the response is UTF-8, which the filter cannot know |

The byte counts are regex estimates over the minified test corpus, taken when it
had 30 pages (9,923,494 bytes); those for JavaScript were counted on all 31.

## Known limits

- Text directly inside `<table>` is moved in front of the table, whitespace
  next to it is not, unless both form one run of characters. Removing a
  comment between them can add a space to the moved text.
- A regular expression literal at the start of a line, after `let x` without a
  semicolon, is read as a division. Runs of spaces inside it shrink.

### Whitespace and a formatting element that was closed for it

In `<p><b>x<form> <title>` the `<form>` closes the `<p>` and with it the `<b>`.
The parser remembers the `<b>` and opens it again at the next text, even text
that is only whitespace. Without that whitespace the `<title>` would stand in
no `<b>`. So once a formatting element (`a`, `b`, `i`, `em`, `strong` and nine
more) is closed by another tag, the rest of the document gets `collapse`
instead of `aggressive`. None of the 31 pages does this. Code: `st_lost()`.

## How it is tested

- `make test`: 230 hand-written cases, and 31 real pages in five
  configurations. Input and output are parsed with parse5 and the trees
  compared. A second pass over the output must change nothing.
- `make soup`: random strings of tags, text, comments and references,
  compared as DOM, and of CSS and JavaScript tokens, compared as tokens and AST. Rules 3 and 7 came out of the page tests: the first
  version dropped `</div>` inside a dropped `</footer>` and broke two pages.
- `test/scripts.mjs`: real scripts and random programs before and after
  `js_rename` and `js_syntax`, compared as syntax trees with numbered variables
  (acorn, eslint-scope). `test/test262.mjs` runs the ECMAScript conformance tests.
- `make fuzz`: mutated pages; output must not depend on chunking, never grow,
  never exceed `flick_bound()`, and be the same from C and assembler kernels.

parse5 implements the standard's algorithm, not Blink's code. Where the two
could differ this file names the Blink source that was read.

## Switching it off

    flickschusterei_level standard;  # nginx, or one by one:
    flickschusterei_lenient off;
    flickschusterei_entities off;
    FlickschustereiFeatures -lenient -entities     # Apache
    flickschusterei --disable lenient --disable entities
