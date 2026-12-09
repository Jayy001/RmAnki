// Synthetic large collection (no private data): `big gen DIR [decks] [cards]` creates ~4000 nested decks and ~54k cards;
// `big bench DIR` opens it and times the calls the UI makes at start-up. Used by scripts/test-ui-emu.sh (scenario big) and for timing.
use rmanki_core::*;
use std::ffi::{CStr, CString};
use std::time::Instant;
fn j(p: *mut std::ffi::c_char) -> serde_json::Value {
    let v = serde_json::from_str(unsafe { CStr::from_ptr(p) }.to_str().unwrap()).unwrap();
    unsafe { rmanki_free(p) };
    v
}
fn c(s: &str) -> CString { CString::new(s).unwrap() }
fn main() {
    let a: Vec<String> = std::env::args().collect();
    let (mode, dir) = (a[1].as_str(), a[2].as_str());
    let decks: usize = a.get(3).and_then(|s| s.parse().ok()).unwrap_or(4000);
    let cards: usize = a.get(4).and_then(|s| s.parse().ok()).unwrap_or(54000);
    assert!(j(unsafe { rmanki_open(c(dir).as_ptr()) })["ok"] == true);
    if mode == "gen" {
        // 20 top-level groups x 10 subjects x (decks/200 - 1) leaves: names "G00::S0::L000"
        let leaf = (decks / 200).max(2) - 1;
        let mut ids = vec![];
        for g in 0..20 {
            for s in 0..10 {
                for l in 0..leaf {
                    let r = j(unsafe { rmanki_deck_create(c(&format!("G{g:02}::S{s}::L{l:03}")).as_ptr()) });
                    ids.push(r["deck_id"].as_i64().unwrap());
                }
            }
        }
        let t = Instant::now();
        for i in 0..cards {
            let r = j(unsafe { rmanki_note_add(ids[i % ids.len()], c("Basic").as_ptr(), c(&format!("[\"q {i}\",\"a {i}\"]")).as_ptr()) });
            assert!(r.get("error").is_none(), "{r}");
        }
        println!("generated {} leaf decks, {cards} cards in {:?}", ids.len(), t.elapsed());
    } else {
        for name in ["deck_tree", "sync_status", "notetypes", "backup_list"] {
            let t = Instant::now();
            let n = match name {
                "deck_tree" => j(rmanki_deck_tree()).to_string().len(),
                "sync_status" => j(rmanki_sync_status()).to_string().len(),
                "notetypes" => j(rmanki_notetypes()).to_string().len(),
                _ => j(rmanki_backup_list()).to_string().len(),
            };
            println!("{name}: {:?}, {n} bytes json", t.elapsed());
        }
        let t = Instant::now();
        let r = j(unsafe { rmanki_next_card_ex(0, 1) });
        println!("next_card(all): {:?} done={}", t.elapsed(), r["done"]);
    }
    j(rmanki_close());
}
