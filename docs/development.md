# Development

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
