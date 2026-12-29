CLANG ?= $(shell command -v clang-19 >/dev/null 2>&1 && echo clang-19 || echo clang)
OPT_FLAGS ?= -O3 -Wno-override-module
TARGET ?=

BIN = build/kampfer
TARGET_FLAG = $(if $(TARGET),--target $(TARGET),)

.PHONY: all clean bootstrap evolve site verify wasm

all: $(BIN)

$(BIN):
	@mkdir -p build
	CLANG=$(CLANG) OPT_FLAGS="$(OPT_FLAGS)" sh bootstrap/build.sh $(TARGET_FLAG) --output $@

bootstrap:
	CLANG=$(CLANG) OPT_FLAGS="$(OPT_FLAGS)" sh bootstrap/build.sh $(TARGET_FLAG) --verify --output $(BIN)

evolve:
	CLANG=$(CLANG) OPT_FLAGS="$(OPT_FLAGS)" sh bootstrap/build.sh $(TARGET_FLAG) --evolve --output $(BIN)

wasm: $(BIN)
	./$(BIN) build compiler/main.kf -o build/kampfer_wasm.o --target wasm32
	wasm-ld-19 --no-entry --export=kf_fn_compile_to_llvm --export=kf_fn_compile_to_llvm_target --export=kf_fn_dump_ast_src --export=kf_fn_dump_mir_src --allow-undefined --initial-memory=16777216 -o docs/kampfer.wasm build/kampfer_wasm.o

site: $(BIN)
	./$(BIN) emit-llvm sitegen/gen_site.kf -o build/gen_site.ll
	$(CLANG) -x ir -O3 -Wno-override-module build/gen_site.ll -o build/gen_site
	./build/gen_site docs/index.html

verify: $(BIN)
	./$(BIN) --version
	CLANG=$(CLANG) OPT_FLAGS="$(OPT_FLAGS)" sh bootstrap/build.sh $(TARGET_FLAG) --verify --output $(BIN)

clean:
	rm -rf build
