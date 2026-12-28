CC ?= gcc
CFLAGS ?= -O3 -std=c11 -Wall -Wextra -march=native

SRCS = src/lexer.c src/parser.c src/supercompiler.c src/elf_x64.c src/codegen_c.c src/main.c
BIN = build/kampfer
MEASURE = build/measure

.PHONY: all clean test bench

all: $(BIN) $(MEASURE)

$(BIN): $(SRCS) src/kampfer.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(SRCS)

$(MEASURE): bench/measure.c
	@mkdir -p build
	$(CC) -O2 -std=c11 -Wall -Wextra -o $@ bench/measure.c

test: $(BIN)
	./$(BIN) test tests/core_tests.kf

bench: $(BIN) $(MEASURE)
	python3 bench/run.py

clean:
	rm -rf build
