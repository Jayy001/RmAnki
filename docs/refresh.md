# Display refresh and colour (qtfb)

## What the app sent before (the washed-out colour)
`Renderer::refreshMode()` returned `REFRESH_MODE_UFAST` (0) for the STUDY and DONE screens and `REFRESH_MODE_ANIMATE` (2) for every other colour screen; `main.cpp` set that mode and then sent `sendCompleteUpdate()` (full-screen update, `UPDATE_ALL`). So every card, answer reveal and grade used the fastest waveform, which is meant for pen ink, and menus used the A2-style animation waveform. Neither is a full-colour waveform. Pen strokes also use UFAST (PenThread), which is right.

## What the headers say (no guessing)
- Mode numbers: `vendor/rm-appload/src/qtfb/common.h` lines 41-46: UFAST 0, FAST 1, ANIMATE 2, CONTENT 3, UI 4, SLEEP 5 (our `ui/common.h` has 0-4); server accepts 0-4 for `MESSAGE_SET_REFRESH_MODE` (`src/qtfb/fbmanagement.cpp`, "refresh > 4 || refresh < 0" is rejected). Default `DEFAULT_WAVEFORM_MODE = REFRESH_MODE_UI`.
- Meaning: the only mapping in the sources is the xochitl-less shim, `vendor/rm-appload/shim/src/fb-shim.cpp` `translateWaveformMode`: GC16 (0x02) -> CONTENT, GL16 (0x03) -> UI, DU (0x01) -> FAST, A2 (0x04) -> ANIMATE. GC16 is the full 16-level (colour on Gallery 3) waveform; GL16 is the quicker grey one; DU/A2 are 2-level fast ones. UFAST has no mxcfb equivalent in the sources, it is below DU. Which colour each waveform really produces on a Paper Pro is up to xochitl and is NOT in the vendored files.
- Full refresh: `MESSAGE_REQUEST_FULL_REFRESH` (6) makes the server emit `controller->requestFullRefresh()` (`fbmanagement.cpp` ~338); the same signal is raised by a 5-finger touch (`FBController.cpp` ~277). The shim only honours the request when `QTFB_SHIM_RESPECT_FULL_REFRESH_REQUESTS` is set (`shim/README.MD`), but that is for the shim, not for native qtfb clients like this app.
Likely cause of the washed-out colour: UFAST/ANIMATE on full-screen colour content. It cannot be proven without the tablet.

## What the app does now
- Full-frame updates (`Renderer::refreshMode()`): colour on: CONTENT for STUDY, DONE, DECKS, STATS, PREVIEW; UI for lists, forms, settings (quicker); colour off: FAST everywhere. Pen strokes: UFAST while the pen is down, then the screen's mode is restored (unchanged).
- Full colour refresh = set the screen's mode, `sendCompleteUpdate()`, then `requestFullRefresh()`. Triggers: Settings > Refresh screen now; holding the title bar (800 ms, any screen); every N cards (Settings > Full colour refresh, default 10, 0 = off, `refreshEvery` in `ui.json`). E-ink trade-off: a full refresh flashes the panel and takes about a second, but removes ghosting and restores colour saturation; a larger N is quieter, a smaller N is cleaner.
- Colours made stronger for Gallery 3 (muted hues): deck counts New `#1745b8`, Learn `#a00d4a`, Due `#0d7a0d`, progress `#1a2578`; grade buttons are solid fills (`#a3001b`, `#b34700`, `#0d6b0d`, `#14308a`) with white text; progress bar `#3649b8` on `#c3cdf0`.

## Experiment only the tablet can do
Settings > tap the "RmAnki" footer > Refresh test shows 8 saturated patches, a grey ramp, pastel patches and text, and buttons 0 UFAST, 1 FAST, 2 ANIMATE, 3 CONTENT, 4 UI and "CONTENT + request full refresh". Tap each, photograph the screen, compare saturation and time. Questions it answers: is CONTENT clearly more colourful than UI (if not, menus and cards could use UI and flash less)? does the extra full-refresh request flash at all (if not, the server ignores it and N cards of CONTENT is all we get)? is ghosting visible after UFAST strokes?
