# Architecture

    Qt6/QPainter UI (ui/) -> C ABI (core/include/rmanki_core.h) -> rmanki-core (Rust cdylib, depends on Anki's rslib)
                                                                    |- collection.anki2 + collection.media/ on the device
                                                                    '- optional sync (AnkiWeb / self-hosted), .apkg/.colpkg import

- The facade exposes plain C functions that take and return UTF-8 JSON strings (the caller frees them with `rmanki_free`). Internally it uses rslib's backend protobuf service (`init_backend`, `run_service_method`), so it never depends on `pub(crate)` items. The ABI is versioned (`rmanki_abi_version()`, currently 5).
- One global open collection behind a lock; calls can block on SQLite, so the UI calls them from worker threads. Progress and abort functions bypass the lock.
- Cards are rendered by rslib, then the UI draws the HTML with litehtml and MicroTeX (see `rendering.md`). Media `src` paths are rewritten to absolute paths in `collection.media/`.
- The UI draws into the qtfb shared-memory framebuffer that AppLoad provides (protocol in `ui/common.h`); pen strokes are painted straight into it (see `pen.md`).

Rules the code follows:

- Sync only runs on an explicit user action (or the optional sync on open/close). A normal sync never uploads a whole collection; a full upload or download needs a separate confirmed call that re-checks the server state.
- Only the auth key, user name and endpoint are stored, never the password, in `sync.json` (0600).
- A backup is written before an import, a full upload and a full download.
- Every `rmanki_*` function runs inside `catch_unwind`; a panic returns `{"error":"..."}`. The release profile uses `panic = "unwind"` for this reason.
- Unverified assumptions are recorded in `open-questions.md` and `device-test-checklist.md`.

Licence notes: rslib is AGPL-3.0-or-later, so the project is AGPL-3.0-or-later; see `../NOTICE`.
