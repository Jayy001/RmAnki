#!/bin/bash
# Cross-compile render-eval (litehtml + MicroTeX + harness) with the reMarkable SDK. Output: build-aarch64/
set -e
R=$(cd "$(dirname "$0")" && pwd)
source ~/Tools/remarkable-toolchain/environment-setup-cortexa53-crypto-remarkable-linux
unset CFLAGS CXXFLAGS LDFLAGS CPPFLAGS   # SDK exports -march/--sysroot flags that confuse cmake toolchain file; see docs/build-notes.md
cmake -S $R -B $R/build-aarch64 -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=$OECORE_NATIVE_SYSROOT/usr/share/cmake/OEToolchainConfig.cmake
cmake --build $R/build-aarch64 -j8
