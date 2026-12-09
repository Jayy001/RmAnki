#!/bin/sh
# Host tests: cargo tests + C program linked against the .so.
set -e
R=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$R/vendor/out/extra-ftl"
export EXTRA_FTL_ROOT="$R/vendor/out/extra-ftl" DESCRIPTORS_BIN="$R/vendor/out/descriptors.bin" PROTOC=$(command -v protoc)
cd "$R/core" && cargo test --release && cargo build --release
T=$(mktemp -d)
gcc "$R/tests/c/review.c" -Ltarget/release -lrmanki_core -o "$T/review"
LD_LIBRARY_PATH=target/release "$T/review" "$R/tests/fixtures/sample.apkg" "$T/col" | grep -q '"buttons":\["<1m"' && echo "C test OK"
