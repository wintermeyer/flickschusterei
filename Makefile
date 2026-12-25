CC      ?= cc
CFLAGS  ?= -O2
SRC     = src/flick.c src/flick_dsp.c src/aarch64/flick_neon.S src/x86/flick_x86.S
HDR     = src/flick.h src/flick_dsp.h
WARN    = -std=c99 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion

all: build/flickschusterei

build/flickschusterei: $(SRC) $(HDR) tools/flickschusterei.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -o $@ $(SRC) tools/flickschusterei.c

build/flickschusterei-asan: $(SRC) $(HDR) tools/flickschusterei.c
	@mkdir -p build
	$(CC) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer $(WARN) -o $@ $(SRC) tools/flickschusterei.c

test: build/flickschusterei build/flickschusterei-asan checkasm
	cd test && npm install --silent && node run.mjs

build/fuzz: $(SRC) $(HDR) tools/fuzz.c
	@mkdir -p build
	$(CC) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -o $@ $(SRC) tools/fuzz.c

build/checkasm: $(SRC) $(HDR) tools/checkasm.c
	@mkdir -p build
	$(CC) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -o $@ $(SRC) tools/checkasm.c

build/checkasm-bench: $(SRC) $(HDR) tools/checkasm.c
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(SRC) tools/checkasm.c

# every assembler kernel against its C reference
checkasm: build/checkasm
	ASAN_OPTIONS=detect_leaks=0 build/checkasm

# mutation fuzzing over the corpus: chunk invariance, output bound, no growth
fuzz: build/fuzz
	ASAN_OPTIONS=detect_leaks=0 build/fuzz 300000 $${SEED:-1} test/corpus/*.html

# random token strings, compared as DOM, JavaScript AST and CSS tokens
soup: build/flickschusterei
	cd test && npm install --silent && { \
	  node soup.mjs 1000 $${SEED:-1} & a=$$!; \
	  node soup.mjs 1000 $${SEED:-1}77 & b=$$!; \
	  node lexsoup.mjs 60000 $${SEED:-1} & c=$$!; \
	  wait $$a && wait $$b && wait $$c; }

# size and speed next to minify-html and html-minifier-terser
bench: build/flickschusterei
	cd bench && npm install --silent && node compare.mjs

clean:
	rm -rf build

.PHONY: all test checkasm fuzz soup bench clean
