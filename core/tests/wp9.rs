//! ABI 5 tests (deck management, stats, undo, card actions, typed answers, deck options, sync status, backups).
//! Self-contained: content is created with rmanki_note_add (8 invented cards: Demo::Math 4, Demo::Text 3, Demo::Images 1), so the
//! tests do not depend on tests/fixtures/demo.apkg, which other work packages regenerate.
use rmanki_core::*;
use serde_json::{json, Value};
use std::ffi::{CStr, CString};
use std::sync::Mutex;

static LOCK: Mutex<()> = Mutex::new(());

fn raw(p: *mut std::ffi::c_char) -> Value {
    let v: Value = serde_json::from_str(unsafe { CStr::from_ptr(p) }.to_str().unwrap()).unwrap();
    unsafe { rmanki_free(p) };
    v
}
fn j(p: *mut std::ffi::c_char) -> Value {
    let v = raw(p);
    assert!(v.get("error").is_none(), "{v}");
    v
}
fn cs(s: &str) -> CString {
    CString::new(s).unwrap()
}
fn dir(n: &str) -> std::path::PathBuf {
    std::env::temp_dir().join(format!("rmanki-wp9-{n}-{}", std::process::id()))
}
fn setup(n: &str) -> std::sync::MutexGuard<'static, ()> {
    let g = LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let d = dir(n);
    let _ = std::fs::remove_dir_all(&d);
    j(unsafe { rmanki_open(cs(d.to_str().unwrap()).as_ptr()) });
    for (deck, n) in [("Demo::Math", 4), ("Demo::Text", 3), ("Demo::Images", 1)] {
        let d = mk_deck(deck);
        for i in 0..n {
            add(d, "Basic", &[&format!("{deck} question {i}"), &format!("answer {i}")]);
        }
    }
    g
}
fn find(v: &Value, full: &str) -> Value {
    if v["full_name"] == full {
        return v.clone();
    }
    for c in v["children"].as_array().unwrap() {
        let r = find(c, full);
        if !r.is_null() {
            return r;
        }
    }
    Value::Null
}
fn deck(full: &str) -> Value {
    let n = find(&j(rmanki_deck_tree()), full);
    assert!(!n.is_null(), "no deck {full}");
    n
}
fn did(full: &str) -> i64 {
    deck(full)["id"].as_i64().unwrap()
}
fn search(q: &str) -> Value {
    j(unsafe { rmanki_search(cs(q).as_ptr(), 500) })
}
fn ids(q: &str) -> Vec<i64> {
    search(q)["cards"].as_array().unwrap().iter().map(|c| c["card_id"].as_i64().unwrap()).collect()
}
fn ij(v: &[i64]) -> CString {
    cs(&json!(v).to_string())
}
fn mk_deck(n: &str) -> i64 {
    j(unsafe { rmanki_deck_create(cs(n).as_ptr()) })["deck_id"].as_i64().unwrap()
}
fn add(deck: i64, nt: &str, f: &[&str]) -> Value {
    j(unsafe { rmanki_note_add(deck, cs(nt).as_ptr(), cs(&json!(f).to_string()).as_ptr()) })
}
fn opts(deck: i64) -> Value {
    j(rmanki_deck_options_get(deck))
}
fn close() {
    j(rmanki_close());
}

#[test]
fn deck_management_and_notes() {
    let _g = setup("decks");
    let nts = j(rmanki_notetypes());
    let basic = nts["notetypes"].as_array().unwrap().iter().find(|n| n["name"] == "Basic").unwrap().clone();
    assert_eq!(basic["fields"], json!(["Front", "Back"]));
    assert!(basic["css"].as_str().unwrap().contains(".card"));

    let a = mk_deck("Mine::Sub");
    assert_eq!(deck("Mine::Sub")["id"], a);
    assert!(!deck("Mine").is_null(), "parent created");
    j(unsafe { rmanki_deck_rename(a, cs("Mine::Renamed").as_ptr()) });
    assert_eq!(deck("Mine::Renamed")["id"], a);
    assert!(raw(unsafe { rmanki_deck_create(cs("  ").as_ptr()) }).get("error").is_some());

    let n1 = add(a, "Basic", &["q1", "a1"]);
    let n2 = add(a, "Basic (and reversed card)", &["q2", "a2"]);
    assert_eq!(n1["card_ids"].as_array().unwrap().len(), 1);
    assert_eq!(n2["card_ids"].as_array().unwrap().len(), 2);
    assert_eq!(deck("Mine::Renamed")["total"], 3);
    assert!(raw(unsafe { rmanki_note_add(a, cs("Basic").as_ptr(), cs("[\"only one\"]").as_ptr()) }).get("error").is_some());
    assert!(raw(unsafe { rmanki_note_add(a, cs("Nope").as_ptr(), cs("[\"a\",\"b\"]").as_ptr()) }).get("error").is_some());

    // move the two cards of note 2 to another deck, delete the card of note 1
    let b = mk_deck("Other");
    let moved: Vec<i64> = n2["card_ids"].as_array().unwrap().iter().map(|x| x.as_i64().unwrap()).collect();
    assert_eq!(j(unsafe { rmanki_cards_move(ij(&moved).as_ptr(), b) })["moved"], 2);
    assert_eq!(deck("Other")["total"], 2);
    let one = n1["card_ids"][0].as_i64().unwrap();
    assert_eq!(j(unsafe { rmanki_cards_delete(ij(&[one]).as_ptr()) })["cards_removed"], 1);
    assert_eq!(deck("Mine::Renamed")["total"], 0);
    assert!(raw(unsafe { rmanki_cards_delete(cs("[]").as_ptr()) }).get("error").is_some());

    // deck delete: returns removed card count, refuses filtered decks
    assert_eq!(j(rmanki_deck_delete(b))["cards_removed"], 2);
    assert!(find(&j(rmanki_deck_tree()), "Other").is_null());
    let text = did("Demo::Text");
    let before = search("")["total"].as_u64().unwrap();
    let f = j(unsafe { rmanki_filtered_create(cs("Filt").as_ptr(), cs("deck:Demo::Math").as_ptr(), 100, 5) })["deck_id"].as_i64().unwrap();
    assert!(raw(rmanki_deck_delete(f)).get("error").is_some());
    assert_eq!(j(rmanki_deck_delete(text))["cards_removed"], 3);
    assert_eq!(search("")["total"].as_u64().unwrap(), before - 3);
    close();
}

#[test]
fn search_escaping() {
    let _g = setup("esc");
    let star = mk_deck("Star*Deck");
    let other = mk_deck("StarXDeck");
    let under = mk_deck("Star*Deck::un_der \"q\"");
    add(star, "Basic", &["s", "s"]);
    add(other, "Basic", &["o", "o"]);
    add(under, "Basic", &["u", "u"]);
    let t = j(unsafe { rmanki_deck_search_name(cs("Star*Deck").as_ptr()) });
    assert_eq!(t["search"], "deck:\"Star\\*Deck\"");
    assert_eq!(ids(t["search"].as_str().unwrap()).len(), 2, "deck + child, not StarXDeck");
    assert_eq!(ids(t["own_only"].as_str().unwrap()).len(), 1);
    // an unescaped * would also match StarXDeck
    assert_eq!(ids("deck:\"Star*Deck\"").len(), 3);
    let u = j(unsafe { rmanki_deck_search_name(cs("Star*Deck::un_der \"q\"").as_ptr()) });
    assert_eq!(ids(u["search"].as_str().unwrap()), vec![ids(u["own_only"].as_str().unwrap())[0]]);
    // own-deck-only study counts (next_card_ex) use the same escaping
    let c = j(rmanki_next_card_ex(star, 0));
    assert_eq!(c["counts"]["new"], 1, "{c}");
    close();
}

#[test]
fn stats_progress_and_retention() {
    let _g = setup("stats");
    let t = j(rmanki_deck_tree());
    assert_eq!((t["cards_total"].clone(), t["cards_studied"].clone(), t["progress"].clone()), (8.into(), 0.into(), 0.0.into()));
    let math = did("Demo::Math");
    assert_eq!(deck("Demo::Math")["cards_total"], 4);
    let s0 = j(rmanki_stats(0, 7));
    assert_eq!(s0["streak"], json!({"current": 0, "longest": 0}));
    assert_eq!(s0["cards"]["new"], 8);
    assert_eq!(s0["reviews"].as_array().unwrap().len(), 7);
    assert_eq!(s0["forecast"].as_array().unwrap().len(), 30);
    assert!(s0["retention"]["stats"]["pct"].is_null());

    // Demo::Images has one card: Good, Good (graduates), Good (review, pass), Again (review, fail). One Math card gets a single Good.
    let img = did("Demo::Images");
    let id = j(rmanki_next_card(img))["card_id"].as_i64().unwrap();
    for r in [3, 3, 3, 1] {
        // rslib only accepts the card at the top of the queue; a card op drops the queue so an off-queue (not yet due) card can be answered
        j(unsafe { rmanki_card_suspend(ij(&[id]).as_ptr(), 1) }); // suspend+unsuspend drops the study queue (a flag change does not)
        j(unsafe { rmanki_card_suspend(ij(&[id]).as_ptr(), 0) });
        j(rmanki_answer(id, r, 500));
    }
    j(rmanki_answer(j(rmanki_next_card(math))["card_id"].as_i64().unwrap(), 3, 500));
    let s = j(rmanki_stats(img, 7));
    assert_eq!(s["reviews"][6]["count"], 4, "{s}");
    assert_eq!(s["reviews"][6]["offset"], 0);
    assert!(s["reviews"][6]["date"].as_str().unwrap().len() == 10);
    assert_eq!(s["streak"], json!({"current": 1, "longest": 1}));
    assert_eq!(s["retention"]["window"], "week");
    assert_eq!((s["retention"]["stats"]["passed"].clone(), s["retention"]["stats"]["failed"].clone()), (1.into(), 1.into()), "{s}");
    assert_eq!(s["retention"]["stats"]["pct"], 50.0);
    assert_eq!(s["cards"], json!({"new": 0, "learning": 1, "young": 0, "mature": 0, "suspended": 0, "buried": 0, "total": 1}));
    let all = j(rmanki_stats(0, 7));
    assert_eq!(all["reviews"][6]["count"], 5);
    assert_eq!(all["cards"]["new"], 6);
    assert_eq!(j(rmanki_stats(did("Demo::Text"), 7))["reviews"][6]["count"], 0);
    let m = deck("Demo::Math");
    assert_eq!((m["cards_studied"].clone(), m["progress"].clone(), m["progress_mature"].clone()), (1.into(), 0.25.into(), 0.0.into()), "{m}");
    // forecast counts the learning/review cards that come due
    let total_fc: u64 = j(rmanki_stats(0, 7))["forecast"].as_array().unwrap().iter().map(|x| x.as_u64().unwrap()).sum();
    assert!(total_fc >= 1);
    close();
}

#[test]
fn streaks_from_history() {
    // revlog entries for yesterday and the day before, injected with a throwaway backend on the closed collection
    use anki::backend::init_backend;
    use prost::Message;
    let _g = setup("streak");
    let d = dir("streak");
    j(rmanki_next_card(did("Demo::Math"))); // makes Math the current deck for the raw queue below
    close();
    let b = init_backend(&anki_proto::backend::BackendInit { preferred_langs: vec!["en".into()], ..Default::default() }.encode_to_vec()).unwrap();
    let req = anki_proto::collection::OpenCollectionRequest { collection_path: d.join("collection.anki2").to_str().unwrap().into(),
        media_folder_path: d.join("collection.media").to_str().unwrap().into(), media_db_path: d.join("collection.media.db2").to_str().unwrap().into() };
    b.run_service_method(3, 0, &req.encode_to_vec()).unwrap();
    // the facade has no revlog writer; use answer_card with an old timestamp (answered_at_millis) on three cards
    let q = anki_proto::scheduler::GetQueuedCardsRequest { fetch_limit: 10, intraday_learning_only: false };
    let out = b.run_service_method(13, 3, &q.encode_to_vec()).unwrap();
    let qc = anki_proto::scheduler::QueuedCards::decode(out.as_slice()).unwrap();
    let day = 86_400_000i64;
    let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_millis() as i64;
    for (k, ago) in [(0usize, 3), (1, 2), (2, 1), (3, 5)] {
        let c = &qc.cards[k];
        let s = c.states.clone().unwrap();
        let ans = anki_proto::scheduler::CardAnswer { card_id: c.card.as_ref().unwrap().id, current_state: s.current, new_state: s.good,
            rating: anki_proto::scheduler::card_answer::Rating::Good as i32, answered_at_millis: now - ago * day, milliseconds_taken: 100 };
        b.run_service_method(13, 4, &ans.encode_to_vec()).unwrap();
    }
    b.run_service_method(3, 1, &anki_proto::collection::CloseCollectionRequest::default().encode_to_vec()).unwrap();
    j(unsafe { rmanki_open(cs(d.to_str().unwrap()).as_ptr()) });
    // days -5, -3, -2, -1 have reviews: today open => current streak 3 (-1,-2,-3), longest 3
    let s = j(rmanki_stats(0, 10));
    assert_eq!(s["streak"], json!({"current": 3, "longest": 3}), "{s}");
    let counts: Vec<u64> = s["reviews"].as_array().unwrap().iter().map(|r| r["count"].as_u64().unwrap()).collect();
    assert_eq!(counts.iter().sum::<u64>(), 4, "{counts:?}");
    close();
}

#[test]
fn undo_after_answer() {
    let _g = setup("undo");
    let m = did("Demo::Math");
    let c = j(rmanki_next_card(m));
    let id = c["card_id"].as_i64().unwrap();
    let before = j(rmanki_deck_tree());
    j(rmanki_answer(id, 3, 700));
    let after = deck("Demo::Math");
    assert_eq!(after["new"], 3);
    let st = j(rmanki_undo_status());
    assert_eq!(st["can_undo"], true);
    assert!(st["name"].as_str().unwrap().to_lowercase().contains("answer"), "{st}");
    assert_eq!(j(rmanki_deck_tree())["studied_today"], 1);
    j(rmanki_undo());
    let t = j(rmanki_deck_tree());
    assert_eq!((t["studied_today"].clone(), find(&t, "Demo::Math")["new"].clone()), (0.into(), find(&before, "Demo::Math")["new"].clone()));
    let again = j(rmanki_next_card(m));
    assert_eq!(again["card_id"], id, "same card is back");
    assert_eq!(again["counts"], c["counts"]);
    assert!(!j(rmanki_undo_status())["name"].as_str().unwrap().to_lowercase().contains("answer"));
    close();
}

#[test]
fn card_actions_and_leech() {
    let _g = setup("actions");
    let m = did("Demo::Math");
    let c = j(rmanki_next_card(m));
    let id = c["card_id"].as_i64().unwrap();
    assert_eq!((c["leech"].clone(), c["flag"].clone(), c["suspended"].clone(), c["buried"].clone()), (false.into(), 0.into(), false.into(), false.into()));
    j(unsafe { rmanki_card_flag(ij(&[id]).as_ptr(), 3) });
    assert_eq!(j(rmanki_next_card(m))["flag"], 3);
    assert_eq!(search("deck:Demo::Math flag:3")["cards"][0]["flag"], 3);
    assert!(raw(unsafe { rmanki_card_flag(ij(&[id]).as_ptr(), 8) }).get("error").is_some());
    j(unsafe { rmanki_card_flag(ij(&[id]).as_ptr(), 0) });

    j(unsafe { rmanki_card_suspend(ij(&[id]).as_ptr(), 1) });
    let row = search("deck:Demo::Math is:suspended")["cards"][0].clone();
    assert_eq!((row["card_id"].clone(), row["suspended"].clone()), (id.into(), true.into()));
    let next = j(rmanki_next_card(m));
    assert_ne!(next["card_id"], id);
    assert_eq!(deck("Demo::Math")["new"], 3);
    j(unsafe { rmanki_card_suspend(ij(&[id]).as_ptr(), 0) });
    assert_eq!(deck("Demo::Math")["new"], 4);

    j(unsafe { rmanki_card_bury(ij(&[id]).as_ptr()) });
    assert_eq!(search("deck:Demo::Math is:buried")["cards"][0]["buried"], true);
    assert_eq!(deck("Demo::Math")["new"], 3);
    j(unsafe { rmanki_card_suspend(ij(&[id]).as_ptr(), 0) }); // unbury
    assert_eq!(deck("Demo::Math")["new"], 4);

    // leech: graduate the card, then lapse it 8 times (preset default threshold 8)
    for r in [3, 3] {
        j(rmanki_answer(id, r, 100));
    }
    for _ in 0..8 {
        j(rmanki_answer(id, 1, 100));
        j(rmanki_answer(id, 3, 100)); // relearn step -> back to review (after the 8th lapse the card is suspended; answering it still works)
    }
    let row = search("deck:Demo::Math tag:leech")["cards"][0].clone();
    assert_eq!(row["card_id"], id, "{row}");
    assert_eq!(row["leech"], true);
    println!("leech row after 8 lapses: {row}");
    let p = j(rmanki_card_preview(id));
    assert_eq!(p["leech"], true);
    close();
}

#[test]
fn typed_answer_and_compare() {
    let _g = setup("typed");
    let d = mk_deck("Typing");
    add(d, "Basic (type in the answer)", &["Spanish for cat?", "gato"]);
    let c = j(rmanki_next_card(d));
    assert_eq!(c["typed_answer"], "gato");
    let q = c["question_html"].as_str().unwrap();
    assert!(q.contains("rmanki-type\"") && q.contains("data-field=\"Back\"") && !q.contains("[[type:"), "{q}");
    let a = c["answer_html"].as_str().unwrap();
    assert!(!a.contains("[[type:"), "{a}");
    println!("typed question_html: {q}\ntyped answer_html: {a}");
    // plain card: null
    assert!(j(rmanki_next_card(did("Demo::Math")))["typed_answer"].is_null());

    let good = j(unsafe { rmanki_compare_answer(cs("gato").as_ptr(), cs("gato").as_ptr()) });
    assert_eq!(good["correct"], true, "{good}");
    let bad = j(unsafe { rmanki_compare_answer(cs("gato").as_ptr(), cs("gaot").as_ptr()) });
    assert_eq!(bad["correct"], false, "{bad}");
    assert!(bad["html"].as_str().unwrap().contains("typeBad"));
    let cl = j(unsafe { rmanki_compare_answer_cloze(cs("{{c1::Paris}} is in {{c2::France}}").as_ptr(), 2, cs("France").as_ptr()) });
    assert_eq!((cl["expected"].clone(), cl["correct"].clone()), ("France".into(), true.into()), "{cl}");
    close();
}

#[test]
fn deck_options_presets() {
    let _g = setup("opts");
    let (m, t) = (did("Demo::Math"), did("Demo::Text"));
    let o = opts(m);
    assert!(o["preset_use_count"].as_u64().unwrap() > 1, "{o}");
    let shared = o["preset_id"].clone();
    assert_eq!((o["new_per_day"].clone(), o["reviews_per_day"].clone(), o["new_order"].clone(), o["learn_ahead_minutes"].clone()), (20.into(), 200.into(), 0.into(), 20.into()));

    // this deck only: the shared preset must stay untouched
    let r = j(unsafe { rmanki_deck_options_set(m, cs("{\"new_per_day\":2,\"this_deck_only\":true,\"new_order\":1}").as_ptr()) });
    assert_eq!((r["cloned"].clone(), r["new_per_day"].clone(), r["new_order"].clone()), (true.into(), 2.into(), 1.into()), "{r}");
    assert_ne!(r["preset_id"], shared);
    assert!(r["preset_name"].as_str().unwrap().contains("Demo::Math"));
    assert_eq!(opts(t)["new_per_day"], 20);
    assert_eq!(opts(t)["preset_id"], shared);
    assert_eq!(deck("Demo::Math")["new"], 2, "daily limit applied");
    // second edit: deck is now the only user -> in place, no new clone
    let r2 = j(unsafe { rmanki_deck_options_set(m, cs("{\"reviews_per_day\":50,\"this_deck_only\":true}").as_ptr()) });
    assert_eq!((r2["cloned"].clone(), r2["preset_id"].clone(), r2["reviews_per_day"].clone()), (false.into(), r["preset_id"].clone(), 50.into()));

    // shared edit changes every deck on the preset; learn-ahead is collection-wide
    let r3 = j(unsafe { rmanki_deck_options_set(t, cs("{\"new_per_day\":7,\"learn_ahead_minutes\":5}").as_ptr()) });
    assert_eq!((r3["new_per_day"].clone(), r3["learn_ahead_minutes"].clone(), r3["cloned"].clone()), (7.into(), 5.into(), false.into()));
    assert_eq!(opts(did("Demo::Images"))["new_per_day"], 7);
    assert_eq!(opts(m)["learn_ahead_minutes"], 5);
    assert_eq!(opts(m)["new_per_day"], 2);
    assert!(raw(unsafe { rmanki_deck_options_set(t, cs("{\"new_per_day\":-1}").as_ptr()) }).get("error").is_some());
    assert!(raw(unsafe { rmanki_deck_options_set(t, cs("{\"new_order\":2}").as_ptr()) }).get("error").is_some());
    // FSRS flag survives an options edit
    j(rmanki_sched_set(t, 1, 0.0));
    j(unsafe { rmanki_deck_options_set(t, cs("{\"new_per_day\":9}").as_ptr()) });
    assert_eq!(j(rmanki_sched_get(t))["fsrs"], true);
    close();
}

#[test]
fn css_in_all_paths() {
    let _g = setup("css");
    let text = did("Demo::Text");
    let c = j(rmanki_next_card(text));
    assert!(c["css"].as_str().unwrap().contains("font-family: arial"), "{}", c["css"]);
    let id = c["card_id"].as_i64().unwrap();
    assert_eq!(j(rmanki_card_preview(id))["css"], c["css"]);
    let n = j(rmanki_note_get(id));
    assert_eq!(n["css"], c["css"]);
    assert_eq!(n["notetype_name"], "Basic");
    let nts = j(rmanki_notetypes());
    let st = nts["notetypes"].as_array().unwrap().iter().find(|x| x["name"] == "Basic").unwrap();
    assert_eq!(st["css"], n["css"]);
    close();
}

#[test]
fn sync_status_offline() {
    let _g = setup("syncst");
    let s = j(rmanki_sync_status());
    assert_eq!((s["never_synced"].clone(), s["last_sync"].clone(), s["pending_changes"].clone()), (true.into(), Value::Null, true.into()), "{s}");
    close();
    let d = dir("syncst-empty");
    let _ = std::fs::remove_dir_all(&d);
    j(unsafe { rmanki_open(cs(d.to_str().unwrap()).as_ptr()) });
    assert_eq!(j(rmanki_sync_status())["pending_changes"], false);
    close();
}

#[test]
fn backups_create_list_prune_restore() {
    let _g = setup("backup");
    let d = dir("backup");
    let m = did("Demo::Math");
    assert_eq!(j(rmanki_backup_list())["backups"].as_array().unwrap().len(), 0);
    let b1 = j(rmanki_backup_create());
    assert!(b1["name"].as_str().unwrap().starts_with("backup-") && b1["size"].as_u64().unwrap() > 1000, "{b1}");
    assert!(d.join("backups").join(b1["name"].as_str().unwrap()).is_file());
    // the collection is usable right after (reopened)
    assert_eq!(j(rmanki_next_card(m))["counts"]["new"], 4);

    // state change after the backup, then restore
    let id = j(rmanki_next_card(m))["card_id"].as_i64().unwrap();
    j(rmanki_answer(id, 3, 100));
    let extra = mk_deck("AfterBackup");
    assert_eq!(j(rmanki_deck_tree())["studied_today"], 1);
    std::fs::create_dir_all(d.join("collection.media")).unwrap();
    std::fs::write(d.join("collection.media").join("keep.png"), b"x").unwrap();
    let name = b1["name"].as_str().unwrap().to_string();
    let r = j(unsafe { rmanki_backup_restore(cs(&name).as_ptr()) });
    assert_eq!(r["colpkg"], true);
    let t = j(rmanki_deck_tree());
    assert_eq!(t["studied_today"], 0, "review undone by restore");
    assert!(find(&t, "AfterBackup").is_null() && extra != 0);
    assert_eq!(deck("Demo::Math")["total"], 4);
    assert_eq!(j(rmanki_next_card(m))["counts"]["new"], 4);
    // the restore made a safety backup of the state it replaced
    let l = j(rmanki_backup_list());
    assert_eq!(l["backups"].as_array().unwrap().len(), 2, "{l}");
    assert!(d.join("collection.media").join("keep.png").exists(), "media untouched");
    assert!(raw(unsafe { rmanki_backup_restore(cs("../x.colpkg").as_ptr()) }).get("error").is_some());
    assert!(raw(unsafe { rmanki_backup_restore(cs("nope.colpkg").as_ptr()) }).get("error").is_some());

    // keep-N: restoring the oldest of N works (the file is protected while the safety backup prunes), and N holds afterwards
    assert_eq!(j(rmanki_backup_set_keep(2))["keep"], 2);
    let oldest = j(rmanki_backup_list())["backups"][1]["name"].as_str().unwrap().to_string();
    assert_eq!(j(unsafe { rmanki_backup_restore(cs(&oldest).as_ptr()) })["colpkg"], true);
    assert_eq!(j(rmanki_backup_list())["backups"].as_array().unwrap().len(), 2);
    for _ in 0..3 {
        j(rmanki_backup_create());
    }
    assert_eq!(j(rmanki_backup_list())["backups"].as_array().unwrap().len(), 2);
    assert!(raw(rmanki_backup_set_keep(0)).get("error").is_some());
    // keep persists across reopen
    close();
    j(unsafe { rmanki_open(cs(d.to_str().unwrap()).as_ptr()) });
    assert_eq!(j(rmanki_backup_list())["keep"], 2);
    close();
}

#[test]
fn colpkg_import_backs_up_first() {
    let _g = setup("colpkg");
    let d = dir("colpkg");
    j(rmanki_backup_create());
    let pkg = d.join("backups").read_dir().unwrap().next().unwrap().unwrap().path();
    let keep = d.join("x.colpkg");
    std::fs::copy(&pkg, &keep).unwrap();
    std::fs::remove_dir_all(d.join("backups")).unwrap();
    let v = j(unsafe { rmanki_import(cs(keep.to_str().unwrap()).as_ptr()) });
    assert_eq!(v["colpkg"], true);
    assert_eq!(j(rmanki_backup_list())["backups"].as_array().unwrap().len(), 1, "backup made before the replacement");
    assert_eq!(deck("Demo::Math")["total"], 4);
    assert_eq!(j(rmanki_abi_version_json())["abi"], 6);
    let first = ids("deck:\"Demo::Math\"")[0];
    assert!(j(rmanki_card_preview(first))["tags"].is_array(), "ABI 6: tags on card JSON");
    close();
}
fn rmanki_abi_version_json() -> *mut std::ffi::c_char {
    cs(&json!({ "abi": rmanki_abi_version() }).to_string()).into_raw()
}
