#!/bin/sh
# usage: run.sh [build-dir]; renders all cards in both modes into out/ (cwd must hold MicroTeX res/ for fonts)
R=$(cd "$(dirname "$0")" && pwd); B=${1:-$R/build}
export QT_QPA_PLATFORM=offscreen
cd $R/vendor/MicroTeX || exit 1
for c in $R/cards/*.html; do n=$(basename $c .html)
 for m in qt lh; do $B/render-eval $m $c $R/out/$n.$m.png; done; done
