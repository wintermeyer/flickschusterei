CC      ?= cc
CFLAGS  ?= -O2
PREFIX  ?= /usr/local
MANDIR  ?= $(PREFIX)/share/man
SRC     = src/flick.c src/flick_js.c src/flick_dsp.c src/aarch64/flick_neon.S src/x86/flick_x86.S
HDR     = src/flick.h src/flick_js.h src/flick_dsp.h
WARN    = -std=c99 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion

all: build/flickschusterei

build/flickschusterei: $(SRC) $(HDR) tools/flickschusterei.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -o $@ $(SRC) tools/flickschusterei.c

build/flickschusterei-asan: $(SRC) $(HDR) tools/flickschusterei.c
	@mkdir -p build
	$(CC) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer $(WARN) -o $@ $(SRC) tools/flickschusterei.c

test: build/flickschusterei build/flickschusterei-asan checkasm
	sh test/cli.sh
	cd test && npm install --silent && node run.mjs && node switches.mjs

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
	export ASAN_OPTIONS=detect_leaks=0; pids=; \
	for i in 1 2 3 4; do build/fuzz 75000 $${SEED:-1}$$i test/corpus/*.html & pids="$$pids $$!"; done; \
	for p in $$pids; do wait $$p || exit 1; done

# random token strings, compared as DOM, JavaScript AST and CSS tokens
soup: build/flickschusterei
	cd test && npm install --silent && { \
	  node soup.mjs 5000 $${SEED:-1} & a=$$!; \
	  node soup.mjs 5000 $${SEED:-1}77 & b=$$!; \
	  node lexsoup.mjs 60000 $${SEED:-1} & c=$$!; \
	  node scripts.mjs 20000 $${SEED:-1} & d=$$!; \
	  wait $$a && wait $$b && wait $$c && wait $$d; }

# size and speed next to other minifiers
bench: build/flickschusterei
	cd bench && npm install --silent && node compare.mjs

install: build/flickschusterei
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(MANDIR)/man1
	install -m 755 build/flickschusterei $(DESTDIR)$(PREFIX)/bin/
	install -m 644 docs/flickschusterei.1 $(DESTDIR)$(MANDIR)/man1/

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/flickschusterei $(DESTDIR)$(MANDIR)/man1/flickschusterei.1

clean:
	rm -rf build

.PHONY: all test checkasm fuzz soup bench install uninstall clean
