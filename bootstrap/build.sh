#!/usr/bin/env sh
set -eu

# Kampfer 0.3.1 Self-Hosting Bootstrap & Pure Self-Evolution Script
# Restores a working native compiler directly from gzipped LLVM IR (bootstrap/kampfer.ll.gz)
# using only `gzip` + `clang`, or evolves compiler/kampfer.kf 100% self-hosted (--evolve)
# with ZERO C compiler involvement and verifies a bit-for-bit Stage 2 == Stage 3 fixed point.

ROOT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
SEED="$ROOT_DIR/bootstrap/kampfer.ll.gz"
SRC="$ROOT_DIR/compiler/kampfer.kf"
BUILD="$ROOT_DIR/build/bootstrap"
mkdir -p "$BUILD"

CLANG="${CLANG:-clang}"
OPT_FLAGS="${OPT_FLAGS:--O3 -Wno-override-module}"

usage() {
    echo "Usage: sh bootstrap/build.sh [--evolve] [--from-host] [--verify] [--output PATH]"
    echo "  (default)    Restore compiler from bootstrap/kampfer.ll.gz via gzip + clang"
    echo "  --evolve     Pure self-hosted evolution: seed -> stage1 -> stage2 == stage3 (ZERO C compiler)"
    echo "  --from-host  Legacy Stage0->Stage1->Stage2 from C host compiler (build/kampfer)"
    echo "  --verify     Verify restored compiler reproduces bootstrap/kampfer.ll.gz bit-for-bit"
    echo "  --output P   Write final binary to P (default: build/kampfer-self)"
}

EVOLVE=0
FROM_HOST=0
VERIFY=0
OUT_BIN="$ROOT_DIR/build/kampfer-self"

while [ $# -gt 0 ]; do
    case "$1" in
        --evolve) EVOLVE=1 ;;
        --from-host) FROM_HOST=1 ;;
        --verify) VERIFY=1 ;;
        --output) shift; OUT_BIN="$1" ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown arg: $1" >&2; usage; exit 1 ;;
    esac
    shift
done

if [ "$EVOLVE" -eq 1 ]; then
    echo "[bootstrap] Pure self-hosted evolution from $SEED (ZERO C compiler)"
    gzip -dc "$SEED" | "$CLANG" -x ir $OPT_FLAGS - -o "$BUILD/kampfer_seed"
    echo "[bootstrap] Stage 1: seed -> stage1.ll"
    "$BUILD/kampfer_seed" emit-llvm "$SRC" -o "$BUILD/stage1.ll"
    "$CLANG" -x ir $OPT_FLAGS "$BUILD/stage1.ll" -o "$BUILD/kampfer_stage1"
    echo "[bootstrap] Stage 2: stage1 -> stage2.ll"
    "$BUILD/kampfer_stage1" emit-llvm "$SRC" -o "$BUILD/stage2.ll"
    "$CLANG" -x ir $OPT_FLAGS "$BUILD/stage2.ll" -o "$BUILD/kampfer_stage2"
    echo "[bootstrap] Stage 3: stage2 -> stage3.ll"
    "$BUILD/kampfer_stage2" emit-llvm "$SRC" -o "$BUILD/stage3.ll"
    H2="$(sha256sum "$BUILD/stage2.ll" | awk '{print $1}')"
    H3="$(sha256sum "$BUILD/stage3.ll" | awk '{print $1}')"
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
        make -C "$ROOT_DIR" build/kampfer
    fi
    "$HOST" emit-llvm "$SRC" -o "$BUILD/stage0.ll"
    "$CLANG" -x ir $OPT_FLAGS "$BUILD/stage0.ll" -o "$BUILD/kampfer_stage0"
    "$BUILD/kampfer_stage0" emit-llvm "$SRC" -o "$BUILD/stage1.ll"
    "$CLANG" -x ir $OPT_FLAGS "$BUILD/stage1.ll" -o "$BUILD/kampfer_stage1"
    "$BUILD/kampfer_stage1" emit-llvm "$SRC" -o "$BUILD/stage2.ll"
    H1="$(sha256sum "$BUILD/stage1.ll" | awk '{print $1}')"
    H2="$(sha256sum "$BUILD/stage2.ll" | awk '{print $1}')"
    test "$H1" = "$H2"
    gzip -n -9 -c "$BUILD/stage1.ll" > "$SEED"
    cp "$BUILD/kampfer_stage1" "$OUT_BIN"
else
    if [ ! -f "$SEED" ]; then
        echo "[bootstrap] Missing $SEED." >&2
        exit 1
    fi
    echo "[bootstrap] Cold restore: $SEED -> $OUT_BIN via gzip + $CLANG"
    gzip -dc "$SEED" | "$CLANG" -x ir $OPT_FLAGS - -o "$OUT_BIN"
    if [ "$VERIFY" -eq 1 ]; then
        "$OUT_BIN" emit-llvm "$SRC" -o "$BUILD/restored_stage1.ll"
        gzip -dc "$SEED" > "$BUILD/seed.ll"
        H_SEED="$(sha256sum "$BUILD/seed.ll" | awk '{print $1}')"
        H_NEW="$(sha256sum "$BUILD/restored_stage1.ll" | awk '{print $1}')"
        echo "[bootstrap] seed.ll           SHA-256: $H_SEED"
        echo "[bootstrap] restored_stage1.ll SHA-256: $H_NEW"
        if [ "$H_SEED" != "$H_NEW" ]; then
            echo "[bootstrap] ERROR: Restored compiler output differs from seed!" >&2
            exit 1
        fi
        echo "[bootstrap] COLD RESTORE FIXED POINT VERIFIED: seed.ll == restored_stage1.ll"
    fi
fi
