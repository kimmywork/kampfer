#!/usr/bin/env sh
set -eu

# Kampfer 0.5.0 Multi-Target Self-Hosting Bootstrap & Pure Self-Evolution Script
# Restores a working native compiler directly from gzipped LLVM IR:
#   - x86_64-linux  -> bootstrap/kampfer.ll.gz
#   - arm64-darwin  -> bootstrap/kampfer-arm64-darwin.ll.gz
#   - aarch64-linux -> bootstrap/kampfer-aarch64-linux.ll.gz
# using only `gzip` + `clang`, or evolves compiler/main.kf 100% self-hosted (--evolve)
# with ZERO C compiler involvement and verifies a bit-for-bit Stage 2 == Stage 3 fixed point.

ROOT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
SRC="$ROOT_DIR/compiler/main.kf"
BUILD="$ROOT_DIR/build/bootstrap"
mkdir -p "$BUILD"

if [ -z "${CLANG:-}" ]; then
    if command -v clang-19 >/dev/null 2>&1; then
        CLANG="clang-19"
    else
        CLANG="clang"
    fi
fi
OPT_FLAGS="${OPT_FLAGS:--O3 -Wno-override-module}"

sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print $1}'
    else
        shasum -a 256 "$1" | awk '{print $1}'
    fi
}

detect_host_target() {
    os="$(uname -s)"
    arch="$(uname -m)"
    case "$os:$arch" in
        Linux:x86_64|Linux:amd64) echo "x86_64-linux" ;;
        Darwin:arm64|Darwin:aarch64) echo "arm64-darwin" ;;
        Linux:aarch64|Linux:arm64) echo "aarch64-linux" ;;
        *)
            echo "[bootstrap] Unsupported host platform: $os ($arch)" >&2
            echo "[bootstrap] Specify --target x86_64-linux|arm64-darwin|aarch64-linux" >&2
            exit 1
            ;;
    esac
}

normalize_target() {
    case "$1" in
        x86_64|amd64|x86_64-linux|x86_64-pc-linux-gnu|linux-x86_64)
            echo "x86_64-linux" ;;
        arm64-darwin|arm64-apple-darwin|arm64-apple-macosx14.0.0|darwin-arm64|macos-arm64)
            echo "arm64-darwin" ;;
        aarch64|arm64|aarch64-linux|aarch64-unknown-linux-gnu|linux-aarch64|linux-arm64)
            echo "aarch64-linux" ;;
        *)
            echo "[bootstrap] Unknown target: $1 (expected x86_64-linux, arm64-darwin, or aarch64-linux)" >&2
            exit 1
            ;;
    esac
}

seed_for_target() {
    case "$1" in
        x86_64-linux)  echo "$ROOT_DIR/bootstrap/kampfer.ll.gz" ;;
        arm64-darwin)  echo "$ROOT_DIR/bootstrap/kampfer-arm64-darwin.ll.gz" ;;
        aarch64-linux) echo "$ROOT_DIR/bootstrap/kampfer-aarch64-linux.ll.gz" ;;
    esac
}

emit_flag_for_target() {
    case "$1" in
        x86_64-linux)  echo "" ;;
        arm64-darwin)  echo "--target arm64-apple-darwin" ;;
        aarch64-linux) echo "--target aarch64-unknown-linux-gnu" ;;
    esac
}

usage() {
    echo "Usage: sh bootstrap/build.sh [--target T] [--evolve] [--from-host] [--verify] [--output PATH]"
    echo "  --target T   Target seed: x86_64-linux | arm64-darwin | aarch64-linux (auto-detected by default)"
    echo "               Aliases: x86_64, amd64, aarch64, arm64, arm64-apple-darwin, aarch64-unknown-linux-gnu"
    echo "  (default)    Restore compiler from target seed via gzip + clang"
    echo "  --evolve     Pure self-hosted evolution: seed -> stage1 -> stage2 == stage3 (ZERO C compiler)"
    echo "  --from-host  Rebuild seed from existing native compiler (build/kampfer)"
    echo "  --verify     Verify restored compiler reproduces the target seed bit-for-bit"
    echo "  --output P   Write final binary to P (default: build/kampfer-self)"
}

EVOLVE=0
FROM_HOST=0
VERIFY=0
TARGET=""
OUT_BIN="$ROOT_DIR/build/kampfer-self"

while [ $# -gt 0 ]; do
    case "$1" in
        --target|--arch) shift; TARGET="$(normalize_target "$1")" ;;
        --target=*) TARGET="$(normalize_target "${1#--target=}")" ;;
        --arch=*) TARGET="$(normalize_target "${1#--arch=}")" ;;
        --evolve) EVOLVE=1 ;;
        --from-host) FROM_HOST=1 ;;
        --verify) VERIFY=1 ;;
        --output|-o) shift; OUT_BIN="$1" ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown arg: $1" >&2; usage; exit 1 ;;
    esac
    shift
done

if [ -z "$TARGET" ]; then
    TARGET="$(detect_host_target)"
fi

SEED="$(seed_for_target "$TARGET")"
EMIT_FLAG="$(emit_flag_for_target "$TARGET")"
echo "[bootstrap] Target: $TARGET | Seed: $(basename "$SEED") | Clang: $CLANG"

if [ "$EVOLVE" -eq 1 ]; then
    echo "[bootstrap] Pure self-hosted evolution from $SEED (ZERO C compiler)"
    gzip -dc "$SEED" | "$CLANG" -x ir $OPT_FLAGS - -o "$BUILD/kampfer_seed"
    echo "[bootstrap] Stage 1: seed -> stage1.ll"
    "$BUILD/kampfer_seed" emit-llvm "$SRC" -o "$BUILD/stage1.ll" $EMIT_FLAG
    "$CLANG" -x ir $OPT_FLAGS "$BUILD/stage1.ll" -o "$BUILD/kampfer_stage1"
    echo "[bootstrap] Stage 2: stage1 -> stage2.ll"
    "$BUILD/kampfer_stage1" emit-llvm "$SRC" -o "$BUILD/stage2.ll" $EMIT_FLAG
    "$CLANG" -x ir $OPT_FLAGS "$BUILD/stage2.ll" -o "$BUILD/kampfer_stage2"
    echo "[bootstrap] Stage 3: stage2 -> stage3.ll"
    "$BUILD/kampfer_stage2" emit-llvm "$SRC" -o "$BUILD/stage3.ll" $EMIT_FLAG
    H2="$(sha256_of "$BUILD/stage2.ll")"
    H3="$(sha256_of "$BUILD/stage3.ll")"
    echo "[bootstrap] stage2.ll SHA-256: $H2"
    echo "[bootstrap] stage3.ll SHA-256: $H3"
    if [ "$H2" != "$H3" ]; then
        echo "[bootstrap] ERROR: Stage 2 and Stage 3 LLVM IR differ!" >&2
        exit 1
    fi
    echo "[bootstrap] FIXED POINT VERIFIED: Stage 2 == Stage 3 (100% Pure Self-Hosted)"
    gzip -n -9 -c "$BUILD/stage2.ll" > "$SEED"
    cp "$BUILD/kampfer_stage2" "$OUT_BIN"
    echo "[bootstrap] Archived $SEED ($(wc -c < "$SEED") bytes) and wrote $OUT_BIN"
elif [ "$FROM_HOST" -eq 1 ]; then
    HOST="$ROOT_DIR/build/kampfer"
    if [ ! -x "$HOST" ]; then
        echo "[bootstrap] Missing executable host compiler at $HOST" >&2
        exit 1
    fi
    "$HOST" emit-llvm "$SRC" -o "$BUILD/stage0.ll" $EMIT_FLAG
    gzip -n -9 -c "$BUILD/stage0.ll" > "$SEED"
    echo "[bootstrap] Rebuilt seed $SEED ($(wc -c < "$SEED") bytes) using $HOST"
    if [ "$VERIFY" -eq 1 ]; then
        "$CLANG" -x ir $OPT_FLAGS "$BUILD/stage0.ll" -o "$OUT_BIN"
        "$OUT_BIN" emit-llvm "$SRC" -o "$BUILD/stage1.ll" $EMIT_FLAG
        H0="$(sha256_of "$BUILD/stage0.ll")"
        H1="$(sha256_of "$BUILD/stage1.ll")"
        echo "[bootstrap] stage0.ll SHA-256: $H0"
        echo "[bootstrap] stage1.ll SHA-256: $H1"
        test "$H0" = "$H1"
    fi
else
    if [ ! -f "$SEED" ]; then
        echo "[bootstrap] Missing $SEED." >&2
        exit 1
    fi
    echo "[bootstrap] Cold restore: $SEED -> $OUT_BIN via gzip + $CLANG"
    gzip -dc "$SEED" | "$CLANG" -x ir $OPT_FLAGS - -o "$OUT_BIN"
    if [ "$VERIFY" -eq 1 ]; then
        "$OUT_BIN" emit-llvm "$SRC" -o "$BUILD/restored_stage1.ll" $EMIT_FLAG
        gzip -dc "$SEED" > "$BUILD/seed.ll"
        H_SEED="$(sha256_of "$BUILD/seed.ll")"
        H_NEW="$(sha256_of "$BUILD/restored_stage1.ll")"
        echo "[bootstrap] seed.ll            SHA-256: $H_SEED"
        echo "[bootstrap] restored_stage1.ll SHA-256: $H_NEW"
        if [ "$H_SEED" != "$H_NEW" ]; then
            echo "[bootstrap] ERROR: Restored compiler output differs from seed!" >&2
            exit 1
        fi
        echo "[bootstrap] COLD RESTORE FIXED POINT VERIFIED: seed.ll == restored_stage1.ll"
    fi
fi
