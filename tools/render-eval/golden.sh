#!/bin/sh
# Golden PNGs of every demo card through ui/htmlview (question above answer, like the study screen).
# usage: golden.sh [build-dir]   -> out/golden/NN.png ; needs tests/fixtures/demo-cards.json (core/tests/gen_demo.rs)
R=$(cd "$(dirname "$0")" && pwd); B=${1:-$R/build}; F=$R/../../tests/fixtures
O=$R/out/golden; T=$(mktemp -d); mkdir -p $O; rm -f $O/*.png
export QT_QPA_PLATFORM=offscreen MICROTEX_RES=${MICROTEX_RES:-$R/vendor/MicroTeX} HV_MEDIA=$F/demo-media
python3 - "$F/demo-cards.json" "$T" <<'P'
import json,sys
for i,c in enumerate(json.load(open(sys.argv[1]))):
    for k in "qa": open(f"{sys.argv[2]}/{i:02d}.{k}.html","w").write(c[k])
    open(f"{sys.argv[2]}/{i:02d}.css","w").write(c["css"])
P
cd $R/vendor/MicroTeX || exit 1
for q in $T/*.q.html; do n=$(basename $q .q.html)
 HV_ANSWER=$T/$n.a.html HV_CSS=$T/$n.css $B/render-eval hv $q $O/$n.png; done
rm -rf $T
