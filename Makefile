CC ?= cc
CFLAGS ?= -O2 -std=c11 -Wall -Wextra

COMPILER_SRCS := compiler/tashc_main.c compiler/parser.c compiler/lexer.c compiler/util.c compiler/codegen.c

all: build/tashc build/chips build/tash-lsp build/runtime.o

build:
	mkdir -p build

build/tinygen.o: vendor/tinygen/src/tinygen.c vendor/tinygen/include/tinygen.h | build
	$(CC) $(CFLAGS) -Ivendor/tinygen/include -c vendor/tinygen/src/tinygen.c -o $@

build/tashc: $(COMPILER_SRCS) compiler/tashc.h build/tinygen.o | build
	$(CC) $(CFLAGS) -Icompiler -Ivendor/tinygen/include $(COMPILER_SRCS) build/tinygen.o -o $@ -lm

build/chips: tools/chips.c | build
	$(CC) $(CFLAGS) tools/chips.c -o $@

build/tash-lsp: tools/tash_lsp.c | build
	$(CC) $(CFLAGS) tools/tash_lsp.c -o $@

build/runtime.o: runtime/runtime.c runtime/runtime.h | build
	$(CC) $(CFLAGS) -Iruntime -c runtime/runtime.c -o $@

test: all
	bash tests/run_tests.sh
	bash tests/run_chips_tests.sh
	bash tests/run_std_tests.sh
	bash tests/run_tooling_tests.sh

clean:
	rm -rf build

.PHONY: all test clean
