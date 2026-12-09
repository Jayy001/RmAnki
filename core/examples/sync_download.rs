// Non-destructive download tool: logs in (creds from env RMANKI_USER/RMANKI_PASS, optional RMANKI_ENDPOINT), then performs ONLY
// a full download into a fresh empty collection dir (arg 1) plus media sync. Refuses a non-empty dir; never uploads.
use rmanki_core::*;
use std::ffi::{CStr, CString};
fn j(p: *mut std::ffi::c_char) -> serde_json::Value {
    let v = serde_json::from_str(unsafe { CStr::from_ptr(p) }.to_str().unwrap()).unwrap();
    unsafe { rmanki_free(p) };
    v
}
fn main() {
    let dir = std::env::args().nth(1).expect("dir");
    assert!(!std::path::Path::new(&dir).join("collection.anki2").exists(), "dir must be fresh");
    let c = |s: &str| CString::new(s).unwrap();
    assert!(j(unsafe { rmanki_open(c(&dir).as_ptr()) })["ok"] == true);
    let (u, p) = (std::env::var("RMANKI_USER").unwrap(), std::env::var("RMANKI_PASS").unwrap());
    let ep = std::env::var("RMANKI_ENDPOINT").unwrap_or_default();
    let l = j(unsafe { rmanki_sync_login(c(&u).as_ptr(), c(&p).as_ptr(), c(&ep).as_ptr()) });
    assert!(l["hkey"].is_string(), "login failed: {}", l["error"]);
    println!("login ok");
    let auth = c(&l.to_string());
    let done = std::sync::atomic::AtomicBool::new(false);
    let r = std::thread::scope(|s| {
        s.spawn(|| while !done.load(std::sync::atomic::Ordering::Relaxed) {
            eprintln!("progress {}", j(rmanki_sync_progress()));
            std::thread::sleep(std::time::Duration::from_secs(2));
        });
        let r = j(unsafe { rmanki_sync_full(auth.as_ptr(), 0) }); // 0 = download only
        done.store(true, std::sync::atomic::Ordering::Relaxed);
        r
    });
    println!("full download: {}", r.to_string().chars().take(300).collect::<String>());
    let t = j(rmanki_deck_tree());
    fn walk(n: &serde_json::Value, d: usize) { for c in n["children"].as_array().unwrap() {
        println!("{}deck '{}' id={} total={} new={} learn={} review={}", " ".repeat(d), c["full_name"].as_str().unwrap_or(""), c["id"], c["total"], c["new"], c["learn"], c["review"]); walk(c, d + 1); } }
    walk(&t, 0);
    let n = std::fs::read_dir(std::path::Path::new(&dir).join("collection.media")).map(|r| r.count()).unwrap_or(0);
    println!("media files on disk: {n}");
    j(rmanki_close());
}
