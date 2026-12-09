# Device test checklist (run on the Paper Pro)

Nothing here could be verified without the tablet. Use a COPY of any real collection, never your only one. Open an ssh session first: `ssh root@10.11.99.1`. App dir: `/home/root/xovi/exthome/appload/rmanki-offline`. Logs: run `backend/anki.sh` by hand from ssh to see stderr, or `journalctl -u xochitl --since "5 min ago" | grep -i -E "anki|rmanki|entry"`.

Helpers (on the tablet):

    PID=$(pidof entry)
    watch -n 2 "grep -E 'VmRSS|VmHWM' /proc/$PID/status"     # RSS now / peak
    free -m                                                    # whole-system headroom

## 1. Install sanity
- [ ] `ssh root@10.11.99.1 "cd /home/root/xovi/exthome/appload/rmanki-offline/backend && LD_LIBRARY_PATH=libs ldd ./entry | grep 'not found'"` prints nothing. Pass: no missing libs. (If anything shows, send it back: the Qt libs the device lacks are what matter.)
- [ ] App icon shows in AppLoad, tap launches fullscreen. Pass: first screen draws.

## 2. Cold start
- [ ] Empty collection: time from tap to first drawn frame (phone video, count frames). Pass: under 3 s.
- [ ] Reboot the tablet (cold page cache), with the 50k collection from item 3 installed: tap to deck list. Pass: under 8 s.

## 3. Large collection
- [ ] Import a 50k-card `.apkg` (with the progress screen). Pass: finishes without OOM-kill (`dmesg | grep -i kill` empty); record wall time.
- [ ] While idle on the deck list: read VmRSS. Pass: under 250 MB; VmHWM during import under 400 MB. Record both.
- [ ] `free -m` available stays above 300 MB with xochitl running.
- [ ] Open a deck, answer 20 cards. Pass: each answer-to-next-card under 500 ms, RSS growth under 20 MB.

## 4. Media-heavy deck
- [ ] Import a deck with about 5k media files (images). Pass: import finishes; image cards show their images; RSS under item 3's limit.
- [ ] A card with a large image (over 3 MP) renders scaled to width and does not crash. Pass: visible, under 1.5 s to show.
- [ ] Cards with `[sound:]` show the audio label, no crash. MathJax `\(x\)` cards show typeset math (needs `res/` next to the binary).

## 5. Refresh modes (each view; note ghosting, flashing, lag)
- [ ] Deck list, question, answer reveal, grading buttons, counts screen, import progress, settings.
- Pass: no full-screen flash on a plain answer reveal; no ghost text persisting over 3 cards; text legible. Record which view looks wrong, with a photo.

## 6. Pen latency
- [ ] Tap the buttons with the pen and draw on any pen-enabled view. Pass: tap-to-visible under 150 ms; no missed taps in 30 attempts; pen and finger do not both fire.

## 7. Crash recovery
- [ ] Start answering cards. While on a card (and again right after tapping a grade), run `kill -9 $(pidof entry)` over ssh. Repeat 10 times at varied moments.
- [ ] Relaunch each time. Pass: app opens, the collection opens, counts are sane (differ by at most the one in-flight answer), no "database malformed". 
- [ ] Integrity check: with the app closed, `sqlite3 /home/root/.local/share/rmanki/collection.anki2 "pragma integrity_check"` prints `ok` (if sqlite3 is absent, copy the file to the PC and run it there). Also check that `collection.anki2-wal` is replayed (file shrinks or disappears after relaunch).

## 8. Battery
- [ ] Charge to 100%, study continuously for 30 min with typical page turns. Pass: under 4 percentage points drop beyond the same time reading a PDF. Idle app left open 1 h: under 2 points. Record the numbers.

## 9. What to send back
- RSS and `free -m` readings for items 3 and 4, timings for 2 and 3.
- Output of the item 1 `ldd` command.
- stderr from running `backend/anki.sh` by hand (stop xochitl's launch first, or run via ssh with `QTFB_KEY` as set by AppLoad; if it complains `QTFB_KEY not set`, launch from the AppLoad menu and use the journal command above).
- `dmesg | tail -50`, `cat /etc/version`, photos for item 5.
- Never send your collection or auth key.

## 10. Pen writing (WP8, see docs/pen.md)
- [ ] Draw on a question card with the marker. Pass: ink follows the tip with no visible lag beyond the panel's own, strokes are smooth (no polygon corners), line gets thicker with pressure. Record pen-to-ink latency with a phone video (240 fps if possible).
- [ ] Run `backend/anki.sh` by hand with `RMANKI_PEN_LOG=1` and write 5 strokes. Pass: `draw_us` max under 1000, `send_us` max under 12000; send the lines back.
- [ ] While drawing, no full-screen flash and the card text does not flicker. After pen-up, look for ghosting around the stroke; note if it needs a refresh (no settling update is sent yet).
- [ ] Flip to the answer: strokes stay. Tap a grade: next card starts clean.
- [ ] Undo button removes only the last stroke; Erase clears all; both buttons vanish when no strokes remain.
- [ ] Eraser end of the marker (Paper Pro Marker/Marker Plus): hold it on a stroke. Pass: stroke disappears. If nothing happens, run `evtest /dev/input/event2` while touching with the eraser end and send back the codes (expect BTN_TOOL_RUBBER).
- [ ] Pressure feels right at light and firm touch (assumed max 4096). Pen resting without touching draws nothing.
- [ ] Pen strokes and finger taps do not interfere; the app still starts if `/dev/input/event2` is unreadable (no crash).

## 11. Steps A-C features (UI work from the emulator, all UNVERIFIED on the tablet)
- [ ] Gestures: enable Swipe to answer; on a question any swipe shows the answer, then left=Again, down=Hard, right=Good, up=Easy. Pass: no accidental grades from a plain tap; pen strokes do not trigger swipes.
- [ ] Typed answers: add a "Basic (type in the answer)" card, type, Show answer. Pass: diff shows wrong characters marked (underline/strike with Color display off).
- [ ] Write-then-reveal (Settings): write with the pen on the question, reveal keeps strokes.
- [ ] Backups: Back up now, list shows it, Restore asks for a second tap and the app returns to the deck list with the old data.
- [ ] Stats: header icon and deck menu both open it; the heatmap is readable on the panel without colour.
- [ ] Editing: Edit a card, change a field, Save, Undo edit, Close; preview shows the change. Keyboard stays responsive.
- [ ] Sync on open/close: with an account, open the app (sync starts), close with pending changes (exit may take seconds).
- [ ] Idle power: leave the card screen alone for 5 minutes; see docs/power.md for the expected zero wakeups.

## 12. Display, colour and simplifier (changes after the first device photo, all UNVERIFIED on the tablet)
- [ ] Study a card on the Paper Pro with Color display on: colours (deck counts, grade buttons, red/blue emphasis) are clearly stronger than before. Pass: grade buttons read as solid colour fills.
- [ ] Settings > Refresh test (tap the "RmAnki" footer): tap 0 UFAST, 1 FAST, 2 ANIMATE, 3 CONTENT, 4 UI, then the last button. Note which keeps the colour patches saturated and how long each takes. Pass: CONTENT shows the most colour; tell the developer if UI or another mode looks as good (then menus can use it).
- [ ] "Refresh now" and holding the title bar for about 1 s: the whole screen flashes once and colours/ghosting are clean. If nothing flashes, the server ignores the request message (docs/refresh.md).
- [ ] Full colour refresh every N cards: set 5, flip through 6 cards, one flash. Set off: no flashes.
- [ ] Pen stroke on a card, back to the deck list: no ink on the list; study again: no ink, no Undo button.
- [ ] Settings > Simplify cards on/off with a double-framed deck (several boxes, deck path, tag line): on shows the question once, no frames, no tag line; off shows the card as stored.
