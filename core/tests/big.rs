//! Large-collection regression (no private data): ~4000 decks / 54000 cards must give a deck tree whose per-deck totals add up,
//! and the tree must not take seconds (it took 136 s on the tablet when progress used 3 searches per deck).
use rmanki_core::*;
use serde_json::Value;
use std::ffi::{CStr, CString};
use std::time::Instant;

fn j(p: *mut std::ffi::c_char) -> Value {
    let v: Value = serde_json::from_str(unsafe { CStr::from_ptr(p) }.to_str().unwrap()).unwrap();
    unsafe { rmanki_free(p) };
    assert!(v.get("error").is_none(), "{v}");
    v
}
fn c(s: &str) -> CString { CString::new(s).unwrap() }
fn count(v: &Value) -> usize { 1 + v["children"].as_array().unwrap().iter().map(count).sum::<usize>() }

#[test]
fn big_tree() {
    let d = std::env::temp_dir().join(format!("rmanki-big-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&d);
    j(unsafe { rmanki_open(c(d.to_str().unwrap()).as_ptr()) });
    let mut ids = vec![];
    for g in 0..20 { for s in 0..10 { for l in 0..19 {
        ids.push(j(unsafe { rmanki_deck_create(c(&format!("G{g:02}::S{s}::L{l:03}")).as_ptr()) })["deck_id"].as_i64().unwrap());
    } } }
    for i in 0..54000 {
        j(unsafe { rmanki_note_add(ids[i % ids.len()], c("Basic").as_ptr(), c(&format!("[\"q {i}\",\"a {i}\"]")).as_ptr()) });
    }
    let t = Instant::now();
    let tree = j(rmanki_deck_tree());
    let el = t.elapsed();
    assert!(count(&tree) > 4000, "decks: {}", count(&tree));
    assert_eq!(tree["cards_total"], 54000);
    let g0 = &tree["children"].as_array().unwrap().iter().find(|n| n["name"] == "G00").unwrap().clone();
    assert_eq!(g0["cards_total"], 2850); // 190 leaves: 14 full rounds of 54000 cards over 3800 leaves + the first 190 of the partial round
    assert!(el.as_secs() < 10, "deck_tree took {el:?}");
    j(rmanki_close());
    let _ = std::fs::remove_dir_all(&d);
}
