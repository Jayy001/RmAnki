//! rmanki-core: C ABI facade over Anki's rslib backend protobuf service.
//!
//! All `rmanki_*` functions return a malloc'd (Rust-allocated) UTF-8 JSON string, freed with `rmanki_free`.
//! Errors are `{"error": "..."}`. Panics are caught (release profile uses panic=unwind) and surface the same way.

use anki::backend::{init_backend, Backend};
use anki_proto::{cards::{CardIds, RemoveCardsRequest, SetDeckRequest, SetFlagRequest}, config::Preferences, notes::AddNoteRequest, notetypes::{Notetype, NotetypeNames}, stats::{GraphsRequest, GraphsResponse}, backend::BackendInit, collection::{OpChangesAfterUndo, OpChangesWithCount, OpChangesWithId, Progress, UndoStatus}, cards::Card, deck_config::*, notes::{Note, NoteId, UpdateNotesRequest}, notetypes::NotetypeId, search::{SearchRequest, SearchResponse}, sync::*, card_rendering::*, cards::CardId, decks::*, generic::{Empty, StringList}, import_export::*, scheduler::*};
use prost::Message;
use regex::{Captures, Regex};
use serde_json::{json, Value};
use std::collections::HashMap;
use std::ffi::{c_char, CStr, CString};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::path::PathBuf;
use std::sync::Mutex;

struct Open {
    backend: Backend,
    media: PathBuf,
    dir: PathBuf,
}
static STATE: Mutex<Option<Open>> = Mutex::new(None);
// Clone of the open backend, so sync/progress/abort never wait on STATE (held by long imports).
static BK: Mutex<Option<Backend>> = Mutex::new(None);
// Collection dir, readable without STATE (sync records its time while other calls may hold STATE).
static DIR: Mutex<Option<PathBuf>> = Mutex::new(None);

fn bk() -> Result<Backend, String> {
    BK.lock().unwrap_or_else(|e| e.into_inner()).clone().ok_or_else(|| "collection not open".into())
}

// service ids (odd = backend-level), method ids: from anki's generated backend.rs / _backend_generated.py
const COLLECTION: u32 = 3;
const SYNC: u32 = 1;
const DECKS: u32 = 9;
const SEARCH: u32 = 29;
const STATS: u32 = 43; // 2 Graphs
const CONFIG: u32 = 7; // 9 GetPreferences, 10 SetPreferences
const SCHEDULER: u32 = 13;
const CARD_RENDERING: u32 = 27;
const IMPORT_EXPORT: u32 = 39;
// WP7, odd (backend) ids; method ids verified against the generated backend.rs and by core/tests/wp7.rs
const CARDS: u32 = 5; // 0 GetCard
const DECK_CONFIG: u32 = 11; // 6 GetDeckConfigsForUpdate, 7 UpdateDeckConfigs
const NOTETYPES: u32 = 23; // 16 GetFieldNames
const NOTES: u32 = 25; // 5 UpdateNotes, 6 GetNote
// decks: 8 GetDeck, 16 RemoveDecks, 19 GetOrCreateFilteredDeck, 20 AddOrUpdateFilteredDeck
// scheduler: 15 EmptyFilteredDeck, 16 RebuildFilteredDeck; collection: 7 GetUndoStatus, 8 Undo
// search: 1 SearchCards; card_rendering: 0 StripHtml

#[no_mangle]
pub extern "C" fn rmanki_abi_version() -> u32 {
    6
}

fn call<I: Message, O: Message + Default>(b: &Backend, svc: u32, m: u32, i: &I) -> Result<O, String> {
    match b.run_service_method(svc, m, &i.encode_to_vec()) {
        Ok(out) => O::decode(out.as_slice()).map_err(|e| e.to_string()),
        Err(e) => Err(anki_proto::backend::BackendError::decode(e.as_slice())
            .map(|e| e.message)
            .unwrap_or_else(|_| "backend error".into())),
    }
}

fn with<R>(f: impl FnOnce(&Open) -> Result<R, String>) -> Result<R, String> {
    let g = STATE.lock().unwrap_or_else(|e| e.into_inner());
    f(g.as_ref().ok_or("collection not open")?)
}

fn ffi(f: impl FnOnce() -> Result<Value, String>) -> *mut c_char {
    let v = match catch_unwind(AssertUnwindSafe(f)) {
        Ok(Ok(v)) => v,
        Ok(Err(e)) => json!({ "error": e }),
        Err(p) => {
            let m = p.downcast_ref::<String>().cloned().or_else(|| p.downcast_ref::<&str>().map(|s| s.to_string()));
            json!({ "error": format!("panic: {}", m.unwrap_or_default()) })
        }
    };
    CString::new(v.to_string().replace('\0', "")).unwrap().into_raw()
}

unsafe fn arg(p: *const c_char) -> Result<String, String> {
    if p.is_null() {
        return Err("null argument".into());
    }
    CStr::from_ptr(p).to_str().map(String::from).map_err(|e| e.to_string())
}

/// # Safety
/// `p` must come from an rmanki_* function and not be freed twice.
#[no_mangle]
pub unsafe extern "C" fn rmanki_free(p: *mut c_char) {
    if !p.is_null() {
        drop(CString::from_raw(p));
    }
}

/// Opens (creating if needed) `<col_dir>/collection.anki2` with media in `<col_dir>/collection.media/`.
/// # Safety
/// `col_dir` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_open(col_dir: *const c_char) -> *mut c_char {
    let dir = arg(col_dir);
    ffi(|| {
        let dir = PathBuf::from(dir?);
        std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
        let media = dir.join("collection.media");
        let init = BackendInit { preferred_langs: vec!["en".into()], ..Default::default() };
        let backend = init_backend(&init.encode_to_vec())?;
        let req = anki_proto::collection::OpenCollectionRequest {
            collection_path: dir.join("collection.anki2").to_string_lossy().into(),
            media_folder_path: media.to_string_lossy().into(),
            media_db_path: dir.join("collection.media.db2").to_string_lossy().into(),
        };
        let _: Empty = call(&backend, COLLECTION, 0, &req)?;
        *BK.lock().unwrap_or_else(|e| e.into_inner()) = Some(backend.clone());
        *DIR.lock().unwrap_or_else(|e| e.into_inner()) = Some(dir.clone());
        *STATE.lock().unwrap_or_else(|e| e.into_inner()) = Some(Open { backend, media, dir });
        Ok(json!({ "ok": true }))
    })
}

#[no_mangle]
pub extern "C" fn rmanki_close() -> *mut c_char {
    ffi(|| {
        let o = STATE.lock().unwrap_or_else(|e| e.into_inner()).take().ok_or("collection not open")?;
        BK.lock().unwrap_or_else(|e| e.into_inner()).take();
        let _: Empty = call(&o.backend, COLLECTION, 1, &anki_proto::collection::CloseCollectionRequest::default())?;
        Ok(json!({ "ok": true }))
    })
}

fn node_json(n: &DeckTreeNode, prefix: &str) -> Value {
    let full = if prefix.is_empty() { n.name.clone() } else { format!("{prefix}::{}", n.name) };
    let kids = n.children.iter().map(|c| node_json(c, &full)).collect::<Vec<_>>();
    json!({ "id": n.deck_id, "name": n.name, "full_name": full, "level": n.level, "new": n.new_count, "learn": n.learn_count,
        "review": n.review_count, "total": n.total_in_deck, "total_with_children": n.total_including_children, "filtered": n.filtered,
        "children": kids })
}

fn flat_ids(v: &Value, out: &mut Vec<i64>) {
    for c in v["children"].as_array().into_iter().flatten() {
        out.push(c["id"].as_i64().unwrap_or(0));
        flat_ids(c, out);
    }
}

fn tree(o: &Open) -> Result<Value, String> {
    let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_secs() as i64;
    let t: DeckTreeNode = call(&o.backend, DECKS, 4, &DeckTreeRequest { now })?;
    let mut v = node_json(&t, ""); // root has id 0 and empty name; real decks are in children
    // distinct cards answered today (rated:1 = last day, honouring the scheduler day rollover)
    let r: SearchResponse = call(&o.backend, SEARCH, 1, &SearchRequest { search: "rated:1".into(), order: None })?;
    v["studied_today"] = json!(r.ids.len());
    Ok(v)
}

fn count(o: &Open, q: &str) -> Result<usize, String> {
    Ok(call::<_, SearchResponse>(&o.backend, SEARCH, 1, &SearchRequest { search: q.into(), order: None })?.ids.len())
}

/// Rows of a raw SELECT through the backend's DB proxy (the collection is opened exclusively, so no second connection).
fn sql_rows(o: &Open, sql: &str) -> Result<Vec<Vec<i64>>, String> {
    let req = json!({ "kind": "query", "sql": sql, "args": [], "first_row_only": false });
    let out = o.backend.run_db_command_bytes(req.to_string().as_bytes()).map_err(|_| "db query failed".to_string())?;
    let rows: Vec<Vec<Value>> = serde_json::from_slice(&out).map_err(|e| e.to_string())?;
    Ok(rows.iter().map(|r| r.iter().map(|x| x.as_i64().unwrap_or(0)).collect()).collect())
}

/// Adds cards_total / cards_studied / cards_mature / progress / progress_mature to a node and its children (see header).
/// One grouped query for all decks (was 3 searches per deck: 136 s on the tablet for 4000 decks).
/// Same meaning as the searches: studied = type != new, mature = ivl >= 21, a card in a filtered deck counts for both decks.
/// shortcut: a card whose filtered deck sits inside its own home deck's subtree is counted twice there; rare, fix with a per-card pass.
fn progress(o: &Open, v: &mut Value) -> Result<(), String> {
    let per: HashMap<i64, [usize; 3]> = sql_rows(o, "select d, count(*), sum(type != 0), sum(ivl >= 21) from \
        (select did d, type, ivl from cards union all select odid, type, ivl from cards where odid != 0) group by d")?
        .into_iter().map(|r| (r[0], [r[1] as usize, r[2] as usize, r[3] as usize])).collect();
    let all = sql_rows(o, "select count(*), coalesce(sum(type != 0), 0), coalesce(sum(ivl >= 21), 0) from cards")?;
    let root = all.first().map(|r| [r[0] as usize, r[1] as usize, r[2] as usize]).unwrap_or([0; 3]);
    fn fill(v: &mut Value, per: &HashMap<i64, [usize; 3]>, root: Option<[usize; 3]>) -> [usize; 3] {
        let mut sum = per.get(&v["id"].as_i64().unwrap_or(0)).copied().unwrap_or([0; 3]);
        for c in v["children"].as_array_mut().into_iter().flatten() {
            let k = fill(c, per, None);
            for i in 0..3 { sum[i] += k[i]; }
        }
        let [total, studied, mature] = root.unwrap_or(sum);
        let f = |n: usize| if total == 0 { 0.0 } else { (n as f64 / total as f64 * 10000.0).round() / 10000.0 };
        v["cards_total"] = json!(total);
        v["cards_studied"] = json!(studied);
        v["cards_mature"] = json!(mature);
        v["progress"] = json!(f(studied));
        v["progress_mature"] = json!(f(mature));
        sum
    }
    fill(v, &per, Some(root));
    Ok(())
}

#[no_mangle]
pub extern "C" fn rmanki_deck_tree() -> *mut c_char {
    ffi(|| with(|o| {
        let t0 = std::time::Instant::now();
        let mut v = tree(o)?;
        let t1 = t0.elapsed();
        progress(o, &mut v)?;
        if std::env::var_os("RMANKI_TIMING").is_some() { eprintln!("core tree: backend+json {t1:?}, progress {:?}", t0.elapsed() - t1); }
        Ok(v)
    }))
}

fn buttons(o: &Open, states: &SchedulingStates) -> Result<Vec<String>, String> {
    // strip Unicode bidi isolates that Anki wraps around interpolated numbers
    let v = call::<_, StringList>(&o.backend, SCHEDULER, 24, states)?.vals;
    Ok(v.into_iter().map(|s| s.chars().filter(|c| !('\u{2066}'..='\u{2069}').contains(c)).collect()).collect())
}

/// Rewrites relative media `src` to absolute paths and turns `[sound:x]` into a marker span.
fn fix_media(html: &str, media: &std::path::Path) -> String {
    let src = Regex::new(r#"(?i)(\bsrc\s*=\s*["'])([^"']+)(["'])"#).unwrap();
    let snd = Regex::new(r"\[sound:([^\]]+)\]").unwrap();
    let abs = |f: &str| {
        let f = percent_encoding::percent_decode_str(f).decode_utf8_lossy().into_owned();
        media.join(f).to_string_lossy().into_owned()
    };
    let h = src.replace_all(html, |c: &Captures| {
        let u = &c[2];
        if u.starts_with('/') || u.contains(':') { c[0].to_string() } else { format!("{}{}{}", &c[1], abs(u), &c[3]) }
    });
    snd.replace_all(&h, |c: &Captures| {
        format!(r#"<span class="rmanki-sound" data-src="{}">[sound: {}]</span>"#, abs(&c[1]), &c[1])
    })
    .into_owned()
}

fn nodes_text(n: &[RenderedTemplateNode]) -> String {
    use rendered_template_node::Value::*;
    n.iter().map(|n| match &n.value { Some(Text(t)) => t.clone(), Some(Replacement(r)) => r.current_text.clone(), None => String::new() }).collect()
}

fn get_note(o: &Open, nid: i64) -> Result<Note, String> {
    call(&o.backend, NOTES, 6, &NoteId { nid })
}

/// {leech, flag 0..7, suspended, buried} of a card. leech = its note carries the tag "leech" (rslib tags leeches, and suspends them
/// when the preset's leech action says so).
fn card_state(c: &Card, n: &Note) -> Value {
    json!({ "leech": n.tags.iter().any(|t| t.eq_ignore_ascii_case("leech")), "flag": c.flags & 7,
        "suspended": c.queue == -1, "buried": c.queue == -2 || c.queue == -3 })
}

/// `deck:"name"` search term for a deck's full name, escaped (\\ " * _ are escaped; `:` and spaces are safe inside the quotes).
/// Matches the deck and its children; append `-deck:"name::*"` (with the `*` unescaped) to exclude children.
fn deck_esc(name: &str) -> String {
    name.replace('\\', "\\\\").replace('"', "\\\"").replace('*', "\\*").replace('_', "\\_")
}
fn deck_term(name: &str) -> String {
    format!("deck:\"{}\"", deck_esc(name))
}

fn render_card(o: &Open, id: i64) -> Result<Value, String> {
    let r: RenderCardResponse = call(&o.backend, CARD_RENDERING, 6, &RenderExistingCardRequest { card_id: id, browser: false, partial_render: false })?;
    let c = get_card(o, id)?;
    let n = get_note(o, c.note_id)?;
    let (mut q, mut a) = (nodes_text(&r.question_nodes), nodes_text(&r.answer_nodes));
    // {{type:Field}} / {{type:cloze:Field}} / {{type:nc:Field}} render as [[type:..]]; swap for marker spans and report the expected text.
    let pat = Regex::new(r"\[\[type:(?:(cloze|nc):)?([^\]]+)\]\]").unwrap();
    let mut typed = Value::Null;
    if let Some(m) = pat.captures(&q) {
        let (kind, field) = (m.get(1).map_or("", |k| k.as_str()), m[2].to_string());
        let names: StringList = call(&o.backend, NOTETYPES, 16, &NotetypeId { ntid: n.notetype_id })?;
        if let Some(v) = names.vals.iter().position(|x| *x == field).and_then(|i| n.fields.get(i)) {
            let s: anki_proto::generic::String = if kind == "cloze" {
                call(&o.backend, CARD_RENDERING, 16, &ExtractClozeForTypingRequest { text: v.clone(), ordinal: c.template_idx + 1 })?
            } else {
                call(&o.backend, CARD_RENDERING, 0, &StripHtmlRequest { text: v.clone(), mode: 0 })?
            };
            typed = json!(s.val);
        }
    }
    let mark = |cls: &str, s: &str| pat.replace_all(s, |m: &Captures| format!(r#"<span class="{cls}" data-field="{}"></span>"#, &m[2])).into_owned();
    q = mark("rmanki-type", &q);
    a = mark("rmanki-type-result", &a);
    let mut v = json!({ "card_id": id, "question_html": fix_media(&q, &o.media), "answer_html": fix_media(&a, &o.media), "css": r.css,
        "typed_answer": typed, "tags": n.tags });
    for (k, x) in card_state(&c, &n).as_object().unwrap() {
        v[k] = x.clone();
    }
    Ok(v)
}

/// Next due card of `deck_id`. `include_children` false: only cards whose own deck is `deck_id`.
fn next_card(o: &Open, deck_id: i64, include_children: bool) -> Result<Value, String> {
    let _: anki_proto::collection::OpChanges = call(&o.backend, DECKS, 22, &DeckId { did: deck_id })?;
    // shortcut: without children we scan the first 500 queued cards and count by search (ignores daily limits); raise if a deck's children can hide it
    let q: QueuedCards = call(&o.backend, SCHEDULER, 3, &GetQueuedCardsRequest { fetch_limit: if include_children { 1 } else { 500 }, intraday_learning_only: false })?;
    let (counts, c) = if include_children {
        (json!({ "new": q.new_count, "learn": q.learning_count, "review": q.review_count }), q.cards.first())
    } else {
        let d: Deck = call(&o.backend, DECKS, 8, &DeckId { did: deck_id })?;
        let e = deck_esc(&d.name);
        let own = format!("deck:\"{e}\" -deck:\"{e}::*\" -is:suspended -is:buried");
        let cnt = |extra: &str| -> Result<usize, String> {
            Ok(call::<_, SearchResponse>(&o.backend, SEARCH, 1, &SearchRequest { search: format!("{own} {extra}"), order: None })?.ids.len())
        };
        (json!({ "new": cnt("is:new")?, "learn": cnt("is:learn")?, "review": cnt("is:review is:due")? }),
            q.cards.iter().find(|c| c.card.as_ref().is_some_and(|c| c.deck_id == deck_id)))
    };
    let Some(c) = c else { return Ok(json!({ "done": true, "counts": counts })) };
    let id = c.card.as_ref().ok_or("queued card without card")?.id;
    let mut v = render_card(o, id)?;
    v["buttons"] = json!(buttons(o, c.states.as_ref().ok_or("no states")?)?);
    v["counts"] = counts;
    Ok(v)
}

#[no_mangle]
pub extern "C" fn rmanki_next_card(deck_id: i64) -> *mut c_char {
    ffi(|| with(|o| next_card(o, deck_id, true)))
}

/// Like rmanki_next_card; include_children=0 studies only the deck's own cards (counts by search, daily limits not applied).
#[no_mangle]
pub extern "C" fn rmanki_next_card_ex(deck_id: i64, include_children: i32) -> *mut c_char {
    ffi(|| with(|o| next_card(o, deck_id, include_children != 0)))
}

/// `rating`: 1 again, 2 hard, 3 good, 4 easy.
#[no_mangle]
pub extern "C" fn rmanki_answer(card_id: i64, rating: i32, ms_taken: u32) -> *mut c_char {
    ffi(|| {
        with(|o| {
            let s: SchedulingStates = call(&o.backend, SCHEDULER, 23, &CardId { cid: card_id })?;
            let (r, new) = match rating {
                1 => (card_answer::Rating::Again, s.again),
                2 => (card_answer::Rating::Hard, s.hard),
                3 => (card_answer::Rating::Good, s.good),
                4 => (card_answer::Rating::Easy, s.easy),
                _ => return Err("rating must be 1..4".into()),
            };
            let ans = CardAnswer { card_id, current_state: s.current, new_state: new, rating: r as i32,
                answered_at_millis: std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_millis() as i64,
                milliseconds_taken: ms_taken };
            let _: anki_proto::collection::OpChanges = call(&o.backend, SCHEDULER, 4, &ans)?;
            Ok(json!({ "ok": true }))
        })
    })
}

/// Imports a .apkg (merged, with scheduling) or a .colpkg (REPLACES the whole collection and media).
/// Returns {new,updated,duplicate,found,deck_id,deck_ids} (decks that did not exist before; deck_id is the first,
/// null if none) or {colpkg:true}. Poll rmanki_import_progress from another thread.
/// # Safety
/// `path` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_import(path: *const c_char) -> *mut c_char {
    let path = arg(path);
    ffi(|| {
        let path = path?;
        if path.to_lowercase().ends_with(".colpkg") {
            return import_colpkg(path);
        }
        with(|o| {
            let mut before = vec![];
            flat_ids(&tree(o)?, &mut before);
            let req = ImportAnkiPackageRequest { package_path: path, options: Some(ImportAnkiPackageOptions {
                merge_notetypes: true, with_scheduling: true, with_deck_configs: true, ..Default::default() }) };
            let r: ImportResponse = call(&o.backend, IMPORT_EXPORT, 2, &req)?;
            let l = r.log.unwrap_or_default();
            let mut after = vec![];
            flat_ids(&tree(o)?, &mut after);
            let new: Vec<i64> = after.into_iter().filter(|i| !before.contains(i)).collect();
            Ok(json!({ "new": l.new.len(), "updated": l.updated.len(), "duplicate": l.duplicate.len(), "found": l.found_notes,
                "deck_id": new.first(), "deck_ids": new }))
        })
    })
}

fn import_colpkg(path: String) -> Result<Value, String> {
    import_colpkg_protect(path, None)
}

fn import_colpkg_protect(path: String, protect: Option<String>) -> Result<Value, String> {
    let mut g = STATE.lock().unwrap_or_else(|e| e.into_inner());
    let o = g.as_ref().ok_or("collection not open")?;
    let bdir = o.dir.join("backups");
    backup_inner(o, protect.as_deref()).map_err(|e| format!("backup before import failed, nothing changed: {e}"))?;
    let _: Empty = call(&o.backend, COLLECTION, 1, &anki_proto::collection::CloseCollectionRequest::default())?;
    let req = ImportCollectionPackageRequest {
        col_path: o.dir.join("collection.anki2").to_string_lossy().into(),
        backup_path: path,
        media_folder: o.media.to_string_lossy().into(),
        media_db: o.dir.join("collection.media.db2").to_string_lossy().into(),
    };
    let res: Result<Empty, String> = call(&o.backend, IMPORT_EXPORT, 0, &req);
    // reopen whatever happened, so the app keeps a usable collection
    let reopen = anki_proto::collection::OpenCollectionRequest {
        collection_path: req.col_path.clone(), media_folder_path: req.media_folder.clone(), media_db_path: req.media_db.clone() };
    let re: Result<Empty, String> = call(&o.backend, COLLECTION, 0, &reopen);
    if re.is_err() {
        g.take();
        BK.lock().unwrap_or_else(|e| e.into_inner()).take();
    }
    re?;
    res?;
    prune(&bdir, None); // the protected (restored) file is no longer needed
    Ok(json!({ "colpkg": true, "new": 0, "updated": 0, "duplicate": 0, "found": 0, "deck_id": null, "deck_ids": [] }))
}

fn progress_json() -> Result<Value, String> {
    use anki_proto::collection::progress::Value as P;
    let p: Progress = call(&bk()?, COLLECTION, 4, &Empty {})?;
    Ok(match p.value {
        Some(P::NormalSync(n)) => json!({ "kind": "sync", "stage": n.stage, "added": n.added, "removed": n.removed }),
        Some(P::MediaSync(m)) => json!({ "kind": "media", "checked": m.checked, "added": m.added, "removed": m.removed }),
        Some(P::FullSync(f)) => json!({ "kind": "full", "transferred": f.transferred, "total": f.total }),
        Some(P::Importing(s)) => json!({ "kind": "import", "text": s }),
        _ => json!({ "kind": "none" }),
    })
}

/// Latest progress of whatever long operation runs (sync, media sync, import). Never blocks on a running call.
#[no_mangle]
pub extern "C" fn rmanki_sync_progress() -> *mut c_char {
    ffi(progress_json)
}
#[no_mangle]
pub extern "C" fn rmanki_import_progress() -> *mut c_char {
    ffi(progress_json)
}

/// Asks the running sync (collection, full transfer, media) or login to stop. Returns immediately.
#[no_mangle]
pub extern "C" fn rmanki_sync_abort() -> *mut c_char {
    ffi(|| {
        let b = bk()?;
        let _: Empty = call(&b, SYNC, 7, &Empty {})?;
        let _: Empty = call(&b, SYNC, 1, &Empty {})?;
        let _: Empty = call(&b, COLLECTION, 5, &Empty {})?;
        Ok(json!({ "ok": true }))
    })
}

/// Logs in and returns {hkey, endpoint}. The password is only used for this request and never stored or returned.
/// `endpoint` may be NULL or empty for AnkiWeb, else e.g. "http://host:8080/".
/// # Safety
/// All pointers must be valid NUL-terminated strings (endpoint may be NULL).
#[no_mangle]
pub unsafe extern "C" fn rmanki_sync_login(user: *const c_char, pass: *const c_char, endpoint: *const c_char) -> *mut c_char {
    let (u, p) = (arg(user), arg(pass));
    let e = if endpoint.is_null() { Ok(String::new()) } else { arg(endpoint) };
    ffi(|| {
        let endpoint = Some(e?).filter(|e| !e.trim().is_empty());
        let b = match bk() {
            Ok(b) => b,
            Err(_) => init_backend(&BackendInit { preferred_langs: vec!["en".into()], ..Default::default() }.encode_to_vec())?,
        };
        let a: SyncAuth = call(&b, SYNC, 3, &SyncLoginRequest { username: u?, password: p?, endpoint: endpoint.clone() })?;
        Ok(json!({ "hkey": a.hkey, "endpoint": endpoint }))
    })
}

fn parse_auth(j: Result<String, String>) -> Result<SyncAuth, String> {
    let v: Value = serde_json::from_str(&j?).map_err(|e| e.to_string())?;
    let hkey = v["hkey"].as_str().filter(|h| !h.is_empty()).ok_or("auth_json needs hkey")?.to_string();
    let endpoint = v["endpoint"].as_str().filter(|e| !e.trim().is_empty()).map(String::from);
    Ok(SyncAuth { hkey, endpoint, io_timeout_secs: Some(60) })
}

fn wait_media(b: &Backend) -> Result<Value, String> {
    loop {
        let st: MediaSyncStatusResponse = call(b, SYNC, 2, &Empty {})?; // also surfaces a media sync error
        if !st.active {
            let m = st.progress.unwrap_or_default();
            return Ok(json!({ "checked": m.checked, "added": m.added, "removed": m.removed }));
        }
        std::thread::sleep(std::time::Duration::from_millis(200));
    }
}

fn required_name(r: i32) -> &'static str {
    use sync_collection_response::ChangesRequired as C;
    match C::try_from(r).unwrap_or(C::NoChanges) {
        C::NoChanges => "none", C::NormalSync => "normal", C::FullSync => "full_choice",
        C::FullDownload => "full_download", C::FullUpload => "full_upload",
    }
}

/// Collection sync then media sync ("required" is what is still needed after the sync: "none" once a normal sync succeeded). `auth_json` = {"hkey":..,"endpoint":..}. Blocks: call from a worker thread and poll
/// rmanki_sync_progress. Result {ok,required,server_message,new_endpoint,media{...}}. If the server needs a full
/// upload or a choice (required "full_upload"/"full_choice"), nothing is changed and "ok" is false: call
/// rmanki_sync_full. A full DOWNLOAD is done automatically only when the local collection is empty (rslib's
/// "full_download": local has no cards), so local data is never overwritten implicitly.
/// # Safety
/// `auth_json` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_sync(auth_json: *const c_char) -> *mut c_char {
    let a = arg(auth_json);
    ffi(|| {
        let auth = parse_auth(a)?;
        let b = bk()?;
        let r: SyncCollectionResponse = call(&b, SYNC, 5, &SyncCollectionRequest { auth: Some(auth.clone()), sync_media: true })?;
        let req = required_name(r.required);
        let mut auth = auth;
        if r.new_endpoint.is_some() { auth.endpoint = r.new_endpoint.clone(); } // AnkiWeb redirects to a shard; full transfers need it
        let ep = auth.endpoint.clone();
        let mut out = json!({ "ok": true, "required": req, "server_message": r.server_message, "new_endpoint": r.new_endpoint });
        match req {
            "full_upload" | "full_choice" => out["ok"] = json!(false),
            "full_download" => {
                with(|o| backup_inner(o, None)).map_err(|e| format!("backup before download failed, nothing changed: {e}"))?;
                let _: Empty = call(&b, SYNC, 6, &FullUploadOrDownloadRequest { auth: Some(auth), upload: false, server_usn: Some(r.server_media_usn) })?;
                out["media"] = wait_media(&b)?;
                note_sync(ep.as_deref());
            }
            _ => {
                out["media"] = wait_media(&b)?;
                note_sync(ep.as_deref());
            }
        }
        Ok(out)
    })
}

/// Explicit full sync after rmanki_sync reported full_upload/full_choice/full_download: `upload` 1 replaces the server
/// collection with the local one, 0 replaces the local collection with the server's. Re-checks with the server first and
/// refuses a direction the server state does not allow. Then media sync.
/// # Safety
/// `auth_json` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_sync_full(auth_json: *const c_char, upload: i32) -> *mut c_char {
    let a = arg(auth_json);
    ffi(|| {
        let auth = parse_auth(a)?;
        let b = bk()?;
        let r: SyncCollectionResponse = call(&b, SYNC, 5, &SyncCollectionRequest { auth: Some(auth.clone()), sync_media: false })?;
        let mut auth = auth;
        if r.new_endpoint.is_some() { auth.endpoint = r.new_endpoint.clone(); }
        let ep = auth.endpoint.clone();
        let ok = match (required_name(r.required), upload != 0) {
            ("full_choice", _) | ("full_upload", true) | ("full_download", false) => true,
            _ => false,
        };
        if !ok {
            return Err(format!("full sync direction not allowed (server state: {})", required_name(r.required)));
        }
        with(|o| backup_inner(o, None)).map_err(|e| format!("backup before full sync failed, nothing changed: {e}"))?;
        let _: Empty = call(&b, SYNC, 6, &FullUploadOrDownloadRequest { auth: Some(auth), upload: upload != 0, server_usn: Some(r.server_media_usn) })?;
        let media = wait_media(&b)?;
        note_sync(ep.as_deref());
        Ok(json!({ "ok": true, "media": media }))
    })
}

// ---------------------------------------------------------------- WP7

fn deck_config_info(o: &Open, deck_id: i64) -> Result<(DeckConfigsForUpdate, DeckConfig), String> {
    let r: DeckConfigsForUpdate = call(&o.backend, DECK_CONFIG, 6, &DeckId { did: deck_id })?;
    let cid = r.current_deck.as_ref().map(|d| d.config_id).unwrap_or(0);
    let cfg = r.all_config.iter().filter_map(|c| c.config.as_ref()).find(|c| c.id == cid).cloned().ok_or("deck preset not found")?;
    Ok((r, cfg))
}

/// {fsrs, desired_retention, preset_id, preset_name}. `fsrs` is a collection-wide switch in rslib; retention belongs to the deck's preset.
#[no_mangle]
pub extern "C" fn rmanki_sched_get(deck_id: i64) -> *mut c_char {
    ffi(|| with(|o| {
        let (r, c) = deck_config_info(o, deck_id)?;
        Ok(json!({ "fsrs": r.fsrs, "desired_retention": c.config.map(|c| c.desired_retention).unwrap_or(0.9), "preset_id": c.id, "preset_name": c.name }))
    }))
}

/// fsrs: 1 FSRS, 0 SM-2. desired_retention 0.7..=0.99 (<=0 keeps the current value). Applies to the deck's preset (shared by every deck using it).
/// Existing cards are not rescheduled; FSRS memory state is built on the next review of each card.
#[no_mangle]
pub extern "C" fn rmanki_sched_set(deck_id: i64, fsrs: i32, desired_retention: f64) -> *mut c_char {
    ffi(|| with(|o| {
        if desired_retention > 0.0 && !(0.7..=0.99).contains(&desired_retention) {
            return Err("desired_retention must be between 0.7 and 0.99".into());
        }
        let (r, mut c) = deck_config_info(o, deck_id)?;
        if desired_retention > 0.0 {
            c.config.as_mut().ok_or("preset without config")?.desired_retention = desired_retention as f32;
        }
        let req = UpdateDeckConfigsRequest { target_deck_id: deck_id, configs: vec![c], removed_config_ids: vec![], mode: UpdateDeckConfigsMode::Normal as i32,
            card_state_customizer: r.card_state_customizer, limits: r.current_deck.and_then(|d| d.limits),
            new_cards_ignore_review_limit: r.new_cards_ignore_review_limit, fsrs: fsrs != 0, apply_all_parent_limits: r.apply_all_parent_limits,
            fsrs_reschedule: false, fsrs_health_check: false };
        let _: anki_proto::collection::OpChanges = call(&o.backend, DECK_CONFIG, 7, &req)?;
        let (r, c) = deck_config_info(o, deck_id)?;
        Ok(json!({ "ok": true, "fsrs": r.fsrs, "desired_retention": c.config.map(|c| c.desired_retention) }))
    }))
}

/// Creates and builds a filtered deck. order: 0 oldest reviewed, 1 random, 2 intervals asc, 3 intervals desc, 4 lapses, 5 added,
/// 6 due, 7 reverse added, 8/9 retrievability asc/desc, 10 relative overdueness. Returns {deck_id, count}.
/// # Safety
/// `name` and `search` must be valid NUL-terminated strings.
#[no_mangle]
pub unsafe extern "C" fn rmanki_filtered_create(name: *const c_char, search: *const c_char, limit: u32, order: i32) -> *mut c_char {
    let (n, q) = (arg(name), arg(search));
    ffi(|| with(|o| {
        let mut d: FilteredDeckForUpdate = call(&o.backend, DECKS, 19, &DeckId { did: 0 })?;
        d.name = n?;
        let cfg = d.config.get_or_insert_with(Default::default);
        cfg.search_terms = vec![anki_proto::decks::deck::filtered::SearchTerm { search: q?, limit, order }];
        let r: OpChangesWithId = call(&o.backend, DECKS, 20, &d)?;
        let ids: SearchResponse = call(&o.backend, SEARCH, 1, &SearchRequest { search: format!("did:{}", r.id), order: None })?;
        Ok(json!({ "deck_id": r.id, "count": ids.ids.len() }))
    }))
}

/// Re-runs the search and pulls matching cards in. {ok, count}.
#[no_mangle]
pub extern "C" fn rmanki_filtered_rebuild(deck_id: i64) -> *mut c_char {
    ffi(|| with(|o| {
        let r: OpChangesWithCount = call(&o.backend, SCHEDULER, 16, &DeckId { did: deck_id })?;
        Ok(json!({ "ok": true, "count": r.count }))
    }))
}

/// Returns every card to its home deck, keeps the filtered deck. {ok}.
#[no_mangle]
pub extern "C" fn rmanki_filtered_empty(deck_id: i64) -> *mut c_char {
    ffi(|| with(|o| {
        let _: anki_proto::collection::OpChanges = call(&o.backend, SCHEDULER, 15, &DeckId { did: deck_id })?;
        Ok(json!({ "ok": true }))
    }))
}

/// Deletes a filtered deck (its cards go home). Refuses normal decks so cards are never deleted. {ok}.
#[no_mangle]
pub extern "C" fn rmanki_filtered_delete(deck_id: i64) -> *mut c_char {
    ffi(|| with(|o| {
        let d: Deck = call(&o.backend, DECKS, 8, &DeckId { did: deck_id })?;
        if !matches!(d.kind, Some(anki_proto::decks::deck::Kind::Filtered(_))) {
            return Err("not a filtered deck".into());
        }
        let _: OpChangesWithCount = call(&o.backend, DECKS, 16, &DeckIds { dids: vec![deck_id] })?;
        Ok(json!({ "ok": true }))
    }))
}

fn sorted_ids(o: &Open, q: &str) -> Result<Vec<i64>, String> {
    let mut ids = call::<_, SearchResponse>(&o.backend, SEARCH, 1, &SearchRequest { search: q.into(), order: None })?.ids;
    ids.sort();
    Ok(ids)
}

fn get_card(o: &Open, id: i64) -> Result<Card, String> {
    call(&o.backend, CARDS, 0, &anki_proto::cards::CardId { cid: id })
}

fn preview(o: &Open, id: i64) -> Result<Value, String> {
    let c = get_card(o, id)?;
    let mut v = render_card(o, id)?;
    v["deck_id"] = json!(c.deck_id);
    v["note_id"] = json!(c.note_id);
    Ok(v)
}

/// Renders question and answer of any card without answering or touching scheduling.
/// {card_id,deck_id,note_id,question_html,answer_html,css}.
#[no_mangle]
pub extern "C" fn rmanki_card_preview(card_id: i64) -> *mut c_char {
    ffi(|| with(|o| preview(o, card_id)))
}

/// Preview the card `delta` (e.g. 1 next, -1 previous) away from `card_id` in the (id-sorted) results of `search`
/// (e.g. `deck:"A::B"`). card_id 0 starts at the first (delta>=0) or last card. Clamps at the ends.
/// Preview JSON plus {index (0-based), total}.
/// # Safety
/// `search` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_card_preview_step(search: *const c_char, card_id: i64, delta: i32) -> *mut c_char {
    let q = arg(search);
    ffi(|| with(|o| {
        let ids = sorted_ids(o, &q?)?;
        if ids.is_empty() {
            return Err("no cards".into());
        }
        let last = ids.len() as i64 - 1;
        let i = match ids.iter().position(|&i| i == card_id) {
            Some(p) => (p as i64 + delta as i64).clamp(0, last),
            None if delta >= 0 => 0,
            None => last,
        };
        let mut v = preview(o, ids[i as usize])?;
        v["index"] = json!(i);
        v["total"] = json!(ids.len());
        Ok(v)
    }))
}

/// Fields of the note behind a card: {card_id,note_id,notetype_id,tags[],fields:[{name,value}]} (raw field HTML).
#[no_mangle]
pub extern "C" fn rmanki_note_get(card_id: i64) -> *mut c_char {
    ffi(|| with(|o| {
        let c = get_card(o, card_id)?;
        let n: Note = call(&o.backend, NOTES, 6, &NoteId { nid: c.note_id })?;
        let names: StringList = call(&o.backend, NOTETYPES, 16, &NotetypeId { ntid: n.notetype_id })?;
        let fields: Vec<Value> = names.vals.iter().zip(&n.fields).map(|(k, v)| json!({ "name": k, "value": v })).collect();
        let nt: Notetype = call(&o.backend, NOTETYPES, 6, &NotetypeId { ntid: n.notetype_id })?;
        Ok(json!({ "card_id": card_id, "note_id": n.id, "notetype_id": n.notetype_id, "notetype_name": nt.name,
            "css": nt.config.map(|c| c.css).unwrap_or_default(), "tags": n.tags, "fields": fields }))
    }))
}

/// Replaces all fields of the card's note. `fields_json` is a JSON array of strings, one per field in notetype order.
/// Undoable with rmanki_undo. {ok}.
/// # Safety
/// `fields_json` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_note_update(card_id: i64, fields_json: *const c_char) -> *mut c_char {
    let f = arg(fields_json);
    ffi(|| with(|o| {
        let new: Vec<String> = serde_json::from_str(&f?).map_err(|e| format!("fields_json must be an array of strings: {e}"))?;
        let c = get_card(o, card_id)?;
        let mut n: Note = call(&o.backend, NOTES, 6, &NoteId { nid: c.note_id })?;
        if new.len() != n.fields.len() {
            return Err(format!("expected {} fields, got {}", n.fields.len(), new.len()));
        }
        n.fields = new;
        let _: anki_proto::collection::OpChanges = call(&o.backend, NOTES, 5, &UpdateNotesRequest { notes: vec![n], skip_undo_entry: false })?;
        Ok(json!({ "ok": true }))
    }))
}

/// Undoes the last undoable operation (a note edit, but also an answer or filtered-deck change if that came last). {ok, undone:"<name>"}.
#[no_mangle]
pub extern "C" fn rmanki_undo() -> *mut c_char {
    ffi(|| with(|o| {
        let st: UndoStatus = call(&o.backend, COLLECTION, 7, &Empty {})?;
        if st.undo.is_empty() {
            return Err("nothing to undo".into());
        }
        let _: OpChangesAfterUndo = call(&o.backend, COLLECTION, 8, &Empty {})?;
        Ok(json!({ "ok": true, "undone": st.undo }))
    }))
}

/// Cards matching an Anki search string (id order): {total, cards:[{card_id,deck_id,text}]}, `text` = question as one plain line
/// (max 80 chars). limit <=0 means 50, capped at 500.
/// # Safety
/// `query` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_search(query: *const c_char, limit: i32) -> *mut c_char {
    let q = arg(query);
    ffi(|| with(|o| {
        let ids = sorted_ids(o, &q?)?;
        let lim = if limit <= 0 { 50 } else { limit.min(500) } as usize;
        let mut cards = vec![];
        for &id in ids.iter().take(lim) {
            let c = get_card(o, id)?;
            let r: RenderCardResponse = call(&o.backend, CARD_RENDERING, 6, &RenderExistingCardRequest { card_id: id, browser: true, partial_render: false })?;
            let t: anki_proto::generic::String = call(&o.backend, CARD_RENDERING, 0, &StripHtmlRequest { text: nodes_text(&r.question_nodes), mode: 0 })?;
            let line = t.val.split_whitespace().collect::<Vec<_>>().join(" ");
            let n = get_note(o, c.note_id)?;
            let mut row = json!({ "card_id": id, "deck_id": c.deck_id, "text": line.chars().take(80).collect::<String>() });
            for (k, x) in card_state(&c, &n).as_object().unwrap() {
                row[k] = x.clone();
            }
            cards.push(row);
        }
        Ok(json!({ "total": ids.len(), "cards": cards }))
    }))
}

// ---------------------------------------------------------------- ABI 5: deck management, stats, card actions, typed answers, options, sync status, backups

fn ids_arg(j: Result<String, String>) -> Result<Vec<i64>, String> {
    let v: Vec<i64> = serde_json::from_str(&j?).map_err(|e| format!("ids_json must be an array of integers: {e}"))?;
    if v.is_empty() { Err("ids_json is empty".into()) } else { Ok(v) }
}

fn now_secs() -> i64 {
    std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_secs() as i64
}

fn open_req(o: &Open) -> anki_proto::collection::OpenCollectionRequest {
    anki_proto::collection::OpenCollectionRequest {
        collection_path: o.dir.join("collection.anki2").to_string_lossy().into(),
        media_folder_path: o.media.to_string_lossy().into(),
        media_db_path: o.dir.join("collection.media.db2").to_string_lossy().into(),
    }
}

// Small facade state (last sync time, sync endpoint, backup keep-N) in <col_dir>/rmanki_state.json. No secrets.
fn state_path() -> Result<PathBuf, String> {
    Ok(DIR.lock().unwrap_or_else(|e| e.into_inner()).clone().ok_or("collection not open")?.join("rmanki_state.json"))
}
fn state_read() -> Value {
    state_path().ok().and_then(|p| std::fs::read_to_string(p).ok()).and_then(|s| serde_json::from_str(&s).ok()).unwrap_or(json!({}))
}
fn state_set(kv: &[(&str, Value)]) -> Result<(), String> {
    let mut v = state_read();
    for (k, x) in kv {
        v[*k] = x.clone();
    }
    std::fs::write(state_path()?, v.to_string()).map_err(|e| e.to_string())
}
/// Records a successful sync (best effort: a failed write must not turn a finished sync into an error).
fn note_sync(endpoint: Option<&str>) {
    let _ = state_set(&[("last_sync", json!(now_secs())), ("endpoint", json!(endpoint))]);
}

// ---- 1. deck management

/// Creates a normal deck ("A::B" creates the parent too). {deck_id,name}.
/// # Safety
/// `name` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_deck_create(name: *const c_char) -> *mut c_char {
    let n = arg(name);
    ffi(|| with(|o| {
        let n = n?.trim().to_string();
        if n.is_empty() {
            return Err("deck name is empty".into());
        }
        let mut d: Deck = call(&o.backend, DECKS, 0, &Empty {})?;
        d.name = n.clone();
        let r: OpChangesWithId = call(&o.backend, DECKS, 1, &d)?;
        Ok(json!({ "deck_id": r.id, "name": n }))
    }))
}

/// Renames (or moves, with "A::B") any deck. {ok}.
/// # Safety
/// `name` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_deck_rename(deck_id: i64, name: *const c_char) -> *mut c_char {
    let n = arg(name);
    ffi(|| with(|o| {
        let n = n?.trim().to_string();
        if n.is_empty() {
            return Err("deck name is empty".into());
        }
        let _: anki_proto::collection::OpChanges = call(&o.backend, DECKS, 18, &RenameDeckRequest { deck_id, new_name: n })?;
        Ok(json!({ "ok": true }))
    }))
}

/// Deletes a NORMAL deck, its subdecks and all their cards. {ok,cards_removed}. Filtered decks are refused (use rmanki_filtered_delete). Undoable.
#[no_mangle]
pub extern "C" fn rmanki_deck_delete(deck_id: i64) -> *mut c_char {
    ffi(|| with(|o| {
        let d: Deck = call(&o.backend, DECKS, 8, &DeckId { did: deck_id })?;
        if !matches!(d.kind, Some(anki_proto::decks::deck::Kind::Normal(_))) {
            return Err("not a normal deck".into());
        }
        let r: OpChangesWithCount = call(&o.backend, DECKS, 16, &DeckIds { dids: vec![deck_id] })?;
        Ok(json!({ "ok": true, "cards_removed": r.count }))
    }))
}

/// Deletes cards (and notes left without cards). ids_json = [card ids]. {ok,cards_removed}. Undoable.
/// # Safety
/// `ids_json` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_cards_delete(ids_json: *const c_char) -> *mut c_char {
    let i = arg(ids_json);
    ffi(|| with(|o| {
        let r: OpChangesWithCount = call(&o.backend, CARDS, 2, &RemoveCardsRequest { card_ids: ids_arg(i)? })?;
        Ok(json!({ "ok": true, "cards_removed": r.count }))
    }))
}

/// Moves cards to a deck (a filtered target is refused by rslib). {ok,moved}.
/// # Safety
/// `ids_json` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_cards_move(ids_json: *const c_char, deck_id: i64) -> *mut c_char {
    let i = arg(ids_json);
    ffi(|| with(|o| {
        let r: OpChangesWithCount = call(&o.backend, CARDS, 3, &SetDeckRequest { card_ids: ids_arg(i)?, deck_id })?;
        Ok(json!({ "ok": true, "moved": r.count }))
    }))
}

fn notetype_json(o: &Open, id: i64) -> Result<Value, String> {
    let nt: Notetype = call(&o.backend, NOTETYPES, 6, &NotetypeId { ntid: id })?;
    Ok(json!({ "id": id, "name": nt.name, "fields": nt.fields.iter().map(|f| f.name.clone()).collect::<Vec<_>>(),
        "templates": nt.templates.len(), "css": nt.config.map(|c| c.css).unwrap_or_default() }))
}

/// {notetypes:[{id,name,fields:[names],templates,css}]}.
#[no_mangle]
pub extern "C" fn rmanki_notetypes() -> *mut c_char {
    ffi(|| with(|o| {
        let names: NotetypeNames = call(&o.backend, NOTETYPES, 8, &Empty {})?;
        let list = names.entries.iter().map(|e| notetype_json(o, e.id)).collect::<Result<Vec<_>, _>>()?;
        Ok(json!({ "notetypes": list }))
    }))
}

/// Adds a note of notetype `notetype_name` to `deck_id`. fields_json = array of strings, one per field of the notetype.
/// {note_id,card_ids[]}. Undoable.
/// # Safety
/// Both strings must be valid NUL-terminated strings.
#[no_mangle]
pub unsafe extern "C" fn rmanki_note_add(deck_id: i64, notetype_name: *const c_char, fields_json: *const c_char) -> *mut c_char {
    let (n, f) = (arg(notetype_name), arg(fields_json));
    ffi(|| with(|o| {
        let fields: Vec<String> = serde_json::from_str(&f?).map_err(|e| format!("fields_json must be an array of strings: {e}"))?;
        let n = n?;
        let all: NotetypeNames = call(&o.backend, NOTETYPES, 8, &Empty {})?;
        let id = all.entries.iter().find(|e| e.name == n).ok_or(format!("unknown notetype: {n}"))?.id;
        let mut note: Note = call(&o.backend, NOTES, 0, &NotetypeId { ntid: id })?;
        if fields.len() != note.fields.len() {
            return Err(format!("expected {} fields, got {}", note.fields.len(), fields.len()));
        }
        note.fields = fields;
        let r: anki_proto::notes::AddNoteResponse = call(&o.backend, NOTES, 1, &AddNoteRequest { note: Some(note), deck_id })?;
        let cards: CardIds = call(&o.backend, NOTES, 12, &NoteId { nid: r.note_id })?;
        Ok(json!({ "note_id": r.note_id, "card_ids": cards.cids }))
    }))
}

/// Search term for a deck by its full name, escaped for rslib's search syntax: {"search":"deck:\"A::B\"", "own_only":"deck:\"A::B\" -deck:\"A::B::*\""}.
/// Rule: inside the quotes `\`, `"`, `*` and `_` are backslash-escaped (otherwise `*` and `_` are wildcards); `:` and spaces are literal.
/// `search` matches the deck and its subdecks, `own_only` only the deck itself.
/// # Safety
/// `name` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_deck_search_name(name: *const c_char) -> *mut c_char {
    let n = arg(name);
    ffi(|| {
        let e = deck_esc(&n?);
        Ok(json!({ "search": format!("deck:\"{e}\""), "own_only": format!("deck:\"{e}\" -deck:\"{e}::*\"") }))
    })
}

// ---- 2. stats

fn day_label(next_day_at: i64, offset: i32) -> String {
    use chrono::{Duration, Local, TimeZone};
    // the scheduler day that ends at next_day_at started 24h earlier; label it with that start's local date
    Local.timestamp_opt(next_day_at - 86400, 0).single().map(|d| (d + Duration::days(offset as i64)).format("%Y-%m-%d").to_string()).unwrap_or_default()
}

fn retention_json(t: &anki_proto::stats::graphs_response::true_retention_stats::TrueRetention) -> Value {
    let pct = |p: u32, f: u32| if p + f == 0 { Value::Null } else { json!((p as f64 / (p + f) as f64 * 1000.0).round() / 10.0) };
    json!({ "passed": t.young_passed + t.mature_passed, "failed": t.young_failed + t.mature_failed,
        "pct": pct(t.young_passed + t.mature_passed, t.young_failed + t.mature_failed),
        "young_pct": pct(t.young_passed, t.young_failed), "mature_pct": pct(t.mature_passed, t.mature_failed) })
}

/// deck_id 0 = whole collection. See the header for the JSON.
#[no_mangle]
pub extern "C" fn rmanki_stats(deck_id: i64, days: i32) -> *mut c_char {
    ffi(|| with(|o| {
        let search = if deck_id == 0 { String::new() } else {
            let d: Deck = call(&o.backend, DECKS, 8, &DeckId { did: deck_id })?;
            deck_term(&d.name)
        };
        let g: GraphsResponse = call(&o.backend, STATS, 2, &GraphsRequest { search, days: 0 })?;
        let t: SchedTimingTodayResponse = call(&o.backend, SCHEDULER, 5, &Empty {})?;
        let days = if days <= 0 { 365 } else { days.min(3650) };

        let per_day = |r: &anki_proto::stats::graphs_response::review_counts_and_times::Reviews| r.learn + r.relearn + r.young + r.mature + r.filtered;
        let counts: std::collections::BTreeMap<i32, u32> = g.reviews.as_ref().map(|r| r.count.iter().map(|(k, v)| (*k, per_day(v))).collect()).unwrap_or_default();
        let secs: std::collections::BTreeMap<i32, u32> = g.reviews.as_ref().map(|r| r.time.iter().map(|(k, v)| (*k, per_day(v))).collect()).unwrap_or_default();
        let reviews: Vec<Value> = (-(days - 1)..=0).map(|off| json!({ "offset": off, "date": day_label(t.next_day_at, off),
            "count": counts.get(&off).copied().unwrap_or(0), "time_secs": secs.get(&off).copied().unwrap_or(0) })).collect();

        // streak: consecutive days with at least one review; today still open does not break the current streak
        let has = |off: i32| counts.get(&off).is_some_and(|c| *c > 0);
        let mut cur = 0;
        let mut off = if has(0) { 0 } else { -1 };
        while has(off) { cur += 1; off -= 1; }
        let (mut longest, mut run, mut prev) = (0, 0, None::<i32>);
        for (&k, &c) in &counts {
            if c == 0 || k > 0 { continue; }
            run = if prev == Some(k - 1) { run + 1 } else { 1 };
            prev = Some(k);
            longest = longest.max(run);
        }

        let fut = g.future_due.unwrap_or_default().future_due;
        let forecast: Vec<u32> = (0..30).map(|d| fut.get(&d).copied().unwrap_or(0)).collect();
        let overdue: u32 = fut.iter().filter(|(k, _)| **k < 0).map(|(_, v)| *v).sum();

        let tr = g.true_retention.unwrap_or_default();
        let all = |x: Option<anki_proto::stats::graphs_response::true_retention_stats::TrueRetention>| retention_json(&x.unwrap_or_default());
        let (name, chosen) = match days { ..=1 => ("today", tr.today.clone()), 2..=7 => ("week", tr.week.clone()), 8..=31 => ("month", tr.month.clone()),
            32..=365 => ("year", tr.year.clone()), _ => ("all_time", tr.all_time.clone()) };
        let c = g.card_counts.and_then(|c| c.excluding_inactive).unwrap_or_default();
        Ok(json!({
            "deck_id": deck_id, "days": days,
            "reviews": reviews,
            "forecast": forecast, "overdue": overdue,
            "streak": { "current": cur, "longest": longest },
            "retention": { "window": name, "stats": all(chosen) },
            "retention_all": { "today": all(tr.today), "yesterday": all(tr.yesterday), "week": all(tr.week), "month": all(tr.month), "year": all(tr.year), "all_time": all(tr.all_time) },
            "cards": { "new": c.new_cards, "learning": c.learn + c.relearn, "young": c.young, "mature": c.mature, "suspended": c.suspended,
                "buried": c.buried, "total": c.new_cards + c.learn + c.relearn + c.young + c.mature + c.suspended + c.buried },
        }))
    }))
}

// ---- 3. undo

/// {can_undo, name} for the next rmanki_undo (name is rslib's label, e.g. "Answer Card", "Update Note"; "" when nothing to undo).
#[no_mangle]
pub extern "C" fn rmanki_undo_status() -> *mut c_char {
    ffi(|| with(|o| {
        let st: UndoStatus = call(&o.backend, COLLECTION, 7, &Empty {})?;
        Ok(json!({ "can_undo": !st.undo.is_empty(), "name": st.undo }))
    }))
}

// ---- 4. card actions

/// suspend=1 suspends, 0 unsuspends (also unburies) the cards. {ok}. Undoable.
/// # Safety
/// `ids_json` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_card_suspend(ids_json: *const c_char, suspend: i32) -> *mut c_char {
    let i = arg(ids_json);
    ffi(|| with(|o| {
        let ids = ids_arg(i)?;
        if suspend != 0 {
            let _: OpChangesWithCount = call(&o.backend, SCHEDULER, 14, &BuryOrSuspendCardsRequest { card_ids: ids, note_ids: vec![],
                mode: bury_or_suspend_cards_request::Mode::Suspend as i32 })?;
        } else {
            let _: anki_proto::collection::OpChanges = call(&o.backend, SCHEDULER, 12, &CardIds { cids: ids })?;
        }
        Ok(json!({ "ok": true }))
    }))
}

/// Buries the cards until the next day. {ok}. Undoable; unbury with rmanki_card_suspend(ids, 0).
/// # Safety
/// `ids_json` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_card_bury(ids_json: *const c_char) -> *mut c_char {
    let i = arg(ids_json);
    ffi(|| with(|o| {
        let _: OpChangesWithCount = call(&o.backend, SCHEDULER, 14, &BuryOrSuspendCardsRequest { card_ids: ids_arg(i)?, note_ids: vec![],
            mode: bury_or_suspend_cards_request::Mode::BuryUser as i32 })?;
        Ok(json!({ "ok": true }))
    }))
}

/// flag 0 (none) .. 7. {ok}. Undoable.
/// # Safety
/// `ids_json` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_card_flag(ids_json: *const c_char, flag: i32) -> *mut c_char {
    let i = arg(ids_json);
    ffi(|| with(|o| {
        if !(0..=7).contains(&flag) {
            return Err("flag must be 0..7".into());
        }
        let _: OpChangesWithCount = call(&o.backend, CARDS, 4, &SetFlagRequest { card_ids: ids_arg(i)?, flag: flag as u32 })?;
        Ok(json!({ "ok": true }))
    }))
}

// ---- 5. typed answers

fn compare(o: &Open, expected: String, provided: String, combining: bool) -> Result<Value, String> {
    let r: anki_proto::generic::String = call(&o.backend, CARD_RENDERING, 15, &CompareAnswerRequest { expected, provided, combining, ignore_case: false })?;
    Ok(json!({ "html": r.val, "correct": !r.val.contains("typeBad") && !r.val.contains("typeMissed") }))
}

/// Diff HTML (Anki's typeGood/typeBad/typeMissed spans) of what was typed against `expected` (next_card's typed_answer). {html,correct}.
/// # Safety
/// Both strings must be valid NUL-terminated strings.
#[no_mangle]
pub unsafe extern "C" fn rmanki_compare_answer(expected: *const c_char, provided: *const c_char) -> *mut c_char {
    let (e, p) = (arg(expected), arg(provided));
    ffi(|| with(|o| compare(o, e?, p?, true)))
}

/// Cloze variant: `text` is the raw cloze field, `ordinal` the cloze number (card ord + 1); the expected text is the hidden part of that cloze. {html,correct,expected}.
/// # Safety
/// Both strings must be valid NUL-terminated strings.
#[no_mangle]
pub unsafe extern "C" fn rmanki_compare_answer_cloze(text: *const c_char, ordinal: u32, provided: *const c_char) -> *mut c_char {
    let (t, p) = (arg(text), arg(provided));
    ffi(|| with(|o| {
        let e: anki_proto::generic::String = call(&o.backend, CARD_RENDERING, 16, &ExtractClozeForTypingRequest { text: t?, ordinal })?;
        let mut v = compare(o, e.val.clone(), p?, true)?;
        v["expected"] = json!(e.val);
        Ok(v)
    }))
}

// ---- 6. study options

fn presets_json(r: &DeckConfigsForUpdate) -> Vec<Value> {
    r.all_config.iter().filter_map(|c| c.config.as_ref().map(|k| json!({ "id": k.id, "name": k.name, "use_count": c.use_count }))).collect()
}

fn options_json(o: &Open, deck_id: i64) -> Result<Value, String> {
    let (r, c) = deck_config_info(o, deck_id)?;
    let k = c.config.clone().unwrap_or_default();
    let p: Preferences = call(&o.backend, CONFIG, 9, &Empty {})?;
    let uses = r.all_config.iter().find(|x| x.config.as_ref().is_some_and(|y| y.id == c.id)).map_or(0, |x| x.use_count);
    Ok(json!({ "deck_id": deck_id, "preset_id": c.id, "preset_name": c.name, "preset_use_count": uses, "presets": presets_json(&r),
        "new_per_day": k.new_per_day, "reviews_per_day": k.reviews_per_day, "new_order": k.new_card_insert_order,
        "learn_ahead_minutes": p.scheduling.map_or(0, |s| s.learn_ahead_secs / 60) }))
}

/// See header. {deck_id,preset_id,preset_name,preset_use_count,presets[],new_per_day,reviews_per_day,new_order,learn_ahead_minutes}.
#[no_mangle]
pub extern "C" fn rmanki_deck_options_get(deck_id: i64) -> *mut c_char {
    ffi(|| with(|o| options_json(o, deck_id)))
}

/// options_json: any of {new_per_day,reviews_per_day (0..9999), new_order (0 sequential, 1 random), learn_ahead_minutes (0..1440, collection-wide),
/// this_deck_only (bool)}. Without this_deck_only the deck's preset is edited in place (every deck using it changes). With it, if the preset is
/// shared (use_count > 1) it is cloned as "<preset> - <deck full name>", the clone is edited and assigned to this deck only; if the deck is the only
/// user the preset is edited in place. Returns options_get's JSON + {ok,cloned}.
/// # Safety
/// `options_json` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_deck_options_set(deck_id: i64, options_json_: *const c_char) -> *mut c_char {
    let j = arg(options_json_);
    ffi(|| with(|o| {
        let v: Value = serde_json::from_str(&j?).map_err(|e| e.to_string())?;
        let num = |k: &str, max: u64| -> Result<Option<u32>, String> {
            match v.get(k) {
                None | Some(Value::Null) => Ok(None),
                Some(x) => x.as_u64().filter(|n| *n <= max).map(|n| Some(n as u32)).ok_or(format!("{k} must be an integer 0..{max}")),
            }
        };
        let (npd, rpd, order, la) = (num("new_per_day", 9999)?, num("reviews_per_day", 9999)?, num("new_order", 1)?, num("learn_ahead_minutes", 1440)?);
        let only = v["this_deck_only"].as_bool().unwrap_or(false);
        let (r, mut c) = deck_config_info(o, deck_id)?;
        let uses = r.all_config.iter().find(|x| x.config.as_ref().is_some_and(|y| y.id == c.id)).map_or(0, |x| x.use_count);
        let cloned = only && uses > 1;
        if cloned {
            let deck: Deck = call(&o.backend, DECKS, 8, &DeckId { did: deck_id })?;
            c.name = format!("{} - {}", c.name, deck.name);
            c.id = 0;
            c.mtime_secs = 0;
            c.usn = 0;
        }
        let k = c.config.as_mut().ok_or("preset without config")?;
        if let Some(n) = npd { k.new_per_day = n; }
        if let Some(n) = rpd { k.reviews_per_day = n; }
        if let Some(n) = order { k.new_card_insert_order = n as i32; }
        let req = UpdateDeckConfigsRequest { target_deck_id: deck_id, configs: vec![c], removed_config_ids: vec![], mode: UpdateDeckConfigsMode::Normal as i32,
            card_state_customizer: r.card_state_customizer, limits: r.current_deck.and_then(|d| d.limits),
            new_cards_ignore_review_limit: r.new_cards_ignore_review_limit, fsrs: r.fsrs, apply_all_parent_limits: r.apply_all_parent_limits,
            fsrs_reschedule: false, fsrs_health_check: false };
        let _: anki_proto::collection::OpChanges = call(&o.backend, DECK_CONFIG, 7, &req)?;
        if let Some(m) = la {
            let mut p: Preferences = call(&o.backend, CONFIG, 9, &Empty {})?;
            p.scheduling.get_or_insert_with(Default::default).learn_ahead_secs = m * 60;
            let _: anki_proto::collection::OpChanges = call(&o.backend, CONFIG, 10, &p)?;
        }
        let mut out = options_json(o, deck_id)?;
        out["ok"] = json!(true);
        out["cloned"] = json!(cloned);
        Ok(out)
    }))
}

// ---- 7. sync status

/// {last_sync (epoch secs|null), endpoint (string|null), pending_changes, full_sync_required, never_synced}. No network traffic.
#[no_mangle]
pub extern "C" fn rmanki_sync_status() -> *mut c_char {
    ffi(|| {
        let b = bk()?;
        // rslib's sync_status checks the local collection first and only then asks the server. Pointing it at a closed local port makes
        // the second step fail at once without leaving the machine; an error there means "local state is clean".
        let auth = SyncAuth { hkey: "offline".into(), endpoint: Some("http://127.0.0.1:9/".into()), io_timeout_secs: Some(1) };
        let required = call::<_, SyncStatusResponse>(&b, SYNC, 4, &auth).map(|r| r.required).unwrap_or(0);
        let st = state_read();
        let last = st["last_sync"].as_i64();
        let mut pending = required != 0;
        if last.is_none() && !pending {
            // rslib reports NoChanges for a collection that never synced; any card then counts as unsynced data
            pending = with(|o| count(o, ""))? > 0;
        }
        Ok(json!({ "last_sync": last, "endpoint": st.get("endpoint").cloned().unwrap_or(Value::Null), "pending_changes": pending,
            "full_sync_required": required == 2, "never_synced": last.is_none() }))
    })
}

// ---- 8. backups

/// Name for a backup made now (UTC, second precision, "-N" suffix on collision).
fn backup_name(dir: &std::path::Path) -> String {
    let base = chrono::Utc::now().format("backup-%Y-%m-%d-%H.%M.%S").to_string();
    let mut n = format!("{base}.colpkg");
    let mut i = 1;
    while dir.join(&n).exists() {
        n = format!("{base}-{i}.colpkg");
        i += 1;
    }
    n
}

fn backups_list(dir: &std::path::Path) -> Vec<(String, u64, std::time::SystemTime)> {
    let mut v: Vec<_> = std::fs::read_dir(dir).into_iter().flatten().flatten()
        .filter(|e| e.file_name().to_string_lossy().ends_with(".colpkg"))
        .filter_map(|e| { let m = e.metadata().ok()?; Some((e.file_name().to_string_lossy().into_owned(), m.len(), m.modified().ok()?)) }).collect();
    v.sort_by(|a, b| b.2.cmp(&a.2).then(b.0.cmp(&a.0))); // newest first
    v
}

fn keep_n() -> usize {
    state_read()["backup_keep"].as_u64().filter(|n| *n >= 1).unwrap_or(5) as usize
}

fn prune(dir: &std::path::Path, protect: Option<&str>) {
    for (n, _, _) in backups_list(dir).into_iter().skip(keep_n()) {
        if Some(n.as_str()) != protect {
            let _ = std::fs::remove_file(dir.join(n));
        }
    }
}

/// Exports the collection (without media: media files are not touched by a restore and come back with sync) to <col_dir>/backups, keeps the newest
/// keep-N (never deleting `protect`). rslib closes the collection while exporting; it is reopened before returning, also on error.
fn backup_inner(o: &Open, protect: Option<&str>) -> Result<Value, String> {
    let dir = o.dir.join("backups");
    std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
    let name = backup_name(&dir);
    let req = ExportCollectionPackageRequest { out_path: dir.join(&name).to_string_lossy().into(), include_media: false, legacy: false };
    let res: Result<Empty, String> = call(&o.backend, IMPORT_EXPORT, 1, &req);
    let re: Result<Empty, String> = call(&o.backend, COLLECTION, 0, &open_req(o));
    if let Err(e) = re {
        // BK/STATE would point at a closed collection; the caller sees the error and must reopen
        return Err(format!("could not reopen the collection after backup: {e}"));
    }
    res?;
    prune(&dir, protect);
    let size = std::fs::metadata(dir.join(&name)).map(|m| m.len()).unwrap_or(0);
    Ok(json!({ "name": name, "size": size }))
}

/// Creates a backup now (see header). {ok,name,size,keep}.
#[no_mangle]
pub extern "C" fn rmanki_backup_create() -> *mut c_char {
    ffi(|| with(|o| {
        let mut v = backup_inner(o, None)?;
        v["ok"] = json!(true);
        v["keep"] = json!(keep_n());
        Ok(v)
    }))
}

/// {keep, backups:[{name,size,time}]} newest first (time = epoch secs).
#[no_mangle]
pub extern "C" fn rmanki_backup_list() -> *mut c_char {
    ffi(|| with(|o| {
        let l: Vec<Value> = backups_list(&o.dir.join("backups")).into_iter()
            .map(|(n, s, t)| json!({ "name": n, "size": s, "time": t.duration_since(std::time::UNIX_EPOCH).map_or(0, |d| d.as_secs()) })).collect();
        Ok(json!({ "keep": keep_n(), "backups": l }))
    }))
}

/// How many backups to keep (1..100, default 5, persisted); older ones are deleted now. {ok,keep}.
#[no_mangle]
pub extern "C" fn rmanki_backup_set_keep(keep: i32) -> *mut c_char {
    ffi(|| with(|o| {
        if !(1..=100).contains(&keep) {
            return Err("keep must be 1..100".into());
        }
        state_set(&[("backup_keep", json!(keep))])?;
        let dir = o.dir.join("backups");
        for (n, _, _) in backups_list(&dir).into_iter().skip(keep as usize) {
            let _ = std::fs::remove_file(dir.join(n));
        }
        Ok(json!({ "ok": true, "keep": keep }))
    }))
}

/// Replaces the collection with a backup from rmanki_backup_list (media untouched). A fresh backup of the current state is made first
/// (the restored file is never pruned by it). {colpkg:true,...}.
/// # Safety
/// `name` must be a valid NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn rmanki_backup_restore(name: *const c_char) -> *mut c_char {
    let n = arg(name);
    ffi(|| {
        let n = n?;
        if n.contains('/') || n.contains('\\') || !n.ends_with(".colpkg") {
            return Err("invalid backup name".into());
        }
        let path = with(|o| Ok(o.dir.join("backups").join(&n)))?;
        if !path.is_file() {
            return Err(format!("no such backup: {n}"));
        }
        // import_colpkg makes the safety backup itself; protect the file being restored from its pruning
        import_colpkg_protect(path.to_string_lossy().into(), Some(n))
    })
}
