#!/usr/bin/env sh
set -eu

# Kampfer 0.3.0 Self-Hosting Bootstrap & Verification Script
# Restores a working native compiler directly from gzipped LLVM IR (bootstrap/kampfer.ll.gz)
# using only `gzip` + `clang`, or bootstraps from the C host compiler (build/kampfer)
# and verifies a bit-for-bit Stage 1 == Stage 2 LLVM IR fixed point.

ROOT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
SEED="$ROOT_DIR/bootstrap/kampfer.ll.gz"
SRC="$ROOT_DIR/compiler/kampfer.kf"
BUILD="$ROOT_DIR/build/bootstrap"
mkdir -p "$BUILD"

CLANG="${CLANG:-clang}"
OPT_FLAGS="${OPT_FLAGS:--O3 -Wno-override-module}"

usage() {
    echo "Usage: sh bootstrap/build.sh [--from-host] [--verify] [--output PATH]"
    echo "  (default)    Restore compiler from bootstrap/kampfer.ll.gz via clang"
    echo "  --from-host  Bootstrap Stage0->Stage1->Stage2 from build/kampfer and update bootstrap/kampfer.ll.gz"
    echo "  --verify     Verify Stage 1 == Stage 2 bit-for-bit LLVM IR fixed point"
    echo "  --output P   Write final binary to P (default: build/kampfer-self)"
}

FROM_HOST=0
VERIFY=0
OUT_BIN="$ROOT_DIR/build/kampfer-self"

while [ $# -gt 0 ]; do
    case "$1" in
        --from-host) FROM_HOST=1 ;;
        --verify) VERIFY=1 ;;
        --output) shift; OUT_BIN="$1" ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown arg: $1" >&2; usage; exit 1 ;;
    esac
    shift
done

if [ "$FROM_HOST" -eq 1 ]; then
    HOST="$ROOT_DIR/build/kampfer"
    if [ ! -x "$HOST" ]; then
        echo "[bootstrap] Building host compiler..."
        make -C "$ROOT_DIR" build/kampfer
    fi
    echo "[bootstrap] Stage 0: host C compiler -> stage0.ll"
    "$HOST" emit-llvm "$SRC" -o "$BUILD/stage0.ll"
    "$CLANG" -x ir $OPT_FLAGS "$BUILD/stage0.ll" -o "$BUILD/kampfer_stage0"

    echo "[bootstrap] Stage 1: stage0 (Kampfer) -> stage1.ll"
    "$BUILD/kampfer_stage0" emit-llvm "$SRC" -o "$BUILD/stage1.ll"
    "$CLANG" -x ir $OPT_FLAGS "$BUILD/stage1.ll" -o "$BUILD/kampfer_stage1"

    echo "[bootstrap] Stage 2: stage1 (Kampfer) -> stage2.ll"
    "$BUILD/kampfer_stage1" emit-llvm "$SRC" -o "$BUILD/stage2.ll"
    "$CLANG" -x ir $OPT_FLAGS "$BUILD/stage2.ll" -o "$BUILD/kampfer_stage2"

    H1="$(sha256sum "$BUILD/stage1.ll" | awk '{print $1}')"
    H2="$(sha256sum "$BUILD/stage2.ll" | awk '{print $1}')"
    echo "[bootstrap] stage1.ll SHA-256: $H1"
    echo "[bootstrap] stage2.ll SHA-256: $H2"
    if [ "$H1" != "$H2" ]; then
        echo "[bootstrap] ERROR: Stage 1 and Stage 2 LLVM IR differ!" >&2
        diff -u "$BUILD/stage1.ll" "$BUILD/stage2.ll" | head -n 60 >&2 || true
        exit 1
    fi
    echo "[bootstrap] FIXED POINT VERIFIED: Stage 1 == Stage 2 (bit-for-bit identical LLVM IR)"
    gzip -n -9 -c "$BUILD/stage1.ll" > "$SEED"
    cp "$BUILD/kampfer_stage2" "$OUT_BIN"
    echo "[bootstrap] Archived $SEED ($(wc -c < "$SEED") bytes) and wrote $OUT_BIN"
else
    if [ ! -f "$SEED" ]; then
        echo "[bootstrap] Missing $SEED. Run with --from-host first." >&2
        exit 1
    fi
    echo "[bootstrap] Cold restore: $SEED -> $OUT_BIN via gzip + $CLANG"
    gzip -dc "$SEED" | "$CLANG" -x ir $OPT_FLAGS - -o "$OUT_BIN"
    if [ "$VERIFY" -eq 1 ]; then
        echo "[bootstrap] Verifying restored binary against compiler/kampfer.kf..."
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
