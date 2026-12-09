#!/bin/bash
# Cross-compile the UI (litehtml + MicroTeX + librmanki_core.so link) with the reMarkable SDK. Output: build/ui-aarch64/entry
# Env: RM_SDK (default ~/Tools/remarkable-toolchain). Needs core/target/aarch64-unknown-linux-gnu/release/librmanki_core.so (scripts/build-core-aarch64.sh).
set -e
R=$(cd "$(dirname "$0")/.." && pwd)
SDK=${RM_SDK:-$HOME/Tools/remarkable-toolchain}   # SDK install dir (see README)
source "$SDK"/environment-setup-cortexa53-crypto-remarkable-linux
unset CFLAGS CXXFLAGS LDFLAGS CPPFLAGS   # SDK exports -march/--sysroot flags that confuse the cmake toolchain file
cmake -S $R/ui -B $R/build/ui-aarch64 -DCMAKE_BUILD_TYPE=Release \
  -DRMANKI_CORE_DIR=$R/core/target/aarch64-unknown-linux-gnu/release \
  -DCMAKE_TOOLCHAIN_FILE=$OECORE_NATIVE_SYSROOT/usr/share/cmake/OEToolchainConfig.cmake
cmake --build $R/build/ui-aarch64 -j$(nproc)
echo "ship: build/ui-aarch64/entry, core .so, and tools/render-eval/vendor/MicroTeX/res next to the binary (MicroTeX fonts)"
