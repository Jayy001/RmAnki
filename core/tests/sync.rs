// Sync / colpkg / progress tests against a LOCAL throwaway server (examples/syncserver, anki's SimpleServer).
use anki::backend::init_backend;
use prost::Message;
use rmanki_core::*;
use serde_json::Value;
use std::ffi::{CStr, CString};
use std::process::{Child, Command};
use std::sync::Mutex;

static LOCK: Mutex<()> = Mutex::new(());
fn r(p: *mut std::ffi::c_char) -> Value {
    let v = serde_json::from_str(unsafe { CStr::from_ptr(p) }.to_str().unwrap()).unwrap();
    unsafe { rmanki_free(p) };
    v
}
fn j(p: *mut std::ffi::c_char) -> Value {
    let v = r(p);
    assert!(v.get("error").is_none(), "{v}");
    v
}
fn c(s: &str) -> CString { CString::new(s).unwrap() }
fn open(d: &std::path::Path) { j(unsafe { rmanki_open(c(d.to_str().unwrap()).as_ptr()) }); }
fn tmp(n: &str) -> std::path::PathBuf {
    let d = std::env::temp_dir().join(format!("rmanki-sync-{n}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&d);
    d
}
fn fixture() -> CString { c(concat!(env!("CARGO_MANIFEST_DIR"), "/../tests/fixtures/sample.apkg")) }
fn sky(t: &Value) -> Value { t["children"][0]["children"][0].clone() }

struct Server(Child, String);
impl Drop for Server { fn drop(&mut self) { let _ = self.0.kill(); let _ = self.0.wait(); } }
fn server(base: &std::path::Path) -> Server {
    let port = std::net::TcpListener::bind("127.0.0.1:0").unwrap().local_addr().unwrap().port();
    let exe = std::env::current_exe().unwrap().parent().unwrap().parent().unwrap().join("examples/syncserver");
    let ch = Command::new(exe).env("SYNC_USER1", "tester:throwaway-pw").env("SYNC_HOST", "127.0.0.1")
        .env("SYNC_PORT", port.to_string()).env("SYNC_BASE", base).spawn().expect("build examples first: cargo build --examples");
    for _ in 0..100 {
        if std::net::TcpStream::connect(("127.0.0.1", port)).is_ok() { break; }
        std::thread::sleep(std::time::Duration::from_millis(100));
    }
    Server(ch, format!("http://127.0.0.1:{port}/"))
}
fn login(ep: &str) -> CString {
    let l = j(unsafe { rmanki_sync_login(c("tester").as_ptr(), c("throwaway-pw").as_ptr(), c(ep).as_ptr()) });
    assert!(!l.to_string().contains("throwaway-pw"), "password must not be returned");
    assert_eq!(l["endpoint"], ep);
    c(&l.to_string())
}

#[test]
fn sync_round_trip() {
    let _g = LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let sv = server(&tmp("srv"));
    let bad = r(unsafe { rmanki_sync_login(c("tester").as_ptr(), c("wrong").as_ptr(), c(&sv.1).as_ptr()) });
    assert!(bad["error"].is_string(), "{bad}");
    let auth = login(&sv.1);
    let (da, db) = (tmp("a"), tmp("b"));

    // A: has the fixture, server is empty -> must ask for an explicit upload, changing nothing
    open(&da);
    j(unsafe { rmanki_import(fixture().as_ptr()) });
    let s = j(unsafe { rmanki_sync(auth.as_ptr()) });
    assert_eq!((s["ok"].clone(), s["required"].clone()), (false.into(), "full_upload".into()), "{s}");
    assert!(r(unsafe { rmanki_sync_full(auth.as_ptr(), 0) })["error"].is_string(), "download must be refused when server is empty");
    j(unsafe { rmanki_sync_full(auth.as_ptr(), 1) });
    j(rmanki_close());

    // B: fresh collection -> automatic full download incl. media
    open(&db);
    let s = j(unsafe { rmanki_sync(auth.as_ptr()) });
    assert_eq!(s["required"], "full_download", "{s}");
    let t = j(rmanki_deck_tree());
    assert_eq!(sky(&t)["total"], 9);
    assert_eq!(sky(&t)["full_name"], "Fixture::Sky");
    assert_eq!(t["studied_today"], 0);
    assert!(db.join("collection.media/moon pic.png").exists() && db.join("collection.media/bell.mp3").exists());

    // B reviews offline, then syncs (normal)
    let did = sky(&t)["id"].as_i64().unwrap();
    let card = j(rmanki_next_card(did));
    j(rmanki_answer(card["card_id"].as_i64().unwrap(), 3, 800));
    assert_eq!(j(rmanki_deck_tree())["studied_today"], 1);
    let s = j(unsafe { rmanki_sync(auth.as_ptr()) });
    assert_eq!((s["ok"].clone(), s["required"].clone()), (true.into(), "none".into()), "{s}"); // "none" = nothing left to do after the sync
    assert_eq!(j(unsafe { rmanki_sync(auth.as_ptr()) })["required"], "none");
    j(rmanki_close());

    // A syncs and sees B's review
    open(&da);
    let s = j(unsafe { rmanki_sync(auth.as_ptr()) });
    assert_eq!(s["ok"], true, "{s}");
    let t = j(rmanki_deck_tree());
    assert_eq!(sky(&t)["new"], 8, "{t}");
    assert_eq!(t["studied_today"], 1);
    assert_eq!(j(rmanki_sync_progress())["kind"].is_string(), true);
    j(rmanki_sync_abort()); // no sync running: harmless
    j(rmanki_close());
}

#[test]
fn colpkg_and_import_ids() {
    let _g = LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let (da, db) = (tmp("ca"), tmp("cb"));
    open(&da);
    let i = j(unsafe { rmanki_import(fixture().as_ptr()) });
    assert!(i["deck_id"].is_i64() && i["deck_ids"].as_array().unwrap().len() >= 2, "{i}");
    let i2 = j(unsafe { rmanki_import(fixture().as_ptr()) }); // second import creates no new decks
    assert!(i2["deck_id"].is_null() && i2["deck_ids"].as_array().unwrap().is_empty(), "{i2}");
    j(rmanki_close());

    // export a .colpkg with a throwaway backend (the facade has no export)
    let b = init_backend(&anki_proto::backend::BackendInit { preferred_langs: vec!["en".into()], ..Default::default() }.encode_to_vec()).unwrap();
    let col = da.join("collection.anki2");
    let open_req = anki_proto::collection::OpenCollectionRequest { collection_path: col.to_str().unwrap().into(),
        media_folder_path: da.join("collection.media").to_str().unwrap().into(), media_db_path: da.join("collection.media.db2").to_str().unwrap().into() };
    b.run_service_method(3, 0, &open_req.encode_to_vec()).unwrap();
    let pkg = da.join("out.colpkg");
    let ex = anki_proto::import_export::ExportCollectionPackageRequest { out_path: pkg.to_str().unwrap().into(), include_media: true, legacy: false };
    b.run_service_method(39, 1, &ex.encode_to_vec()).unwrap();

    open(&db);
    let v = j(unsafe { rmanki_import(c(pkg.to_str().unwrap()).as_ptr()) });
    assert_eq!(v["colpkg"], true);
    assert_eq!(sky(&j(rmanki_deck_tree()))["total"], 9);
    assert!(db.join("collection.media/moon pic.png").exists());
    assert_eq!(r(rmanki_import_progress())["kind"].is_string(), true);
    j(rmanki_close());
}
