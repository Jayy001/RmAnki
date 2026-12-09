#!/bin/sh
# Generate anki_proto descriptors.bin (needs system protoc). Output: vendor/out/descriptors.bin
set -e
R=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$R/vendor/out"
cd "$R/vendor/anki"   # its rust-toolchain.toml selects the compiler
DESCRIPTORS_BIN="$R/vendor/out/descriptors.bin" PROTOC=$(command -v protoc) \
  cargo build -p anki_proto
