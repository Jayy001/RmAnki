# Pen writing (WP8)

Code: `ui/penthread.*` (all pen logic), `tools/fakeqtfb` (synthetic pen), 3 lines in `ui/renderer.cpp`, ~6 in `ui/main.cpp`.

## Design
- Input: same evdev device as the prototype (`/dev/input/event2`, ABS_X/Y/PRESSURE, BTN_TOUCH, SYN_REPORT). If it cannot be opened, the thread keeps running (touch/terminate via qtfb) and accepts qtfb `INPUT_PEN_*` messages instead (emulator path; ignored when evdev is open, so no double drawing).
- Strokes are vector data (points + pressure width). New segments are painted (antialiased QPainter) directly into the qtfb shm; nothing else is composed or copied.
- Smoothing: quadratic Bezier per sample through midpoints (control point = sample), width interpolated from pressure (`2 + 6*p/4096` px, EMA-smoothed). Every sample is kept; the curve lags the pen by one sample, the tail piece is drawn at pen-up.
- Updates: dirty rect of the new piece (padded by half the width + 2), unioned and sent at most every 8.3 ms (120 Hz) as `sendPartialUpdate`; flushed immediately at pen-up. Waveform `REFRESH_MODE_UFAST` from pen-down (the only use of UFAST in the app; full-frame updates use the colour waveform, see docs/refresh.md); at pen-up the view's mode (`Renderer::refreshMode()`, passed in by `frameReady`) is restored. `frameReady` does not touch the mode while the pen is down.
- Full-frame path (`frameReady`): `PenThread::compose(base)` copies the canvas into shm and replays all strokes on top, so a re-render never wipes strokes. It also keeps a ref-counted copy of the canvas used to restore areas on undo/erase.
- Eraser: `BTN_TOOL_RUBBER` (the marker's eraser end) while touching deletes every stroke that has a sample within 20 px of the eraser path; the affected rect is restored from the canvas and updated partially. This code is the standard Linux input code for the rubber tool; whether the Paper Pro marker reports it is UNVERIFIED (see checklist). Fallbacks that already exist: on-screen Undo and Erase (clear all) buttons.
- Undo: Undo button (left of Erase, only shown when strokes exist) pops the last stroke, partial update of its box. Strokes survive question->answer flip. `Renderer` calls `clearStrokes()` (which also empties the undo stack, they are the same list) on the next card and whenever the app state leaves STUDY (back to the deck list, settings, ...); asserted by `scripts/test-ui-emu.sh pen` (deck list identical to a stroke-free one, study again has no strokes and no Undo button).

## Host measurements (emulator, offscreen, `RMANKI_PEN_LOG=1`, `scripts/test-ui-emu.sh pen`)
Synthetic pen at 250 Hz (4 ms/sample), 1100 px curves. Output line per stroke, typical:

    PEN stroke samples=61 updates=28 draw_us mean=28 max=72 send_us mean=6400 max=9200 bytes=36000

- `draw_us`: sample received -> painted into shm: ~25-45 us mean, max under 100 us.
- `send_us`: oldest unsent sample -> `sendPartialUpdate` returned: mean ~6 ms, max ~9 ms. That is the deliberate 120 Hz coalescing wait (8.3 ms budget), not processing time; with the cap off it equals `draw_us`. 61 samples -> 28 messages.
- Bytes: 27-37 KB of dirty rectangle per ~1100 px stroke (sum of w*h*3 over its updates); same order of bytes written to shm.
- Before: pen drawing itself was already partial (one update per SYN_REPORT, no cap, a `setRefreshMode` call each), but the first stroke on a card scheduled a full render whose `frameReady` did `base.copy()` + composite + full memcpy + full update = about 3 x 10.5 MB (frame = 1620*2160*3 = 10,497,600 B) of copying and a full-screen waveform. After: 0 full-frame bytes during a stroke; a full render happens only when strokes appear/vanish (so the Undo/Erase buttons update), and then costs one memcpy of the canvas plus replay.
- Erase of two strokes: one update, 332 KB (bounding rect of the erased strokes).

Screens: `docs/wp8-shots/01..06` (stroke, two strokes, undo, flip keeps stroke, erased, next card clean).

## Not measurable on host (needs the device, see checklist section 10)
Real evdev rate and latency, whether the rubber tool code is emitted, pressure range (4096 assumed), what UFAST looks like for 2-8 px strokes, ghosting after pen-up (no settling update is sent; stale UFAST pixels stay until the next refresh of that area), whether the qtfb server honours 120 Hz partial updates, end-to-end pen-to-ink latency.

## Known caveat (not WP8)
Existing scenarios in `scripts/test-ui-emu.sh` click fixed deck rows; the fixture deck now has subdecks (Demo::...), so session B opens `Demo::EdgeCases` and `QtContainer::get_image_size` dereferences a null image handle (`load_image` returns 0 for a missing file) and segfaults. Not caused by WP8; the pen scenario avoids it by being self-contained (`sh scripts/test-ui-emu.sh pen`).
