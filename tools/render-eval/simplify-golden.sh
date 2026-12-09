#!/bin/sh
# Before/after PNGs of the invented cards in tests/fixtures/simplify-cards.json through ui/htmlview, with and without the simplifier.
# usage: simplify-golden.sh [build-dir] [out-dir]   (default out: docs/simplify-shots). Eyeball; no pixel compare.
R=$(cd "$(dirname "$0")" && pwd); B=${1:-$R/build}; F=$R/../../tests/fixtures; O=${2:-$R/../../docs/simplify-shots}
T=$(mktemp -d); mkdir -p "$O"; O=$(cd "$O" && pwd); rm -f "$O"/*.png; B=$(cd "$B" && pwd)
export QT_QPA_PLATFORM=offscreen MICROTEX_RES=${MICROTEX_RES:-$R/vendor/MicroTeX} HV_MEDIA=$F/demo-media
python3 - "$F/simplify-cards.json" "$T" <<'P'
import json,sys
for c in json.load(open(sys.argv[1])):
    n=c["name"]
    for k in "qa": open(f"{sys.argv[2]}/{n}.{k}.html","w").write(c[k])
    open(f"{sys.argv[2]}/{n}.css","w").write(c["css"]); open(f"{sys.argv[2]}/{n}.meta","w").write(c["deck"]+"\n"+" ".join(c["tags"]))
P
cd $R/vendor/MicroTeX || exit 1
for q in $T/*.q.html; do n=$(basename $q .q.html)
 HV_DECK=$(sed -n 1p $T/$n.meta) HV_TAGS=$(sed -n 2p $T/$n.meta)
 export HV_DECK HV_TAGS
 HV_ANSWER=$T/$n.a.html HV_CSS=$T/$n.css HV_SIMPLIFY=0 $B/render-eval hv $q "$O/$n-before.png"
 HV_ANSWER=$T/$n.a.html HV_CSS=$T/$n.css HV_SIMPLIFY=1 $B/render-eval hv $q "$O/$n-after.png"
done
rm -rf $T
