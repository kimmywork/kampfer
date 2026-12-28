CC ?= gcc
CFLAGS ?= -O3 -std=c11 -Wall -Wextra -march=native

SRCS = src/lexer.c src/parser.c src/typecheck.c src/effects.c src/bounds.c \
       src/supercompiler.c src/elf_x64.c src/codegen_c.c src/codegen_llvm.c \
       src/codegen_wasm.c src/tooling.c src/main.c
BIN = build/kampfer
MEASURE = build/measure

.PHONY: all clean test audit bootstrap bench site

all: $(BIN) $(MEASURE)

$(BIN): $(SRCS) src/kampfer.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(SRCS)

$(MEASURE): bench/measure.c
	@mkdir -p build
	$(CC) -O2 -std=c11 -Wall -Wextra -o $@ bench/measure.c

test: $(BIN)
	./$(BIN) test tests/core_tests.kf
	./$(BIN) test tests/linear_types_tests.kf
	./$(BIN) test tests/effects_tests.kf
	python3 tests/negative_tests.py ./$(BIN)

audit: $(BIN)
	python3 tests/soundness_audit.py ./$(BIN)

bootstrap: $(BIN)
	sh bootstrap/build.sh --verify

bench: $(BIN) $(MEASURE)
	python3 bench/run.py

clean:
	rm -rf build
