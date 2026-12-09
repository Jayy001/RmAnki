#!/bin/sh
# Fetch the third-party sources at the exact pinned commits. Single source of truth for local builds and CI.
# Idempotent: a checkout already at its pin is left alone. Needs: git, network.
set -e
R=$(cd "$(dirname "$0")/.." && pwd)

# name | url | commit | destination
ANKI_URL=https://github.com/ankitects/anki.git
ANKI_SHA=c0067b0c30fc456964a376629e58b6df3c840cf2        # rslib; its ftl/core-repo submodule is pinned by this commit
LITEHTML_URL=https://github.com/litehtml/litehtml
LITEHTML_SHA=7f73efeb7b66d33509dc34bc80fa36927b738ccd
MICROTEX_URL=https://github.com/NanoMichael/MicroTeX
MICROTEX_SHA=0e3707f6dafebb121d98b53c64364d16fefe481d    # + tools/render-eval/microtex-qt-text.patch
TINYXML2_URL=https://github.com/leethomason/tinyxml2
TINYXML2_SHA=8224e427b655b83dae5e2298f1e6919523a78737

fetch() { # url sha dir
  if [ "$(git -C "$3" rev-parse HEAD 2>/dev/null)" = "$2" ]; then echo "ok   $3 @ $2"; return; fi
  echo "get  $3 @ $2"
  rm -rf "$3"; mkdir -p "$3"
  git -C "$3" init -q
  git -C "$3" remote add origin "$1"
  git -C "$3" fetch -q --depth 1 origin "$2"
  git -C "$3" checkout -q FETCH_HEAD
}

V=$R/tools/render-eval/vendor
fetch $ANKI_URL $ANKI_SHA "$R/vendor/anki"
# only the core translations are needed (docs/build-notes.md); qt-repo and the installer templates are not
git -C "$R/vendor/anki" submodule update --init --depth 1 ftl/core-repo
fetch $LITEHTML_URL $LITEHTML_SHA "$V/litehtml"
fetch $TINYXML2_URL $TINYXML2_SHA "$V/tinyxml2"
fetch $MICROTEX_URL $MICROTEX_SHA "$V/MicroTeX"
P=$R/tools/render-eval/microtex-qt-text.patch
if git -C "$V/MicroTeX" apply --check -R "$P" 2>/dev/null; then echo "ok   MicroTeX patch applied"
else git -C "$V/MicroTeX" apply "$P" && echo "done MicroTeX patch applied"; fi
