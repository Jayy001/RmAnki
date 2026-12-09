# WP1 build notes (rslib cross-compile spike)

Result: `rmanki-core` (staticlib + cdylib, depends on `anki` with `rustls`) builds for host x86_64 and aarch64-unknown-linux-gnu with the reMarkable SDK 5.6.75. No compile errors in the Rust or C dependencies (bundled SQLite, zstd, ring all built with the SDK gcc 13.4.0).

## Setup
- Rust pinned to 1.99.0 (`core/rust-toolchain.toml`, copied from `vendor/anki`). `rustup toolchain install 1.99.0 -t aarch64-unknown-linux-gnu`.
- `core/Cargo.lock` copied from `vendor/anki/Cargo.lock` for the same dependency versions. `core/` has its own `[workspace]` so it does not join Anki's.
- SDK 5.6.75 installed at `~/Tools/remarkable-toolchain` (env script `environment-setup-cortexa53-crypto-remarkable-linux`; `RM_SDK` selects another location). Download URL and checksum: README, Build from source.
- Release profile: opt-level s, lto, codegen-units 1, panic abort.

## Problems hit and fixes
1. `anki_proto` build needs `descriptors.bin`. Anki's `.cargo/config.toml` sets `DESCRIPTORS_BIN`/`PROTOC` for its own tree only, so they are not active from `core/`. Fix: `scripts/gen-descriptors.sh` builds `-p anki_proto` inside `vendor/anki` with `DESCRIPTORS_BIN=vendor/out/descriptors.bin` and system `protoc` (libprotoc 36.1; Anki downloads 31.1, system one worked). Core builds export the same two variables.
2. `anki_i18n` build panicked: `rslib/i18n/gather.rs:78 read_dir ... No such file or directory`. Cause: git submodule `ftl/core-repo` (translations) was not checked out. Fix: `git submodule update --init --depth 1 ftl/core-repo` in `vendor/anki`.
3. Same panic path for `ftl/qt-repo/desktop` (Qt desktop strings, not needed). Fix: `EXTRA_FTL_ROOT=vendor/out/extra-ftl` (empty dir) makes gather.rs skip the qt repo, as mobile builds do. The English `ftl/qt` templates are skipped too. Open question: if rendering needs qt strings, revisit.
4. Note: step 1 generates Python/TS interface files inside `vendor/anki` (gitignored there / vendor ignored). `vendor/anki` source was not edited.
5. SDK env script exports CFLAGS/LDFLAGS; the build script unsets them and passes only CC/CXX/AR (`CC_aarch64_unknown_linux_gnu` etc.) plus linker `aarch64-remarkable-linux-gcc` with `--sysroot` via rustflags.

## Results (release)
| artefact | host x86_64 | aarch64 |
|---|---|---|
| `.so` unstripped | 8,830,312 B | 9,029,760 B |
| `.so` stripped | 8,589,000 B | 8,606,136 B |
| `.a` | 21,154,116 B | 21,821,028 B |

`file`: `ELF 64-bit LSB shared object, ARM aarch64, version 1 (SYSV), dynamically linked, not stripped`.

NEEDED: libgcc_s.so.1, libm.so.6, libc.so.6.
Highest GLIBC versions required (`objdump -T`): 2.17 2.18 2.25 2.28 2.29 2.30 2.33 2.34, so max GLIBC_2.34. SDK sysroot libc provides up to GLIBC_2.39. Compatible. (Device's actual glibc not checked; SDK sysroot is the reference.)

## Verified by running
Host: `tests/c/smoke.c` linked against `librmanki_core.so` prints `abi=1 smoke=0` (init_backend with empty BackendInit succeeds). The aarch64 .so was NOT run (no qemu-aarch64, no device).

## Reproduce
    scripts/fetch-vendor.sh         # pinned sources, incl. the ftl/core-repo submodule
    scripts/gen-descriptors.sh
    scripts/build-core-aarch64.sh   # needs protoc, rustup
Host: set `EXTRA_FTL_ROOT`, `DESCRIPTORS_BIN`, `PROTOC` as in the script, then `cargo build --release` in `core/`.

## WP2 update
Answer to the qt ftl question: rendering works with the empty EXTRA_FTL_ROOT (see docs/open-questions.md). Release profile is now panic=unwind. Sizes with the real facade: aarch64 .so 26.4 MB, 19.7 MB stripped. Host tests: `scripts/test-core.sh`.

## WP4 update
Sync, colpkg and progress added (ABI 3). Release sizes: aarch64 `.so` 26,528,624 B unstripped, 19,752,192 B stripped (was 26,441,144 / 19,686,656). Both the aarch64 core and `build/ui-aarch64/entry` were rebuilt; neither was run (no device or qemu).

## WP7 update
ABI 4 (scheduler algorithm, filtered decks, preview, edit/undo, search, next_card_ex). aarch64 `.so` 26,688,896 B unstripped, 19,883,264 B stripped (was 26,528,624 / 19,752,192). Not run on aarch64 (no device or qemu); host tests `core/tests/wp7.rs` run via `scripts/test-core.sh`.
Method ids: the odd (backend) service lists backend-only methods first, then the collection methods, so indices differ from the .proto order for scheduler (+3) and collection. Verified ids are listed in the comment block in `core/src/lib.rs`.

ABI 5 build (deck management, stats, undo, card actions, typed answers, options, sync status, backups): aarch64 `.so` 26,980,440 B, stripped 20,079,872 B (`librmanki_core.stripped.so`). Not run on a device. Host: `scripts/test-core.sh`.
