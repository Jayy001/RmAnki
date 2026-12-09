//! Regenerates ../tests/fixtures/sample.apkg (all content invented). Run: cargo test --test gen_fixture -- --ignored
use anki::collection::CollectionBuilder;
use anki::import_export::package::ExportAnkiPackageOptions;
use anki::prelude::*;

// 1x1 PNG
const PNG: &[u8] = &[
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 0x0d, 0x49, 0x48, 0x44, 0x52, 0, 0, 0, 1, 0, 0, 0, 1, 8, 6, 0, 0, 0,
    0x1f, 0x15, 0xc4, 0x89, 0, 0, 0, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0, 0x1f, 0, 0x05, 0, 1,
    0xff, 0x89, 0x99, 0x3d, 0x1d, 0, 0, 0, 0, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
];

#[test]
#[ignore]
fn generate() {
    let tmp = std::env::temp_dir().join("rmanki-fixture-gen");
    let _ = std::fs::remove_dir_all(&tmp);
    std::fs::create_dir_all(tmp.join("m")).unwrap();
    std::fs::write(tmp.join("m/moon pic.png"), PNG).unwrap();
    std::fs::write(tmp.join("m/star.png"), PNG).unwrap();
    std::fs::write(tmp.join("m/bell.mp3"), b"not really audio").unwrap();
    let mut col = CollectionBuilder::new(tmp.join("c.anki2")).set_media_paths(tmp.join("m"), tmp.join("m.db")).build().unwrap();
    let deck = col.get_or_create_normal_deck("Fixture::Sky").unwrap();
    let add = |col: &mut Collection, nt: &str, f: &[&str]| {
        let nt = col.get_notetype_by_name(nt).unwrap().unwrap();
        let mut n = nt.new_note();
        for (i, t) in f.iter().enumerate() {
            n.set_field(i, *t).unwrap();
        }
        col.add_note(&mut n, deck.id).unwrap();
    };
    add(&mut col, "Basic", &["What is the moon?", "A rock <img src=\"moon pic.png\">"]);
    add(&mut col, "Basic", &["Which star?", "<img src=\"star.png\"> Polaris"]);
    add(&mut col, "Cloze", &["The {{c1::sun}} is a {{c2::star}}.", ""]);
    add(&mut col, "Basic (and reversed card)", &["apple", "manzana"]);
    add(&mut col, "Basic", &["Ring the bell", "Ding [sound:bell.mp3]"]);
    add(&mut col, "Basic", &["Area of unit circle?", "\\(\\pi r^2\\) and \\[x=\\frac{1}{2}\\]"]);
    let mut nt = (*col.get_notetype_by_name("Basic").unwrap().unwrap()).clone();
    nt.id = NotetypeId(0);
    nt.name = "Fancy".into();
    nt.config.css = ".card { color: #123456; font-family: serif; } .big { font-size: 40px; }".into();
    col.add_notetype(&mut nt, false).unwrap();
    add(&mut col, "Fancy", &["<span class=\"big\">Styled</span>", "Answer"]);
    let out = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../tests/fixtures/sample.apkg");
    let opts = ExportAnkiPackageOptions { with_scheduling: false, with_deck_configs: false, with_media: true, legacy: false };
    let n = col.export_apkg(&out, opts, "", None).unwrap();
    assert_eq!(n, 7);
}
