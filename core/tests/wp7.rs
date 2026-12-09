//! WP7 tests over tests/fixtures/demo.apkg (33 cards: Demo::Images 8, Demo::Text 9, Demo::Math 4, Demo::EdgeCases 4... counts asserted below).
use rmanki_core::*;
use serde_json::Value;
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
/// Fresh collection with the demo deck imported; returns the guard.
fn setup(n: &str) -> std::sync::MutexGuard<'static, ()> {
    let g = LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let d = std::env::temp_dir().join(format!("rmanki-wp7-{n}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&d);
    j(unsafe { rmanki_open(cs(d.to_str().unwrap()).as_ptr()) });
    let f = cs(concat!(env!("CARGO_MANIFEST_DIR"), "/../tests/fixtures/demo.apkg"));
    j(unsafe { rmanki_import(f.as_ptr()) });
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
fn search(q: &str, limit: i32) -> Value {
    j(unsafe { rmanki_search(cs(q).as_ptr(), limit) })
}
fn total() -> u64 {
    search("", 1)["total"].as_u64().unwrap()
}
fn ids(q: &str) -> Vec<i64> {
    search(q, 500)["cards"].as_array().unwrap().iter().map(|c| c["card_id"].as_i64().unwrap()).collect()
}
fn close() {
    j(rmanki_close());
}

#[test]
fn search_returns_ids_and_text() {
    let _g = setup("search");
    assert_eq!(total(), 33);
    let r = search("deck:Demo::Math", 2);
    assert_eq!(r["total"], 4);
    assert_eq!(r["cards"].as_array().unwrap().len(), 2);
    let t = r["cards"][0]["text"].as_str().unwrap();
    assert!(!t.is_empty() && !t.contains('<') && t.len() <= 80, "{t}");
    assert_eq!(search("Quadratic", 10)["total"], 1);
    assert_eq!(search("deck:Demo::Text", 0)["cards"].as_array().unwrap().len(), 11); // default limit 50
    assert!(raw(unsafe { rmanki_search(cs("deck:\"").as_ptr(), 5) }).get("error").is_some());
    close();
}

#[test]
fn fsrs_switch_changes_scheduling_keeps_cards() {
    let _g = setup("fsrs");
    let text = deck("Demo::Text")["id"].as_i64().unwrap();
    let s = j(rmanki_sched_get(text));
    assert_eq!(s["fsrs"], false, "{s}");
    assert_eq!(s["desired_retention"].as_f64().unwrap().round(), 1.0 * 1.0); // 0.9 rounds to 1
    let before = total();

    let c = j(rmanki_next_card(text));
    let sm2_buttons = c["buttons"].clone();
    assert_eq!(sm2_buttons.as_array().unwrap().len(), 4);
    let a = c["card_id"].as_i64().unwrap();
    j(rmanki_answer(a, 4, 1000)); // Easy under SM-2: 4 day graduating interval
    assert!(ids("prop:ivl<=6").contains(&a), "SM-2 easy on a new card is a few days");


    let r = j(rmanki_sched_set(text, 1, 0.85));
    assert_eq!(r["fsrs"], true, "{r}");
    let s = j(rmanki_sched_get(text));
    assert_eq!(s["fsrs"], true);
    assert!((s["desired_retention"].as_f64().unwrap() - 0.85).abs() < 1e-6, "{s}");
    assert_eq!(total(), before, "switch must not lose cards");

    let c = j(rmanki_next_card(text));
    let fsrs_buttons = c["buttons"].clone();
    assert_eq!(fsrs_buttons.as_array().unwrap().len(), 4, "{c}");
    assert_ne!(fsrs_buttons[3], sm2_buttons[3], "easy label should differ: {sm2_buttons} vs {fsrs_buttons}");
    let b = c["card_id"].as_i64().unwrap();
    j(rmanki_answer(b, 4, 1000));
    assert!(ids("prop:ivl>=10").contains(&b), "FSRS easy on a new card is weeks (default params), SM-2 gave days");
    // answer the rest under FSRS, every rating works
    for r in [1, 2, 3, 4] {
        let c = j(rmanki_next_card(text));
        j(rmanki_answer(c["card_id"].as_i64().unwrap(), r, 500));
    }
    assert_eq!(total(), before);

    // back to SM-2
    assert_eq!(j(rmanki_sched_set(text, 0, 0.0))["fsrs"], false);
    assert_eq!(j(rmanki_next_card(text))["buttons"].as_array().unwrap().len(), 4);
    assert_eq!(total(), before);
    assert!(raw(rmanki_sched_set(text, 1, 0.2)).get("error").is_some());
    close();
}

#[test]
fn filtered_deck_lifecycle() {
    let _g = setup("filtered");
    let before = total();
    let math = deck("Demo::Math");
    assert_eq!(math["total"], 4);
    let r = j(unsafe { rmanki_filtered_create(cs("Cram").as_ptr(), cs("deck:Demo::Math").as_ptr(), 3, 5) });
    assert_eq!(r["count"], 3, "{r}"); // limit 3 of 4
    let fid = r["deck_id"].as_i64().unwrap();
    let f = deck("Cram");
    assert_eq!(f["filtered"], true);
    assert_eq!(f["id"], fid);
    assert_eq!(f["total"], 3);
    assert_eq!(deck("Demo::Math")["filtered"], false);
    assert_eq!(deck("Demo::Math")["total"], 1, "3 cards moved out");
    let c = j(rmanki_next_card(fid));
    assert!(c["card_id"].is_i64(), "{c}");
    assert_eq!(total(), before);

    // empty returns the cards and keeps the deck
    j(rmanki_filtered_empty(fid));
    assert_eq!(deck("Cram")["total"], 0);
    assert_eq!(deck("Demo::Math")["total"], 4);
    // rebuild pulls them again
    assert_eq!(j(rmanki_filtered_rebuild(fid))["count"], 3);
    assert_eq!(deck("Cram")["total"], 3);
    // delete sends cards home, removes only the filtered deck
    j(rmanki_filtered_delete(fid));
    assert!(find(&j(rmanki_deck_tree()), "Cram").is_null());
    assert_eq!(deck("Demo::Math")["total"], 4);
    assert_eq!(total(), before);
    // normal decks are refused
    assert!(raw(rmanki_filtered_delete(deck("Demo::Math")["id"].as_i64().unwrap())).get("error").is_some());
    assert_eq!(total(), before);
    close();
}

#[test]
fn subdeck_counts_and_children_study() {
    let _g = setup("subdeck");
    let demo = deck("Demo");
    assert_eq!(demo["children"].as_array().unwrap().len(), 5);
    assert_eq!(demo["total"], 0);
    assert_eq!(demo["total_with_children"], 33);
    let sum: u64 = demo["children"].as_array().unwrap().iter().map(|c| c["total_with_children"].as_u64().unwrap()).sum();
    assert_eq!(sum, 33);
    let id = demo["id"].as_i64().unwrap();
    // with children: cards from subdecks; without: the parent owns none
    let c = j(rmanki_next_card_ex(id, 1));
    assert!(c["card_id"].is_i64(), "{c}");
    assert!(c["counts"]["new"].as_u64().unwrap() > 0);
    let c = j(rmanki_next_card_ex(id, 0));
    assert_eq!(c["done"], true, "{c}");
    assert_eq!(c["counts"]["new"], 0);
    // a leaf deck behaves the same either way
    let math = deck("Demo::Math")["id"].as_i64().unwrap();
    let a = j(rmanki_next_card_ex(math, 0));
    assert_eq!(a["counts"]["new"], 4, "{a}");
    assert!(a["buttons"].is_array());
    assert_eq!(a["card_id"], j(rmanki_next_card_ex(math, 1))["card_id"]);
    // answering works from the without-children path
    j(rmanki_answer(a["card_id"].as_i64().unwrap(), 3, 800));
    assert_eq!(j(rmanki_next_card_ex(math, 0))["counts"]["new"], 3);
    close();
}

#[test]
fn preview_does_not_change_counts() {
    let _g = setup("preview");
    let math = deck("Demo::Math")["id"].as_i64().unwrap();
    let tree0 = j(rmanki_deck_tree());
    let next0 = j(rmanki_next_card(math));
    let first = unsafe { rmanki_card_preview_step(cs("deck:Demo::Math").as_ptr(), 0, 1) };
    let p0 = j(first);
    assert_eq!((p0["index"].clone(), p0["total"].clone()), (0.into(), 4.into()));
    let mut cur = p0["card_id"].as_i64().unwrap();
    let mut seen = vec![cur];
    for i in 1..4 {
        let p = j(unsafe { rmanki_card_preview_step(cs("deck:Demo::Math").as_ptr(), cur, 1) });
        assert_eq!(p["index"], i);
        cur = p["card_id"].as_i64().unwrap();
        assert!(p["question_html"].as_str().unwrap().len() > 3 && p["answer_html"].as_str().unwrap().contains("\\"), "{p}");
        seen.push(cur);
    }
    seen.sort();
    seen.dedup();
    assert_eq!(seen.len(), 4);
    // clamps at the end, steps back
    assert_eq!(j(unsafe { rmanki_card_preview_step(cs("deck:Demo::Math").as_ptr(), cur, 1) })["index"], 3);
    assert_eq!(j(unsafe { rmanki_card_preview_step(cs("deck:Demo::Math").as_ptr(), cur, -1) })["index"], 2);
    let direct = j(rmanki_card_preview(cur));
    assert_eq!(direct["deck_id"], math);
    // any card in the collection, including one that is not due / not in the study queue
    let img = ids("deck:Demo::Images")[0];
    assert!(j(rmanki_card_preview(img))["answer_html"].as_str().unwrap().contains("collection.media"));
    assert_eq!(j(rmanki_deck_tree()), tree0, "tree (counts) unchanged by preview");
    assert_eq!(j(rmanki_next_card(math)), next0, "queue unchanged by preview");
    assert_eq!(search("is:new", 1)["total"], 33);
    close();
}

#[test]
fn edit_fields_and_undo() {
    let _g = setup("edit");
    let card = ids("Quadratic")[0];
    let n = j(rmanki_note_get(card));
    let names: Vec<_> = n["fields"].as_array().unwrap().iter().map(|f| f["name"].as_str().unwrap().to_string()).collect();
    assert_eq!(names, ["Front", "Back"]);
    let back = n["fields"][1]["value"].as_str().unwrap().to_string();
    assert!(back.contains("frac"));
    let orig = j(rmanki_card_preview(card));
    assert!(orig["answer_html"].as_str().unwrap().contains("frac"));

    let new = serde_json::json!(["Quadratic formula (edited)?", "EDITED <b>answer</b>"]).to_string();
    j(unsafe { rmanki_note_update(card, cs(&new).as_ptr()) });
    let edited = j(rmanki_card_preview(card));
    assert!(edited["answer_html"].as_str().unwrap().contains("EDITED <b>answer</b>"), "{edited}");
    assert!(edited["question_html"].as_str().unwrap().contains("(edited)"));
    assert_eq!(j(rmanki_note_get(card))["fields"][1]["value"], "EDITED <b>answer</b>");
    assert_eq!(search("edited", 5)["total"], 1);

    let u = j(rmanki_undo());
    assert!(u["undone"].as_str().unwrap().len() > 2, "{u}");
    let back_again = j(rmanki_card_preview(card));
    assert_eq!(back_again["answer_html"], orig["answer_html"]);
    assert_eq!(back_again["question_html"], orig["question_html"]);
    assert_eq!(j(rmanki_note_get(card))["fields"][1]["value"], back);

    // errors: wrong field count, bad JSON; nothing to undo afterwards is an error not a crash
    assert!(raw(unsafe { rmanki_note_update(card, cs("[\"only one\"]").as_ptr()) }).get("error").is_some());
    assert!(raw(unsafe { rmanki_note_update(card, cs("nope").as_ptr()) }).get("error").is_some());
    assert_eq!(rmanki_abi_version(), 6);
    close();
}
