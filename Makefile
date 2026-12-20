CC ?= cc
CFLAGS ?= -O2 -std=c11 -Wall -Wextra

COMPILER_SRCS := compiler/tashc_main.c compiler/parser.c compiler/lexer.c compiler/util.c compiler/codegen.c

all: build/tashc build/tash build/chips build/tash-lsp build/tashfmt build/runtime.o build/std_runtime.o build/process_runtime.o

build:
	mkdir -p build

build/tinygen.o: vendor/tinygen/src/tinygen.c vendor/tinygen/include/tinygen.h | build
	$(CC) $(CFLAGS) -Ivendor/tinygen/include -c vendor/tinygen/src/tinygen.c -o $@

build/tashc: $(COMPILER_SRCS) compiler/tashc.h build/tinygen.o | build
	$(CC) $(CFLAGS) -Icompiler -Ivendor/tinygen/include $(COMPILER_SRCS) build/tinygen.o -o $@ -lm

build/tash: build/tashc
	ln -sf tashc build/tash

build/chips: tools/chips.c | build
	$(CC) $(CFLAGS) tools/chips.c -o $@

build/tash-lsp: tools/tash_lsp.c tools/tash_format.c tools/tash_format.h | build
	$(CC) $(CFLAGS) tools/tash_lsp.c tools/tash_format.c -o $@

build/tashfmt: tools/tashfmt.c tools/tash_format.c tools/tash_format.h | build
	$(CC) $(CFLAGS) tools/tashfmt.c tools/tash_format.c -o $@

build/runtime.o: runtime/runtime.c runtime/runtime.h runtime/runtime_arena.h | build
	$(CC) $(CFLAGS) -Iruntime -c runtime/runtime.c -o $@

build/std_runtime.o: runtime/std_runtime.c runtime/runtime.h runtime/runtime_arena.h | build
	$(CC) $(CFLAGS) -pthread -Iruntime -c runtime/std_runtime.c -o $@

build/process_runtime.o: runtime/process_runtime.c runtime/runtime.h runtime/runtime_arena.h | build
	$(CC) $(CFLAGS) -pthread -Iruntime -c runtime/process_runtime.c -o $@

test: all
	./build/tash spec

clean:
	rm -rf build

.PHONY: all test clean
