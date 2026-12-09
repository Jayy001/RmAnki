use rmanki_core::*;
use serde_json::Value;
use std::ffi::{CStr, CString};
use std::sync::Mutex;

static LOCK: Mutex<()> = Mutex::new(()); // facade holds one global collection

fn j(p: *mut std::ffi::c_char) -> Value {
    let v: Value = serde_json::from_str(unsafe { CStr::from_ptr(p) }.to_str().unwrap()).unwrap();
    unsafe { rmanki_free(p) };
    assert!(v.get("error").is_none(), "{v}");
    v
}
fn open(d: &std::path::Path) -> Value {
    let c = CString::new(d.to_str().unwrap()).unwrap();
    j(unsafe { rmanki_open(c.as_ptr()) })
}
fn fixture() -> CString {
    CString::new(concat!(env!("CARGO_MANIFEST_DIR"), "/../tests/fixtures/sample.apkg")).unwrap()
}
/// Returns the Fixture::Sky node.
fn sky() -> Value {
    let t = j(rmanki_deck_tree());
    let f = &t["children"][0];
    assert_eq!(f["name"], "Fixture");
    f["children"][0].clone()
}
fn tmp(n: &str) -> std::path::PathBuf {
    let d = std::env::temp_dir().join(format!("rmanki-test-{n}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&d);
    d
}

#[test]
fn full_flow() {
    let _g = LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let dir = tmp("flow");
    open(&dir);
    let r = j(unsafe { rmanki_import(fixture().as_ptr()) });
    assert_eq!(r["new"], 7, "{r}");
    let sky_node = sky();
    assert_eq!(sky_node["name"], "Sky");
    assert_eq!(sky_node["total"], 9);
    assert_eq!(sky_node["new"], 9);
    let did = sky_node["id"].as_i64().unwrap();

    // review every card; collect rendered output
    let mut all = String::new();
    let mut seen = std::collections::HashSet::new();
    let mut first_id = 0;
    for i in 0..9 {
        let c = j(rmanki_next_card(did));
        assert_eq!(c["counts"]["new"], 9 - i, "{c}");
        let id = c["card_id"].as_i64().unwrap();
        assert!(seen.insert(id), "card repeated before answered");
        if i == 0 { first_id = id; assert_eq!(c["buttons"].as_array().unwrap().len(), 4, "{c}"); }
        all += &format!("{c}");
        j(rmanki_answer(id, 4, 1500));
    }
    assert_eq!(j(rmanki_next_card(did))["done"], true);
    assert!(first_id != 0);
    // Easy graduates each card to a review due in days: nothing is due today
    let s = sky();
    assert_eq!((s["new"].as_u64(), s["learn"].as_u64(), s["review"].as_u64()), (Some(0), Some(0), Some(0)), "{s}");
    assert_eq!(s["total"], 9);

    let media = dir.join("collection.media");
    assert!(media.join("moon pic.png").exists() && media.join("bell.mp3").exists());
    let m = media.to_str().unwrap();
    assert!(all.contains(&format!("src=\\\"{m}/moon pic.png\\\"")), "{all}");
    assert!(all.contains(&format!("src=\\\"{m}/star.png\\\"")));
    assert!(all.contains("rmanki-sound") && all.contains(&format!("{m}/bell.mp3")));
    assert!(all.contains("\\\\(\\\\pi r^2\\\\)"), "mathjax delimiters kept");
    assert!(all.contains("#123456"), "custom css");
    assert!(all.contains("class=\\\"cloze\\\"") || all.contains("[...]"));

    // persistence
    let before = sky();
    j(rmanki_close());
    open(&dir);
    assert_eq!(sky(), before);
    j(rmanki_close());
}

#[test]
fn queue_order_and_due_changes() {
    let _g = LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let dir = tmp("order");
    open(&dir);
    j(unsafe { rmanki_import(fixture().as_ptr()) });
    let did = sky()["id"].as_i64().unwrap();
    // new cards come in creation order: the first note's front is "What is the moon?"
    let c = j(rmanki_next_card(did));
    assert!(c["question_html"].as_str().unwrap().contains("What is the moon?"), "{c}");
    // Again keeps it in learning; Easy graduates it (new count drops either way, review stays 0 today)
    let id = c["card_id"].as_i64().unwrap();
    j(rmanki_answer(id, 4, 900));
    let c2 = j(rmanki_next_card(did));
    assert_ne!(c2["card_id"].as_i64().unwrap(), id);
    assert_eq!(c2["counts"]["new"], 8);
    j(rmanki_close());
}

#[test]
fn errors_not_crashes() {
    let _g = LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let v: Value = serde_json::from_str(unsafe { CStr::from_ptr(rmanki_deck_tree()) }.to_str().unwrap()).unwrap();
    assert!(v["error"].is_string());
    let p = CString::new("/nonexistent/x.apkg").unwrap();
    let dir = tmp("err");
    open(&dir);
    let v: Value = serde_json::from_str(unsafe { CStr::from_ptr(rmanki_import(p.as_ptr())) }.to_str().unwrap()).unwrap();
    assert!(v["error"].is_string());
    assert!(j_err(rmanki_answer(1, 9, 0)));
    j(rmanki_close());
}
fn j_err(p: *mut std::ffi::c_char) -> bool {
    let v: Value = serde_json::from_str(unsafe { CStr::from_ptr(p) }.to_str().unwrap()).unwrap();
    v["error"].is_string()
}
