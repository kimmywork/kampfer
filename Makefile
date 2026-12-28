CLANG ?= clang-19
OPT_FLAGS ?= -O3 -Wno-override-module

SEED = bootstrap/kampfer.ll.gz
BIN = build/kampfer
MEASURE = build/measure

.PHONY: all clean bootstrap bench site verify

all: $(BIN)

$(BIN): $(SEED)
	@mkdir -p build
	gzip -dc $(SEED) | $(CLANG) -x ir $(OPT_FLAGS) - -o $@

bootstrap:
	CLANG=$(CLANG) sh bootstrap/build.sh --verify

evolve:
	CLANG=$(CLANG) sh bootstrap/build.sh --evolve --output $(BIN)

site: $(BIN)
	./$(BIN) emit-llvm sitegen/gen_site.kf -o build/gen_site.ll
	$(CLANG) -x ir -O3 -Wno-override-module build/gen_site.ll -o build/gen_site
	./build/gen_site docs/index.html

verify: $(BIN)
	./$(BIN) --version
	CLANG=$(CLANG) sh bootstrap/build.sh --verify

clean:
	rm -rf build
