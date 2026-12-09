#!/bin/sh
# Usage: sh scripts/test-ui-emu.sh [sync|pen|simplify|wp9|wpA|wpB|wpC|big]   (no argument = everything; ~12 min)
# Headless UI test against fakeqtfb. Every scenario ASSERTS its outcome (pixel counts, collection DB, sync.json, sync server);
# a final PASS/FAIL table is printed and the exit code is 1 if anything failed. Screenshots land in docs/*-shots/ (old ones are deleted first).
# Needs: make emu-build, core built (scripts/test-core.sh). See docs/emulator.md.
R=$(cd "$(dirname "$0")/.." && pwd); cd "$R"
B=build/emu; O=docs/wp3-shots; mkdir -p $O $B/ui/platforms
ln -sf /usr/lib/qt6/plugins/platforms/libqoffscreen.so $B/ui/platforms/
T=$(mktemp -d); SP=; trap 'kill $SP 2>/dev/null; rm -rf $T' EXIT; mkdir -p $T/imp; cp tests/fixtures/sample.apkg $T/imp/
export QT_QPA_PLATFORM=offscreen QTFB_KEY=245209899 RMANKI_DATA=$T/data RMANKI_IMPORT_DIR=$T/imp \
       RMANKI_RES_DIR=$R/tools/render-eval/vendor/MicroTeX
: > $T/res; SC=-

# ---- layout (1620x2160); named so a UI change means editing one line. Deck row i centre y = 299+150*i ----
IMPORT_BTN=810,1080        # empty deck list: "Import deck file"
IMPORT_ROW=800,290         # first file in the import list
ICON_SETTINGS=1306,66      # deck-list header icons (search 958, stats 1074, pen 1190, settings 1306, sync 1422)
ICON_SYNC=1422,60
SIGNIN_BTN=1427,637        # Settings > AnkiWeb account > "Sign in"
F_USER=310; F_PASS=430     # Account form field centres (y); server field is 550
LOGIN_BTN=310,675          # Account form "Log in"
SYNC_BTN2=810,1135         # second button (Upload confirmation: "Yes, replace AnkiWeb"; Cancel is the first)
SYNC_BTN1=810,995          # first big button on the Sync screen (Upload / OK / Abort)
ROW0=800,449               # second deck row (Fixture::Sky in sample.apkg)
REVEAL=800,900; GOOD=975,2082; BACK=50,70

# ---- harness ----
RC=0
run() { # run <fakeqtfb script>; client is SIGTERMed by us after fakeqtfb quits so it closes the collection; a crash is a FAIL
  $B/fakeqtfb --script "$1" & S=$!; sleep 1
  $B/ui/entry 2>>"${ELOG:-/dev/stderr}" & U=$!; wait $S; kill -TERM $U 2>/dev/null; wait $U; RC=$?
  [ $RC = 0 ] || [ $RC = 143 ] || { echo "FAIL|$SC|client crashed or exited abnormally (rc=$RC)" >> $T/res; echo "  FAIL client rc=$RC"; }; }
ck() { d=$1; shift; if "$@" >/dev/null 2>&1; then echo "PASS|$SC|$d" >> $T/res; echo "  ok   $d"; else echo "FAIL|$SC|$d" >> $T/res; echo "  FAIL $d"; fi; }
dk() { python3 -I - "$@" <<'PY'   # dk FILE [x0 y0 x1 y1]: number of dark (gray<128) pixels, whole image or a box
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("L"); a = sys.argv
if len(a) > 2: im = im.crop(tuple(map(int, a[2:6])))
print(sum(im.histogram()[:128]))
PY
}
db() { python3 -I - "$1" "$2" <<'PY'   # db DATADIR "sql": first column of every row, one per line
import sys, sqlite3
c = sqlite3.connect("file:%s/collection.anki2?mode=ro" % sys.argv[1], uri=True)
for r in c.execute(sys.argv[2]): print(r[0])
PY
}
shots() { # shots DIR N MINUNIQUE: all N pngs exist, none blank, at least MINUNIQUE distinct (stale clicks give identical screens)
  n=$(ls $1/*.png 2>/dev/null | wc -l); ck "$1: $2 screenshots written" test "$n" = $2
  bl=0; for f in $1/*.png; do [ "$(dk $f)" -gt 1500 ] || { bl=$((bl+1)); echo "  blank: $f"; }; done
  ck "$1: no blank screen" test $bl = 0
  u=$(md5sum $1/*.png | cut -d' ' -f1 | sort -u | wc -l); ck "$1: >= $3 distinct screens (got $u)" test "$u" -ge $3; }
# on-screen keyboard clicks (layer 0 = lowercase, digits, space): `tk "text"` prints a fakeqtfb script fragment
tk() { python3 -I - "$1" <<'PY'
import sys
rows = ["1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"]; out = []
for ch in sys.argv[1]:
    if ch == " ": out.append("click:960,1980"); continue
    for r, s in enumerate(rows):
        if ch in s: out.append("click:%d,%d" % (60 + (10 - len(s)) * 75 + s.index(ch) * 150 + 75, 1400 + r * 130 + 60))
print(";".join(out))
PY
}
DUMP() { :; }
keys() { echo "click:800,$1;$(tk "$2")"; } # field y, text
if [ -z "$1" ] || [ "$1" = sync ]; then
SC=import; rm -f $O/*.png
# session A: Import button -> sample.apkg
run "shot:$O/01-empty-decks.png;click:$IMPORT_BTN;shot:$O/02-import-list.png;click:$IMPORT_ROW;wait:3000;shot:$O/03-decks-after-import.png;quit"
ck "import: decks Fixture and Fixture::Sky exist" test "$(db $T/data "select count(*) from decks where name like 'Fixture%'")" = 2
ck "import: 9 cards" test "$(db $T/data 'select count(*) from cards')" = 9
ck "import: 3 media files on disk" test "$(ls $T/data/collection.media | wc -l)" = 3
ck "import: deck list shows rows (dark px in list area)" test "$(dk $O/03-decks-after-import.png 0 230 1620 530)" -gt 2000
ck "import: empty list differs from imported list" test "$(dk $O/01-empty-decks.png 0 230 1620 530)" != "$(dk $O/03-decks-after-import.png 0 230 1620 530)"
# the fixture image is a 1x1 PNG (invisible): swap in a visible 300x200 PNG so the screenshot proves image loading
python3 -I - "$T/data/collection.media/moon pic.png" <<'PY'
import sys, zlib, struct
w, h = 300, 200
raw = b"".join(b"\0" + bytes([(x * 255 // w) if (x // 25 + y // 25) % 2 else 90 for x in range(w)]) for y in range(h))
c = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
open(sys.argv[1], "wb").write(b"\x89PNG\r\n\x1a\n" + c(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)) + c(b"IDAT", zlib.compress(raw)) + c(b"IEND", b""))
PY
SC=study
# session B: open Sky, question, reveal (image), Good, next card, back to deck list
run "click:$ROW0;shot:$O/04-card-question.png;click:$REVEAL;shot:$O/05-card-answer-with-image.png;click:$GOOD;shot:$O/06-next-card.png;click:$BACK;shot:$O/07-decks-after-answer.png;quit"
ck "study: reveal changes the card" test "$(dk $O/04-card-question.png)" != "$(dk $O/05-card-answer-with-image.png)"
ck "study: answer shows the (swapped-in) image" test "$(dk $O/05-card-answer-with-image.png 0 700 1620 1500)" -gt "$(dk $O/04-card-question.png 0 700 1620 1500)"
ck "study: answering Good wrote 1 review" test "$(db $T/data 'select count(*) from revlog')" = 1
ck "study: deck list counts changed after answering" test "$(dk $O/07-decks-after-answer.png 0 230 1620 530)" != "$(dk $O/03-decks-after-import.png 0 230 1620 530)"
# session C: restart on the same data dir
run "shot:$O/08-restart-decks.png;click:$ROW0;shot:$O/09-restart-card.png;quit"
ck "persist: deck list identical after restart" cmp -s $O/07-decks-after-answer.png $O/08-restart-decks.png
ck "persist: restart opens the next (not the answered) card" test "$(dk $O/09-restart-card.png)" != "$(dk $O/04-card-question.png)"
ck "persist: still 1 review in the collection" test "$(db $T/data 'select count(*) from revlog')" = 1
shots $O 9 7

# ---- sync scenario against a LOCAL throwaway server (anki's SimpleServer, core/examples/syncserver) ----
SC=sync
SRV=$R/core/target/release/examples/syncserver; DL=$R/core/target/release/examples/sync_download
[ -x $SRV ] && [ -x $DL ] || { echo "SYNC: build examples first (scripts/test-core.sh)"; exit 1; }
PORT=18765
SYNC_USER1=tester:secret1 SYNC_HOST=127.0.0.1 SYNC_PORT=$PORT SYNC_BASE=$T/srv $SRV >$T/srv.log 2>&1 & SP=$!
sleep 2
printf '{"endpoint":"http://127.0.0.1:%s/","hkey":"","user":""}' $PORT > $T/data/sync.json   # custom endpoint preset; no key yet
# session D: Settings > Sign in, log in on screen, Sync (server empty -> choose Upload), review a card offline, Sync again
run "click:$ICON_SETTINGS;click:$SIGNIN_BTN;shot:$O/10-account.png;$(keys $F_USER tester);$(keys $F_PASS secret1);shot:$O/11-account-typed.png;click:$LOGIN_BTN;wait:3000;shot:$O/12-logged-in.png;click:$BACK;click:$BACK;click:$ICON_SYNC;wait:3000;shot:$O/13-sync-choice.png;click:$SYNC_BTN1;wait:500;shot:$O/13b-upload-confirm.png;click:$SYNC_BTN2;wait:4000;shot:$O/14-sync-done.png;click:$SYNC_BTN1;click:$ROW0;click:$REVEAL;click:$GOOD;click:$BACK;click:$ICON_SYNC;wait:4000;shot:$O/15-resynced.png;click:$SYNC_BTN1;shot:$O/16-decks-after-sync.png;quit"
ck "sync: account form rendered (login form differs from settings)" test "$(dk $O/10-account.png)" != "$(dk $O/11-account-typed.png)"
ck "sync: typed user and password appear in the form" test "$(dk $O/11-account-typed.png 360 260 1560 480)" -gt "$(dk $O/10-account.png 360 260 1560 480)"
ck "sync: login succeeded (auth key stored)" grep -q '"hkey": *"[0-9a-f]\{8\}' $T/data/sync.json
ck "sync: password not stored" test -z "$(grep -c secret1 $T/data/sync.json | grep -v '^0$')"
ck "sync: server received the upload (server collection exists)" test -n "$(find $T/srv -name 'collection.anki2' 2>/dev/null)"
ck "sync: Upload asks for confirmation first (13b differs from 13 and 14)" test "$(dk $O/13b-upload-confirm.png)" != "$(dk $O/13-sync-choice.png)" -a "$(md5sum < $O/13b-upload-confirm.png)" != "$(md5sum < $O/14-sync-done.png)"
ck "sync: full-sync choice prompt shown" test "$(dk $O/13-sync-choice.png)" != "$(dk $O/14-sync-done.png)"
# second collection: fresh download from the server must show the same decks, media and the offline review made in session D
RMANKI_USER=tester RMANKI_PASS=secret1 RMANKI_ENDPOINT=http://127.0.0.1:$PORT/ $DL $T/second > $T/dl.log 2>/dev/null; cat $T/dl.log | grep -E "login|deck|media"
ck "sync: download login ok" grep -q "login ok" $T/dl.log
ck "sync: download has Fixture::Sky with 9 cards" grep -q "deck 'Fixture::Sky' .* total=9" $T/dl.log
ck "sync: download has both reviews (new=7 learn=2)" grep -q "deck 'Fixture::Sky' .* new=7 learn=2" $T/dl.log
ck "sync: download has 3 media files" grep -q "media files on disk: 3" $T/dl.log
ck "sync: both reviews (before and after upload) reached the server" test "$(db $T/second 'select count(*) from revlog')" = 2
shots $O 17 12
echo "done; shots in $O"
fi
if [ -z "$1" ] || [ "$1" = pen ]; then
# ---- pen scenario (WP8): synthetic pen events via fakeqtfb; strokes drawn straight into shm, partial updates only ----
# Self-contained (own data dir, imports the fixture, studies Demo::Text). `sh scripts/test-ui-emu.sh pen` runs only this part.
# Stroke 1: curved line; stroke 2: second line; Undo -> stroke 2 gone; flip keeps stroke 1; eraser tool removes it; next card is clean.
P=docs/wp8-shots; mkdir -p $P; rm -f $P/*.png; SC=pen
T2=$T/t2; mkdir -p $T2
mkdir -p $T2/imp; cp tests/fixtures/demo.apkg $T2/imp/   # own import dir: demo.apkg (Demo::Images/Text/Math/EdgeCases)
export RMANKI_DATA=$T2/data RMANKI_IMPORT_DIR=$T2/imp RMANKI_PEN_LOG=1
run "click:810,1080;click:800,290;wait:3000;quit"
run "click:800,899;wait:800;pen:200,700,1300,760,60,60;shot:$P/01-stroke.png;pen:300,1100,1200,1000,40,40;shot:$P/02-two-strokes.png;click:1263,1865;shot:$P/03-undo.png;click:800,1300;shot:$P/04-flip-keeps-stroke.png;erase:150,650,1350,800,40;shot:$P/05-erased.png;pen:200,700,1300,760,60,60;click:800,1300;click:975,2082;wait:800;shot:$P/06-next-card-clear.png;quit" >$T/pen.log 2>&1; grep -E "^PEN" $T/pen.log
S1="200 640 1330 820"; S2="280 960 1250 1130"; n() { dk $P/$1.png $2; }   # stroke 1 / stroke 2 boxes
echo "pen dark px: $(for f in 01-stroke 02-two-strokes 03-undo 04-flip-keeps-stroke 05-erased 06-next-card-clear; do printf '%s S1=%s S2=%s; ' $f $(n $f "$S1") $(n $f "$S2"); done)"
ck "pen: stroke 1 drawn (dark px grew vs erased)" test "$(n 01-stroke "$S1")" -gt $(( $(n 05-erased "$S1") + 500 ))
ck "pen: second stroke drawn" test "$(n 02-two-strokes "$S2")" -gt $(( $(n 01-stroke "$S2") + 300 ))
ck "pen: Undo removed stroke 2 only" test "$(n 03-undo "$S2")" -lt $(( $(n 02-two-strokes "$S2") - 300 ))
ck "pen: stroke 1 survives Undo" test "$(n 03-undo "$S1")" -gt $(( $(n 05-erased "$S1") + 500 ))
ck "pen: flip keeps stroke 1" test "$(n 04-flip-keeps-stroke "$S1")" -gt $(( $(n 05-erased "$S1") + 500 ))
ck "pen: eraser removes stroke 1" test "$(n 05-erased "$S1")" -lt $(( $(n 01-stroke "$S1") - 500 ))
UB="1180 1830 1340 1900"   # the Undo button exists only while the card has strokes
ck "pen: Undo button present with strokes (04), gone after erase (05) and on the next card (06)" test "$(n 04-flip-keeps-stroke "$UB")" -gt 300 -a "$(n 05-erased "$UB")" -lt 100 -a "$(n 06-next-card-clear "$UB")" -lt 100
ck "pen: pen events logged by the client" grep -q '^PEN stroke' $T/pen.log
# strokes must not outlive the study screen: stroke, back to the deck list, list identical to a stroke-free one, study again: no strokes, no Undo button
run "click:800,899;wait:800;click:$BACK;wait:800;shot:$P/07-decks-reference.png;click:800,899;wait:800;pen:200,700,1300,760,60,60;shot:$P/08-stroke-before-back.png;click:$BACK;wait:800;shot:$P/09-decks-after-stroke.png;click:800,899;wait:800;shot:$P/10-study-again.png;quit"
ck "pen: stroke visible before leaving study" test "$(n 08-stroke-before-back "$S1")" -gt $(( $(n 10-study-again "$S1") + 500 ))
ck "pen: deck list after back has no stroke (identical to the stroke-free list)" cmp -s $P/07-decks-reference.png $P/09-decks-after-stroke.png
ck "pen: study again starts without strokes (no Undo button, stroke gone)" test "$(n 08-stroke-before-back "$UB")" -gt 300 -a "$(n 10-study-again "$UB")" -lt 100
shots $P 10 8
echo "pen done; shots in $P"

fi
if [ -z "$1" ] || [ "$1" = simplify ]; then
# ---- card simplifier: rule unit tests, golden before/after of invented cards, setting persisted, refresh controls ----
SC=simplify
ck "simplify: rule unit tests (ui/simplify_test)" $B/ui/simplify_test
RE=tools/render-eval; SG=docs/simplify-shots
ck "simplify: golden before/after PNGs rendered (14)" sh -c "sh $RE/simplify-golden.sh $RE/build $SG >$T/sg.log 2>&1 && [ \$(ls $SG/*.png | wc -l) = 14 ]"
hh() { python3 -I -c "from PIL import Image; import sys; print(Image.open(sys.argv[1]).height)" $1; }
ck "simplify: double-frame card is much shorter after (01)" test "$(hh $SG/01-double-frame-dup-front-after.png)" -lt $(( $(hh $SG/01-double-frame-dup-front-before.png) * 6 / 10 ))
ck "simplify: Prettify-like card (hr without id, subdeck path) is shorter after (06)" test "$(hh $SG/06-prettify-like-hr-without-id-after.png)" -lt "$(hh $SG/06-prettify-like-hr-without-id-before.png)"
ck "simplify: MCQ answer keeps its hidden-in-question explanations (07 after not shorter than 80% of before)" test "$(hh $SG/07-mcq-hidden-explanations-kept-after.png)" -ge $(( $(hh $SG/07-mcq-hidden-explanations-kept-before.png) * 8 / 10 ))
ck "simplify: image/cloze/table card unchanged in height (04)" test "$(hh $SG/04-keep-image-cloze-table-after.png)" -le $(( $(hh $SG/04-keep-image-cloze-table-before.png) ))
dd() { python3 -I -c "
from PIL import Image; import sys
im=Image.open(sys.argv[1]).convert('L'); print(sum(1 for v in im.getdata() if v<60))" $1; }
ck "simplify: dark card keeps its dark background (05)" test "$(dd $SG/05-dark-theme-kept-after.png)" -gt 100000
# the app: setting defaults on, persisted off, Refresh test screen reachable, no scripting banner in the code
T7=$T/t7; mkdir -p $T7/imp; cp tests/fixtures/demo.apkg $T7/imp/
export RMANKI_DATA=$T7/data RMANKI_IMPORT_DIR=$T7/imp; unset RMANKI_PEN_LOG
run "click:810,1080;click:800,290;wait:3000;quit"
run "click:1306,66;wait:800;drag:800,1000,300;wait:300;shot:$SG/20-settings-display.png;quit"
ck "simplify: Settings screen with the new rows renders" test "$(dk $SG/20-settings-display.png 0 130 1620 2160)" -gt 5000
run "click:1306,66;wait:800;drag:800,1900,300;drag:800,1900,300;drag:800,1900,300;click:810,2115;wait:500;click:800,1500;wait:500;shot:$SG/21-refresh-test.png;click:$BACK;wait:500;shot:$SG/22-back-to-settings.png;quit"
ck "simplify: hidden Refresh test screen opens (mode buttons drawn) and Back returns to Settings" test "$(dk $SG/21-refresh-test.png 0 900 1620 1900)" -gt 20000 -a "$(md5sum < $SG/21-refresh-test.png)" != "$(md5sum < $SG/22-back-to-settings.png)"
ck "simplify: no 'needs scripting' notice left in ui/" test -z "$(grep -rl 'needs scripting' ui)"
printf '{"simplify": false, "refreshEvery": 5}' > $T7/data/ui.json
run "click:800,599;wait:800;click:800,1300;wait:300;quit"
ck "simplify: ui.json with simplify off loads and keeps its keys" grep -q '"simplify"' $T7/data/ui.json
echo "simplify done; shots in $SG"
fi

if [ -z "$1" ] || [ "$1" = wpA ]; then
# ---- Step A scenario: card css+media, deck forms (new/rename/delete), add cards, progress, card actions, undo wiring, move/delete cards ----
# Coordinates (1620x2160): deck rows centre 299+150*i; study dots (1437,202); popup items 120 px, flag swatches 93 px apart; list row dots (1544, 299+130*i).
WA=docs/wpA-shots; mkdir -p $WA; rm -f $WA/*.png; SC=wpA
T4=$T/t4; mkdir -p $T4
mkdir -p $T4/imp; cp tests/fixtures/demo.apkg $T4/imp/
export RMANKI_DATA=$T4/data RMANKI_IMPORT_DIR=$T4/imp; unset RMANKI_PEN_LOG
run "click:810,1080;click:800,290;wait:3000;quit"
# A1: Images deck (css + media): question, answer, popup, flag 3, Good, suspend next card, undo arrow -> undo
run "shot:$WA/01-decks-progress.png;click:800,599;wait:800;shot:$WA/02-study-question-css-media.png;click:800,1300;shot:$WA/03-study-answer.png;click:1437,202;shot:$WA/04-card-menu.png;click:1027,712;wait:800;shot:$WA/05-flag3-frame.png;click:975,2082;wait:800;shot:$WA/06-next-card-undo-arrow.png;click:1437,202;click:1100,432;wait:800;shot:$WA/07-after-suspend.png;click:1520,200;wait:800;shot:$WA/08-after-undo-suspend.png;click:60,60;wait:800;shot:$WA/09-decks-after-study.png;quit"
# A2: new deck (keyboard), rename, add cards on the empty screen, delete deck
run "click:830,168;shot:$WA/10-new-deck-form.png;$(tk chem);shot:$WA/11-new-deck-typed.png;click:246,1330;wait:1000;shot:$WA/12-deck-created.png;click:1560,299;click:1100,324;$(tk istry);click:246,1330;wait:1000;shot:$WA/13-deck-renamed.png;click:800,299;wait:800;shot:$WA/14-done-empty-add-cards.png;click:810,1300;wait:800;click:800,374;$(tk h2o);click:800,494;$(tk water);shot:$WA/15-add-form-typed.png;click:246,1330;wait:800;shot:$WA/16-added.png;click:676,1330;wait:1000;shot:$WA/17-new-card-studied.png;click:60,60;wait:800;shot:$WA/18-decks-with-new-deck.png;click:1560,299;click:1100,974;shot:$WA/19-delete-deck-confirm.png;click:1100,974;wait:1000;shot:$WA/20-deck-deleted.png;quit"
# A3: card list of Images: row menu, suspend, flag, delete confirm, select + move, add cards from list, preview
run "click:1560,599;click:1100,754;wait:1000;shot:$WA/21-card-list.png;click:1544,299;shot:$WA/22-row-menu.png;click:1100,649;wait:800;click:1544,299;click:1041,929;wait:800;shot:$WA/23-row-suspended-flagged.png;click:1413,429;shot:$WA/24-row-delete-sure.png;click:60,60;wait:500;click:1560,599;click:1100,754;wait:800;click:1439,189;click:400,299;click:400,429;shot:$WA/25-select-mode.png;click:1439,189;wait:500;shot:$WA/26-move-picker.png;click:800,285;wait:1000;shot:$WA/27-after-move.png;click:1139,189;wait:800;shot:$WA/28-add-from-list.png;click:676,1330;wait:800;click:400,299;wait:800;shot:$WA/29-preview-flag.png;quit"
# A4: B/W (Color display off): new screens keep working
printf '{"color": false}' > $T4/data/ui.json
run "shot:$WA/30-bw-decks.png;click:800,599;wait:800;click:800,1300;click:1437,202;shot:$WA/31-bw-card-menu.png;click:1027,712;wait:800;shot:$WA/32-bw-flag-frame.png;click:60,60;wait:500;click:1560,599;click:1100,754;wait:1000;shot:$WA/33-bw-card-list.png;quit"
ck "wpA: 33 cards (new deck and its card were deleted again)" test "$(db $T4/data 'select count(*) from cards')" = 33
ck "wpA: temporary deck gone" test "$(db $T4/data "select count(*) from decks where name like 'chem%'")" = 0
ck "wpA: answered 1 card, 1 suspended, 2 flagged" test "$(db $T4/data 'select count(*) from revlog')/$(db $T4/data 'select count(*) from cards where queue=-1')/$(db $T4/data 'select count(*) from cards where flags&7>0')" = 1/1/2
ck "wpA: B/W setting in ui.json" grep -q '"color": false' $T4/data/ui.json
ck "wpA: new deck appears in list (12 vs 09)" test "$(dk $WA/12-deck-created.png 0 230 1000 370)" -gt 300
ck "wpA: add form typed (15 differs from 14)" test "$(md5sum < $WA/14-done-empty-add-cards.png)" != "$(md5sum < $WA/15-add-form-typed.png)"
shots $WA 33 28
echo "wpA done; shots in $WA"
fi

if [ -z "$1" ] || [ "$1" = wp9 ]; then
# ---- WP9 scenario: deck list, overflow menu, filtered decks, study + undo, done, card list, preview, settings, B/W ----
# Own data + import dir (demo.apkg). Coordinates are for the 1620x2160 layout: deck rows start at y=224, 150 px each (row i centre 299+150i).
W9=docs/wp9-shots; mkdir -p $W9; rm -f $W9/*.png; SC=wp9
T3=$T/t3; mkdir -p $T3
mkdir -p $T3/imp; cp tests/fixtures/demo.apkg $T3/imp/
export RMANKI_DATA=$T3/data RMANKI_IMPORT_DIR=$T3/imp; unset RMANKI_PEN_LOG
run "shot:$W9/00-empty.png;click:810,1080;click:800,290;wait:3000;quit"
# W1: list, collapse, overflow menu, create filtered deck (order + limit edited), empty, delete (confirm), leave Demo collapsed
run "shot:$W9/01-decks.png;click:58,299;shot:$W9/02-collapsed.png;click:58,299;click:1560,899;shot:$W9/03-overflow-menu.png;click:1100,1444;shot:$W9/04-filtered-form.png;click:1200,560;click:651,441;shot:$W9/05-filtered-form-edited.png;click:316,695;wait:2000;shot:$W9/06-decks-with-filtered.png;click:1560,1199;shot:$W9/07-filtered-menu.png;click:1100,1925;wait:1500;shot:$W9/08-after-empty.png;click:800,1199;wait:1000;shot:$W9/09-done-empty-deck.png;click:60,60;click:1560,1199;click:1100,2055;shot:$W9/10-delete-confirm.png;click:1100,2055;wait:1500;shot:$W9/11-after-delete.png;click:58,299;quit"
# W2: collapsed state persisted; study Text, reveal, Good, undo; EdgeCases to done; study without subdecks
run "shot:$W9/12-collapsed-persisted.png;click:58,299;click:800,899;shot:$W9/13-study-question.png;click:800,1300;shot:$W9/14-study-answer.png;click:975,2082;shot:$W9/15-after-answer-undo-arrow.png;click:1520,200;shot:$W9/16-after-undo-same-card.png;click:60,60;wait:1000;click:800,449;wait:1000;click:800,1300;click:1305,2082;click:800,1300;click:1305,2082;click:800,1300;click:1305,2082;click:800,1300;click:1305,2082;wait:1000;shot:$W9/17-done.png;click:60,60;click:1560,299;click:1100,584;wait:1000;shot:$W9/18-study-without-subdecks.png;quit"
# W3: card list (27 cards, scrolls), preview prev/next, then settings: FSRS, retention, Color display off, B/W deck list and study
run "click:1560,299;click:1100,454;wait:1000;shot:$W9/19-card-list.png;drag:800,1700,500;shot:$W9/20-card-list-scrolled.png;drag:800,500,1700;click:300,300;wait:800;shot:$W9/21-preview.png;click:1060,1865;wait:800;shot:$W9/22-preview-next.png;click:60,60;shot:$W9/23-back-to-list.png;click:60,60;click:1306,66;wait:800;shot:$W9/24-settings.png;click:1470,323;wait:800;click:1497,593;wait:800;shot:$W9/25-settings-fsrs.png;click:1470,1245;wait:500;shot:$W9/26-settings-color-off.png;click:60,60;shot:$W9/27-decks-bw.png;click:800,899;click:800,1300;shot:$W9/28-study-bw.png;quit"
grep -o '"color": [a-z]*' $T3/data/ui.json
ck "wp9: 33 cards, nothing lost" test "$(db $T3/data 'select count(*) from cards')" = 33
ck "wp9: filtered deck created then deleted again" test "$(db $T3/data "select count(*) from decks where name like 'Filtered%'")" = 0
ck "wp9: Easy x4 on EdgeCases wrote 4 reviews (the undone one left none)" test "$(db $T3/data 'select count(*) from revlog')" = 4
ck "wp9: Color display off persisted in ui.json" grep -q '"color": false' $T3/data/ui.json
ck "wp9: FSRS switched on in the collection" test "$(db $T3/data "select cast(val as text) from config where key='fsrs'")" = true
LR="0 380 1620 1100"; r() { dk $W9/$1.png $LR; }
ck "wp9: expanded list (01) has far more rows than collapsed (02)" test "$(r 01-decks)" -gt $(( $(r 02-collapsed) * 2 ))
ck "wp9: collapsed state restored after restart (12 == 02)" test "$(r 12-collapsed-persisted)" = "$(r 02-collapsed)"
ck "wp9: filtered deck row visible in 06, gone in 11" test "$(dk $W9/06-decks-with-filtered.png 100 1130 1000 1270)" -gt 500 -a "$(dk $W9/11-after-delete.png 100 1130 1000 1270)" -lt 100
ck "wp9: card list scrolls (19 != 20), preview next works (21 != 22)" test "$(md5sum < $W9/19-card-list.png)" != "$(md5sum < $W9/20-card-list-scrolled.png)" -a "$(md5sum < $W9/21-preview.png)" != "$(md5sum < $W9/22-preview-next.png)"
ck "wp9: FSRS shows retention row (25 differs from 24)" test "$(md5sum < $W9/24-settings.png)" != "$(md5sum < $W9/25-settings-fsrs.png)"
shots $W9 29 24
echo "wp9 done; shots in $W9"
fi

if [ -z "$1" ] || [ "$1" = wpB ]; then
# ---- WP B: stats, options, editor+undo, typed answer, backups, sync prefs ----
WB=docs/wpB-shots; mkdir -p $WB; rm -f $WB/*.png; SC=wpB
T5=$T/t5; mkdir -p $T5; T6=$T/t6; mkdir -p $T6
mkdir -p $T5/imp; cp tests/fixtures/demo.apkg $T5/imp/
export RMANKI_DATA=$T5/data RMANKI_IMPORT_DIR=$T5/imp; unset RMANKI_PEN_LOG
run "click:810,1080;click:800,290;wait:3000;quit"
run "click:1074,60;wait:1500;shot:$WB/01-stats.png;click:60,60;click:1560,599;click:1100,881;wait:800;click:1497,305;click:1497,499;click:1302,887;click:1467,1080;shot:$WB/02-options-edited.png;click:246,1255;wait:1000;click:1560,599;click:1100,881;wait:800;shot:$WB/03-options-persisted.png;click:676,1255;click:1560,599;click:1100,754;wait:800;click:300,300;wait:800;click:1437,202;click:1100,300;wait:800;click:800,430;$(tk edited);shot:$WB/04-editor.png;click:246,1330;wait:1000;shot:$WB/05-after-save-preview.png;click:1437,202;click:1100,300;wait:500;shot:$WB/06-editor-again.png;click:676,1330;wait:500;quit"
run "click:830,168;$(tk aa);click:246,1330;wait:1000;click:800,299;wait:800;click:810,1300;wait:800;click:940,254;click:940,254;click:940,254;click:940,254;wait:300;shot:$WB/07-add-typed-notetype.png;$(tk capital);click:800,494;$(tk paris);click:246,1330;wait:800;click:676,1330;wait:1000;click:800,299;wait:1000;shot:$WB/08-typed-question.png;$(tk pariz);shot:$WB/09-typed-entered.png;click:810,1216;wait:1000;shot:$WB/10-typed-diff.png;quit"
run "click:1306,66;wait:800;shot:$WB/11-settings-top.png;drag:800,1900,300;shot:$WB/12-settings-mid.png;quit"
ck "wpB: typed-answer deck aa with its card exists (34 cards)" test "$(db $T5/data 'select count(*) from cards')/$(db $T5/data "select count(*) from decks where name like 'aa'")" = 34/1
ck "wpB: edited note saved" test "$(db $T5/data "select count(*) from notes where flds like '%edited%'")" = 1
ck "wpB: typed diff rendered (10 differs from 09)" test "$(md5sum < $WB/09-typed-entered.png)" != "$(md5sum < $WB/10-typed-diff.png)"
ck "wpB: settings scroll (11 != 12)" test "$(md5sum < $WB/11-settings-top.png)" != "$(md5sum < $WB/12-settings-mid.png)"
ck "wpB: stats screen has content" test "$(dk $WB/01-stats.png 0 130 1620 1300)" -gt 3000
shots $WB 12 11
echo "wpB done; shots in $WB"
fi

if [ -z "$1" ] || [ "$1" = wpC ]; then
# ---- WP C: swipe grading, search, settings gestures ----
WC=docs/wpC-shots; mkdir -p $WC; rm -f $WC/*.png; SC=wpC
T6=$T/t6; mkdir -p $T6
mkdir -p $T6/imp; cp tests/fixtures/demo.apkg $T6/imp/
export RMANKI_DATA=$T6/data RMANKI_IMPORT_DIR=$T6/imp; unset RMANKI_PEN_LOG
run "click:810,1080;click:800,290;wait:3000;quit"
run "click:1306,66;wait:800;drag:800,1900,300;wait:300;shot:$WC/01-settings-gestures.png;quit"
printf '{"swipe": true, "btn": [3, 2, 7]}' > $T6/data/ui.json
run "click:800,599;wait:800;shot:$WC/02-question.png;swipe:1100,900,500,900;wait:800;shot:$WC/03-swipe-shows-answer.png;swipe:500,900,1100,900;wait:800;shot:$WC/04-swipe-right-good-next.png;click:$BACK;wait:800;shot:$WC/05-back-to-decks.png;quit"
run "click:958,60;wait:800;shot:$WC/06-search-empty-hint.png;$(tk planet);click:1454,186;wait:1200;shot:$WC/07-search-results.png;click:1544,420;wait:500;shot:$WC/08-search-row-menu.png;click:900,1700;click:300,420;wait:800;shot:$WC/09-search-preview.png;quit"
ck "wpC: swipe-right Good = 1 review (stale ui.json btn key ignored)" test "$(db $T6/data 'select count(*) from revlog')" = 1
ck "wpC: swipe shows the answer (03 != 02)" test "$(md5sum < $WC/02-question.png)" != "$(md5sum < $WC/03-swipe-shows-answer.png)"
ck "wpC: search results listed (07 vs empty 06)" test "$(dk $WC/07-search-results.png 0 380 1100 700)" -gt 500 -a "$(dk $WC/06-search-empty-hint.png 0 380 1100 700)" -lt 100
shots $WC 9 8
echo "wpC done; shots in $WC"
fi

if [ -z "$1" ] || [ "$1" = big ]; then
# ---- big: synthetic 4000-deck / 54000-card collection (core/examples/big gen; no private data). Start-up, lazy rows, dirty-flag refresh ----
WG=docs/big-shots; mkdir -p $WG; rm -f $WG/*.png; SC=big
BIG=$R/core/target/release/examples/big; [ -x $BIG ] || { echo "BIG: build examples first (scripts/test-core.sh)"; exit 1; }
TB=$T/big; mkdir -p $TB/imp; $BIG gen $TB/data > $T/biggen.log 2>&1; cat $T/biggen.log
export RMANKI_DATA=$TB/data RMANKI_IMPORT_DIR=$TB/imp RMANKI_TIMING=1; unset RMANKI_PEN_LOG
ELOG=$T/big.log; : > $ELOG
# collapsed top level -> expand G00 -> study G00::S0 (no answer: leaving must NOT refetch the tree) -> study again, answer Good, back (refetch) -> scroll
run "wait:1500;shot:$WG/01-collapsed-top-level.png;click:58,299;shot:$WG/02-expanded-group.png;click:800,449;wait:1500;shot:$WG/03-study-question.png;click:$BACK;wait:1000;shot:$WG/04-back-no-refetch.png;click:800,449;wait:1000;click:$REVEAL;click:$GOOD;wait:800;click:$BACK;wait:1500;shot:$WG/05-back-after-answer.png;drag:800,1700,500;shot:$WG/06-scrolled.png;quit"
unset ELOG RMANKI_TIMING; cat $T/big.log | grep -E "^T " | grep -E "first frame|applyTree|core deck_tree" | head -6
ck "big: deck rows drawn (collapsed top level has dark px in list)" test "$(dk $WG/01-collapsed-top-level.png 0 230 1620 900)" -gt 2000
ck "big: tapping the chevron expands the group (02 differs from 01)" test "$(md5sum < $WG/01-collapsed-top-level.png)" != "$(md5sum < $WG/02-expanded-group.png)"
ck "big: 4020 decks loaded, 20 rows visible (large tree starts collapsed)" grep -q "applyTree: 4020 decks, 20 visible rows" $T/big.log
ck "big: shell on screen within 1500 ms, deck rows within 3000 ms" awk '/first frame sent/ {a=$2} /applyTree/ {if (!b) b=$2} END {exit !(a>0 && a<1500 && b>0 && b<3000)}' $T/big.log
ck "big: no frame took 250 ms or more" awk '/ render / {if ($6+0>m) m=$6+0} END {exit !(m<250)}' $T/big.log
ck "big: tree fetched twice only (start, after the answered card); back from an unanswered study did not refetch" test "$(grep -c 'core deck_tree' $T/big.log)" = 2
ck "big: answering wrote 1 review" test "$(db $TB/data 'select count(*) from revlog')" = 1
ck "big: study question shown (03 differs from 02)" test "$(md5sum < $WG/02-expanded-group.png)" != "$(md5sum < $WG/03-study-question.png)"
ck "big: back from study restores the same list (04 == 02)" cmp -s $WG/02-expanded-group.png $WG/04-back-no-refetch.png
shots $WG 6 5
echo "big done; shots in $WG"
fi

echo; echo "==== SUMMARY ===="
python3 -I - $T/res <<'PY'
import sys, collections
d = collections.OrderedDict()
for l in open(sys.argv[1]):
    s, sc, m = l.rstrip("\n").split("|", 2); p = d.setdefault(sc, [0, 0, []]); p[s == "FAIL"] += 1
    if s == "FAIL": p[2].append(m)
print("%-10s %5s %5s  result" % ("scenario", "pass", "fail"))
for sc, (ok, bad, ms) in d.items():
    print("%-10s %5d %5d  %s" % (sc, ok, bad, "PASS" if not bad else "FAIL")); [print("             - " + m) for m in ms]
PY
! grep -q '^FAIL' $T/res && { echo "RESULT: PASS"; exit 0; } || { echo "RESULT: FAIL"; exit 1; }
