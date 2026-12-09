# RmAnki Offline

An offline Anki client for the reMarkable Paper Pro. The scheduler, card rendering, import and sync come from Anki's own Rust library (`rslib`), so a collection is stored and reviewed on the tablet the way desktop Anki does it. Sync with AnkiWeb or a self-hosted server is optional and only runs when you ask for it.

The UI is Qt6 drawing into a qtfb framebuffer, started through AppLoad. It descends from the original [RmAnki](https://github.com/Jayy001/RmAnki) prototype, which wrapped the AnkiWeb site; this version replaces that with a local collection.

<p>
<img src="docs/screenshots/decks.png" width="19%" alt="Deck list">
<img src="docs/screenshots/question.png" width="19%" alt="Card with an image">
<img src="docs/screenshots/pen.png" width="19%" alt="Image occlusion card with pen strokes">
<img src="docs/screenshots/answer-bw.png" width="19%" alt="Answer with grade buttons, black and white mode">
<img src="docs/screenshots/stats.png" width="19%" alt="Statistics and heatmap">
</p>
<p>
<img src="docs/screenshots/typed.png" width="19%" alt="Typed answer comparison">
<img src="docs/screenshots/preview.png" width="19%" alt="Card preview">
<img src="docs/screenshots/settings.png" width="19%" alt="Settings">
</p>

The screenshots come from the host emulator (`make emu`) with invented demo decks (`tests/fixtures/demo.apkg`).

## Features

- Review offline on the device, with Anki's scheduler: new, learning and review queues, answer buttons with interval labels.
- Card templates with HTML and CSS, rendered by litehtml (tables, flex, backgrounds, borders, `@font-face` from the collection's media).
- Images from `collection.media`.
- Math (`\(...\)`, `\[...\]`) rendered natively with MicroTeX, no JavaScript involved.
- Cloze deletions.
- Image occlusion with rectangle masks.
- Subdeck tree with collapse, and studying a deck with or without its children.
- Filtered decks: create from a search, empty, delete.
- Card list with search, card preview, move cards, add cards, and note editing with Undo.
- Undo for the last answer; suspend, bury, flags, leech marking.
- Typed-answer notes with a character diff.
- Pen writing on the card (strokes stay when you flip to the answer; Undo and Erase buttons).
- Statistics: retention, 30-day forecast, streak, per-deck progress, review heatmap.
- FSRS switch (collection-wide) and per-deck options: new cards per day, order, desired retention.
- Sync with AnkiWeb or a self-hosted sync server: collection and media, sync on open and on close as options.
- Import of `.apkg` and `.colpkg`.
- Automatic backups before an import, a full upload or a full download, plus manual backup and restore from Settings; the number kept is configurable.
- Black-and-white mode (Settings > Color display) that uses underline and weight instead of colour.
- Optional swipe gestures to answer (off by default).
- Settings > Simplify cards (on by default): cleans cards for the e-ink screen while they are drawn (repeated question, nested boxes, deck path, tag line, Front/Back labels, pale colours; see docs/rendering.md). Your stored cards are never changed. Saved in `ui.json` as `simplify`.
- Settings > Full colour refresh: one slow full-colour redraw of the whole screen every N cards (default 10, 0 = never; `refreshEvery` in `ui.json`). Settings > Refresh screen now, or holding the title bar on any screen, does it at once. Full refreshes flash the panel; that is the price for clean colour and no ghosting (see docs/refresh.md). Tapping the "RmAnki" footer in Settings opens a hidden Refresh test screen to compare the waveforms.

## What does not work

- Audio does not play. `[sound:...]` shows as a labelled chip.
- Cards that depend on JavaScript (`<script>`, `<canvas>`, `<iframe>`, `on...=` handlers) show their static HTML with a notice.
- Image occlusion shapes other than rectangles (ellipse, polygon, text) show the plain image with that notice.
- Card creation is limited: only an Add cards form for existing note types.
- Existing filtered decks cannot be edited in place (delete and recreate).
- Study without subdecks scans only the first 500 queued cards (see `docs/open-questions.md`).

Not verified on the device: the build is cross-compiled and was started on a Paper Pro through AppLoad, and a large AnkiWeb collection was synced on it, but most of the rest was only exercised in the host emulator and the Rust test suite. In particular untested on hardware: pen latency and pressure feel, the eraser end of the marker, refresh ghosting, battery use, crash recovery during an answer, swipe gestures, FSRS timing, `.colpkg` import of very large files, and sync to a self-hosted server (custom TLS certificates are not supported). The list with pass criteria is `docs/device-test-checklist.md`.

## Requirements

- reMarkable Paper Pro.
- [XOVI](https://github.com/asivery/xovi) and the [AppLoad](https://github.com/asivery/rm-appload) extension, installed by following their READMEs. AppLoad provides the framebuffer (qtfb) that this app draws into: the app's manifest sets `"qtfb": true`, and AppLoad passes the framebuffer id to the app in `QTFB_KEY`. The protocol side is [qtfb](https://github.com/asivery/qtfb).
- A way to ssh in: the tablet is at `root@10.11.99.1` over USB, and the root password is under Settings > Help > About > Copyright and licenses.

Check that XOVI and AppLoad are present:

    ssh root@10.11.99.1 'ls /home/root/xovi/exthome/appload'

The directory exists once AppLoad is installed, and AppLoad shows up in the tablet's sidebar. A reMarkable OS update can disable XOVI; reinstall XOVI and AppLoad before reinstalling this app. The package is built against the SDK for OS 5.6.75; the log of the test device shows it launching on software version 3.29.1.0.

## Install

1. Download `rmanki-appload.tar.gz` and its `.sha256` from the [latest release](https://github.com/Jayy001/RmAnki/releases/latest) and verify it:

        sha256sum -c rmanki-appload.tar.gz.sha256

2. Copy and unpack it on the tablet (about 66 MB unpacked, Qt and ICU are bundled):

        scp rmanki-appload.tar.gz root@10.11.99.1:/tmp/
        ssh root@10.11.99.1 'mkdir -p /home/root/xovi/exthome/appload /home/root/anki-import && tar -C /home/root/xovi/exthome/appload -xzf /tmp/rmanki-appload.tar.gz && chmod +x /home/root/xovi/exthome/appload/rmanki-offline/backend/anki.sh /home/root/xovi/exthome/appload/rmanki-offline/backend/entry && rm /tmp/rmanki-appload.tar.gz'

   From a checkout, `scripts/install-device.sh` does the same (and replaces an older copy of the app folder); `scripts/install-device.sh --dry-run` prints the commands first.

3. Reopen the AppLoad menu, or restart the UI (`systemctl restart xochitl` over ssh). "Anki Offline" appears in the launcher.

### Importing decks

Copy `.apkg` or `.colpkg` files to the import folder:

    scp MyDeck.apkg root@10.11.99.1:/home/root/anki-import/

In the app, tap Import on the empty deck list (or Settings > Import) and pick the file. An `.apkg` is merged with scheduling. A `.colpkg` replaces the whole collection and asks for a second tap.

### AnkiWeb sync

Settings > AnkiWeb account > Sign in. Leave the server field empty for AnkiWeb, or enter the URL of a self-hosted sync server. The on-screen keyboard is used for entry. Only the auth key, user name and endpoint are stored (in `sync.json` in the data folder, mode 0600), never the password.

- On an empty local collection the first sync downloads the whole collection.
- Anything that would replace one side (a full upload, or a full download over existing cards) is never automatic. The app shows a choice and a second confirmation screen ("Upload" replaces the server copy).
- A normal sync with local changes merges. Media syncs after the collection.
- Large collections take minutes. A collection of about 54,000 cards and 11,000 media files was synced on the tablet; budget several minutes for the first download. The sync screen has an Abort button.
- Sync on open and sync on close are options in Settings. Sync on close makes the app wait for the sync before it exits.

### Where data lives

`/home/root/.local/share/rmanki/`:

| path | content |
|---|---|
| `collection.anki2`, `collection.media/` | the collection |
| `backups/` | backups (see below) |
| `sync.json` | auth key, user name, endpoint (0600) |
| `ui.json`, `rmanki_state.json` | UI settings, last sync time, backup count |

### Backups

The core writes a backup before an import, a full upload and a full download. Settings > Backups has Back up now, Restore (pick one from the list, tap Restore twice) and Keep last N. For your own safety copy the folder off the tablet before big changes:

    scp -r root@10.11.99.1:/home/root/.local/share/rmanki ./rmanki-backup

### Updating

Install again (step 2). The app folder is replaced, the data folder is not touched. Close the app first.

### Uninstalling

    ssh root@10.11.99.1 'rm -rf /home/root/xovi/exthome/appload/rmanki-offline'

This leaves your collection. To remove it as well: `rm -rf /home/root/.local/share/rmanki /home/root/anki-import`.

### Troubleshooting

- The app does not appear: check that `/home/root/xovi/exthome/appload/rmanki-offline/external.manifest.json` exists (the tarball unpacks to a folder called `rmanki-offline`), then reopen the AppLoad menu or restart xochitl. If AppLoad itself is missing after an OS update, reinstall XOVI and AppLoad.
- It starts and closes at once: run it by hand to see stderr. AppLoad normally sets `QTFB_KEY`, so this only shows library and loader errors:

        ssh root@10.11.99.1
        cd /home/root/xovi/exthome/appload/rmanki-offline/backend
        LD_LIBRARY_PATH=libs ldd ./entry | grep 'not found'

- Crash at launch with symbol or version errors: the package bundles its own `libsystemd`, `libglib`, `libdbus` and `libstdc++` (from the SDK) in `backend/libs/`, and `anki.sh` puts that folder first in `LD_LIBRARY_PATH`. If the device's versions of these clash with the bundled ones, the loader error names the library; moving that one file out of `backend/libs/` makes the app use the device's copy. This has not been tested for each of the four.
- Logs: XOVI ships a debug launcher, `/home/root/xovi/debug`, which runs xochitl with its console output visible. AppLoad prints lines such as `[AppLoad]: Starting external binary "./backend/anki.sh"` and `Process ... finished with exit code N`. Filter for `anki`/`AppLoad`.
- Check memory while it runs: `grep -E 'VmRSS|VmHWM' /proc/$(pidof entry)/status`.

## Build from source

Needs Linux x86_64 with: `git`, `curl`, `cmake`, `make`, `protoc` (protobuf compiler; CI uses 31.1, the version Anki pins, the build also worked with a system 36.1), `xz`, `python3`, a C/C++ compiler, and `rustup`.

1. Fetch the pinned third-party sources (Anki `rslib` and its translations, litehtml, MicroTeX with the local patch, tinyxml2):

        scripts/fetch-vendor.sh

2. Install the reMarkable Paper Pro SDK 5.6.75 (about 488 MB download, 3.4 GB installed). The official list is <https://developer.remarkable.com/links>:

        curl -fLO https://storage.googleapis.com/remarkable-codex-toolchain/3.26.0.68/ferrari/remarkable-production-image-5.6.75-ferrari-public-x86_64-toolchain.sh
        echo '5fc891f48aeee3191a104bb1f61e0a4ac4e8392ca28328b6a6fbdf8bc00ca13a  remarkable-production-image-5.6.75-ferrari-public-x86_64-toolchain.sh' | sha256sum -c -
        sh remarkable-production-image-5.6.75-ferrari-public-x86_64-toolchain.sh -y -d ~/Tools/remarkable-toolchain

   The build scripts read the SDK location from `RM_SDK` (default `~/Tools/remarkable-toolchain`).

3. Install the Rust version Anki pins (`vendor/anki/rust-toolchain.toml`) with the aarch64 target:

        CH=$(sed -n 's/^channel *= *"\(.*\)"/\1/p' vendor/anki/rust-toolchain.toml)
        rustup toolchain install "$CH" --profile minimal -t aarch64-unknown-linux-gnu
        export RUSTUP_TOOLCHAIN=$CH

4. Build and package:

        scripts/gen-descriptors.sh       # protobuf descriptors for rslib, once
        scripts/build-core-aarch64.sh    # core/target/aarch64-unknown-linux-gnu/release/librmanki_core.so
        scripts/build-ui-aarch64.sh      # build/ui-aarch64/entry
        scripts/package-appload.sh       # dist/rmanki-appload.tar.gz

   `scripts/package-appload.sh` copies every library the binaries need from the SDK sysroot (except glibc) and prints the list.

Host tests and emulator (`scripts/test-core.sh` builds the host core library that `make emu` needs; Qt6 development packages for the host are needed for the emulator, and python3 for the UI test script):

    scripts/gen-descriptors.sh
    scripts/test-core.sh             # cargo tests + a C program that links the .so and reviews a card
    make emu                         # fake qtfb window plus the real UI on a temporary data folder
    sh scripts/test-ui-emu.sh        # headless UI scenarios with assertions (all scenarios take several minutes; pass a scenario name to run one)

See `docs/emulator.md` for the emulator and its script steps, `docs/build-notes.md` for cross-compile notes, `docs/rendering.md` for what the card renderer supports.

CI (`.github/workflows/build.yml`) runs the same steps: the core tests on x86_64, then the aarch64 package, and on a `v*` tag it publishes the tarball and checksum as a GitHub Release.

### Layout

| path | content |
|---|---|
| `core/` | `rmanki-core`: Rust facade over `rslib`, C ABI in `core/include/rmanki_core.h`, tests and examples |
| `ui/` | Qt6 UI: renderer, litehtml view, qtfb client, pen thread, core client |
| `tools/emu`, `tools/fakeqtfb` | host emulator |
| `tools/render-eval` | card render test harness and the MicroTeX patch |
| `packaging/` | AppLoad manifest, launcher script, icon |
| `scripts/` | fetch, build, package, install and test scripts |
| `tests/` | fixtures (invented demo decks) and a C test |
| `docs/` | notes: build, emulator, rendering, pen, power, device checklist |

## Credits

- [RmAnki](https://github.com/Jayy001/RmAnki) by Jayy001: the original prototype this UI, the qtfb client and the pen/touch code come from.
- [asivery](https://github.com/asivery): [XOVI](https://github.com/asivery/xovi), [rm-appload](https://github.com/asivery/rm-appload) and [qtfb](https://github.com/asivery/qtfb).
- [Anki](https://github.com/ankitects/anki) (`rslib`, AGPL-3.0-or-later): scheduler, rendering, import, sync.
- [litehtml](https://github.com/litehtml/litehtml) (BSD-3-Clause), [MicroTeX](https://github.com/NanoMichael/MicroTeX) (MIT) with its bundled Computer Modern, AMS and DSROM fonts, [tinyxml2](https://github.com/leethomason/tinyxml2) (zlib).
- Qt 6 (LGPL), taken from the reMarkable SDK.

Not affiliated with Ankitects, AnkiWeb or reMarkable.

## Licence

AGPL-3.0-or-later for the project as a whole (`LICENSE`). `ui/` keeps its GPL-3.0 licence from the prototype (`ui/LICENSE`); the combination is allowed by section 13 of both licences. Third-party components and their licences are listed in `NOTICE`.
