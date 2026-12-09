#!/bin/sh
# Start fakeqtfb window + prototype UI. Data dir RMANKI_DATA (default: fresh temp dir), import dir RMANKI_IMPORT_DIR. No network.
set -e
cd "$(dirname "$0")/../.."
E=build/emu; H=$(mktemp -d)
export RMANKI_DATA=${RMANKI_DATA:-$H/data} RMANKI_IMPORT_DIR=${RMANKI_IMPORT_DIR:-$PWD/tests/fixtures}
export RMANKI_RES_DIR=${RMANKI_RES_DIR:-$PWD/tools/render-eval/vendor/MicroTeX}
mkdir -p $E/ui/platforms; ln -sf /usr/lib/qt6/plugins/platforms/libqoffscreen.so $E/ui/platforms/
./$E/fakeqtfb "$@" & S=$!
trap 'kill $S $U 2>/dev/null; rm -rf $H' EXIT INT TERM
sleep 1
HOME=$H QTFB_KEY=245209899 ./$E/ui/entry & U=$!
wait $S
