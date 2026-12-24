CC ?= cc
CFLAGS ?= -O2 -std=c11 -Wall -Wextra

COMPILER_SRCS := compiler/stonec_main.c compiler/parser.c compiler/lexer.c compiler/util.c compiler/codegen.c

PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin
LIBEXECDIR ?= $(PREFIX)/libexec/stone

all: build/stonec build/stone build/chips build/stone-lsp build/stonefmt build/runtime.o build/std_runtime.o build/process_runtime.o

build:
	mkdir -p build

build/tinygen.o: vendor/tinygen/src/tinygen.c vendor/tinygen/include/tinygen.h | build
	$(CC) $(CFLAGS) -Ivendor/tinygen/include -c vendor/tinygen/src/tinygen.c -o $@

build/stonec: $(COMPILER_SRCS) compiler/stonec.h build/tinygen.o | build
	$(CC) $(CFLAGS) -Icompiler -Ivendor/tinygen/include $(COMPILER_SRCS) build/tinygen.o -o $@ -lm

build/stone: build/stonec
	ln -sf stonec build/stone

build/chips: tools/chips.c | build
	$(CC) $(CFLAGS) tools/chips.c -o $@

build/stone-lsp: tools/stone_lsp.c tools/stone_format.c tools/stone_format.h | build
	$(CC) $(CFLAGS) tools/stone_lsp.c tools/stone_format.c -o $@

build/stonefmt: tools/stonefmt.c tools/stone_format.c tools/stone_format.h | build
	$(CC) $(CFLAGS) tools/stonefmt.c tools/stone_format.c -o $@

build/runtime.o: runtime/runtime.c runtime/runtime.h runtime/runtime_arena.h | build
	$(CC) $(CFLAGS) -Iruntime -c runtime/runtime.c -o $@

build/std_runtime.o: runtime/std_runtime.c runtime/yaml_runtime.c runtime/runtime.h runtime/runtime_arena.h | build
	$(CC) $(CFLAGS) -pthread -Iruntime -c runtime/std_runtime.c -o $@

build/process_runtime.o: runtime/process_runtime.c runtime/runtime.h runtime/runtime_arena.h | build
	$(CC) $(CFLAGS) -pthread -Iruntime -c runtime/process_runtime.c -o $@

test: all
	./build/stone spec

install: all
	mkdir -p $(DESTDIR)$(LIBEXECDIR)/build $(DESTDIR)$(BINDIR)
	install -m 755 build/stonec build/chips build/stone-lsp build/stonefmt $(DESTDIR)$(LIBEXECDIR)/build/
	install -m 644 build/runtime.o build/std_runtime.o build/process_runtime.o $(DESTDIR)$(LIBEXECDIR)/build/
	rm -rf $(DESTDIR)$(LIBEXECDIR)/runtime $(DESTDIR)$(LIBEXECDIR)/std
	cp -R runtime $(DESTDIR)$(LIBEXECDIR)/runtime
	cp -R std $(DESTDIR)$(LIBEXECDIR)/std
	ln -sf stonec $(DESTDIR)$(LIBEXECDIR)/build/stone
	ln -sf $(LIBEXECDIR)/build/stonec $(DESTDIR)$(BINDIR)/stonec
	ln -sf $(LIBEXECDIR)/build/stone $(DESTDIR)$(BINDIR)/stone
	ln -sf $(LIBEXECDIR)/build/chips $(DESTDIR)$(BINDIR)/chips
	ln -sf $(LIBEXECDIR)/build/stone-lsp $(DESTDIR)$(BINDIR)/stone-lsp
	ln -sf $(LIBEXECDIR)/build/stonefmt $(DESTDIR)$(BINDIR)/stonefmt

clean:
	rm -rf build

.PHONY: all test install clean
