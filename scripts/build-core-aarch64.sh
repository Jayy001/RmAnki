#!/bin/sh
# Cross-build rmanki-core for the reMarkable Paper Pro (aarch64 glibc). Env: RM_SDK = SDK install dir (default ~/Tools/remarkable-toolchain).
set -e
R=$(cd "$(dirname "$0")/.." && pwd)
SDK=${RM_SDK:-$HOME/Tools/remarkable-toolchain}
. "$SDK"/environment-setup-cortexa53-crypto-remarkable-linux
# the SDK env sets CFLAGS/LDFLAGS etc. that confuse cargo's cc builds; keep only CC/CXX/AR
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS RUSTFLAGS
export CC_aarch64_unknown_linux_gnu="$CC" CXX_aarch64_unknown_linux_gnu="$CXX" AR_aarch64_unknown_linux_gnu="$AR"
export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_LINKER=aarch64-remarkable-linux-gcc
export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_RUSTFLAGS="-C link-arg=--sysroot=$SDKTARGETSYSROOT -C link-arg=-mcpu=cortex-a53+crc+crypto"
[ -f "$R/vendor/out/descriptors.bin" ] || "$R/scripts/gen-descriptors.sh"
mkdir -p "$R/vendor/out/extra-ftl"
export EXTRA_FTL_ROOT="$R/vendor/out/extra-ftl" DESCRIPTORS_BIN="$R/vendor/out/descriptors.bin" PROTOC=$(command -v protoc)
cd "$R/core"
cargo build --release --target aarch64-unknown-linux-gnu
O=target/aarch64-unknown-linux-gnu/release
cp $O/librmanki_core.so $O/librmanki_core.stripped.so
aarch64-remarkable-linux-strip $O/librmanki_core.stripped.so
ls -l $O/librmanki_core.so $O/librmanki_core.stripped.so $O/librmanki_core.a
file $O/librmanki_core.so
