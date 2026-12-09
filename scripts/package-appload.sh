#!/bin/bash
# Assemble the AppLoad app folder and dist/rmanki-appload.tar.gz from existing build outputs.
# Does not rebuild unless an artifact is missing (then calls the existing build scripts).
set -e
R=$(cd "$(dirname "$0")/.." && pwd)
SDK=${RM_SDK:-$HOME/Tools/remarkable-toolchain}   # SDK install dir
SYS=$SDK/sysroots/cortexa53-crypto-remarkable-linux
CORE=$R/core/target/aarch64-unknown-linux-gnu/release
ENTRY=$R/build/ui-aarch64/entry
RES=$R/tools/render-eval/vendor/MicroTeX/res
[ -f $CORE/librmanki_core.so ] || "$R/scripts/build-core-aarch64.sh"
[ -f $ENTRY ] || "$R/scripts/build-ui-aarch64.sh"
STRIP=$(ls $SDK/sysroots/x86_64-*/usr/bin/aarch64-*/aarch64-*-strip | head -1)

OUT=$R/dist/rmanki-offline; rm -rf $OUT; mkdir -p $OUT/backend/libs $OUT/backend/platforms
cp $R/packaging/external.manifest.json $R/packaging/icon.png $OUT/
cp $R/packaging/anki.sh $OUT/backend/anki.sh; chmod +x $OUT/backend/anki.sh
cp $ENTRY $OUT/backend/entry; $STRIP $OUT/backend/entry
cp $CORE/librmanki_core.so $OUT/backend/libs/; $STRIP $OUT/backend/libs/librmanki_core.so
cp $SYS/usr/lib/plugins/platforms/libqoffscreen.so $OUT/backend/platforms/
cp -r $RES $OUT/backend/res

# Bundle every NEEDED lib found in the SDK sysroot except glibc itself (device provides libc/libm/ld.so).
libdirs="$SYS/usr/lib $SYS/lib"
find_lib() { for d in $libdirs; do [ -e $d/$1 ] && { echo $d/$1; return; }; done; return 0; }
queue="$OUT/backend/entry $OUT/backend/libs/librmanki_core.so $OUT/backend/platforms/libqoffscreen.so"
seen=" "
while [ -n "$queue" ]; do
  set -- $queue; f=$1; shift; queue="$*"
  for n in $(readelf -d $f | sed -n 's/.*NEEDED.*\[\(.*\)\]/\1/p'); do
    case "$seen" in *" $n "*) continue;; esac; seen="$seen$n "
    case $n in libc.so.*|libm.so.*|libdl.so.*|libpthread.so.*|librt.so.*|ld-linux-*) continue;; esac
    [ -e $OUT/backend/libs/$n ] && continue
    p=$(find_lib $n)
    if [ -z "$p" ]; then echo "MISSING in SDK: $n (needed by $f)" >&2; continue; fi
    [ -f $OUT/backend/libs/$n ] || { cp -L $p $OUT/backend/libs/$n; queue="$queue $OUT/backend/libs/$n"; }
  done
done
chmod -R u+w $OUT
echo "bundled libs:"; ls -l $OUT/backend/libs | awk '{print $5, $9}'
tar -C $R/dist -czf $R/dist/rmanki-appload.tar.gz rmanki-offline
ls -l $R/dist/rmanki-appload.tar.gz
