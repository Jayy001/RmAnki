//! Regenerates ../tests/fixtures/demo.apkg from ../tests/fixtures/demo-media (all content invented).
//! Run: python3 tools/make-demo-images.py && cargo test --test gen_demo -- --ignored
use anki::collection::CollectionBuilder;
use anki::import_export::package::ExportAnkiPackageOptions;
use anki::prelude::*;

#[test]
#[ignore]
fn generate() {
    let root = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../tests/fixtures");
    let tmp = std::env::temp_dir().join("rmanki-demo-gen");
    let _ = std::fs::remove_dir_all(&tmp);
    std::fs::create_dir_all(tmp.join("m")).unwrap();
    for e in std::fs::read_dir(root.join("demo-media")).unwrap() {
        let p = e.unwrap().path();
        std::fs::copy(&p, tmp.join("m").join(p.file_name().unwrap())).unwrap();
    }
    std::fs::write(tmp.join("m/chime.mp3"), b"not really audio").unwrap();
    let mut col = CollectionBuilder::new(tmp.join("c.anki2")).set_media_paths(tmp.join("m"), tmp.join("m.db")).build().unwrap();

    let mut fancy = (*col.get_notetype_by_name("Basic").unwrap().unwrap()).clone();
    fancy.id = NotetypeId(0);
    fancy.name = "Demo Styled".into();
    fancy.config.css = ".card { font-family: serif; font-size: 34px; text-align: left; color: #1a1a1a; background: #fafafa; }
        .term { font-size: 56px; font-weight: bold; border-bottom: 4px solid #333; }
        .hint { color: #666; font-style: italic; } table { border-collapse: collapse; } td, th { border: 2px solid #333; padding: 8px 16px; }".into();
    col.add_notetype(&mut fancy, false).unwrap();

    let mut n = 0;
    let mut add = |col: &mut Collection, deck: &str, nt: &str, f: &[&str]| {
        let d = col.get_or_create_normal_deck(deck).unwrap();
        let nt = col.get_notetype_by_name(nt).unwrap().unwrap();
        let mut note = nt.new_note();
        for (i, t) in f.iter().enumerate() {
            note.set_field(i, *t).unwrap();
        }
        col.add_note(&mut note, d.id).unwrap();
        n += 1;
    };
    let img = "Demo::Images";
    add(&mut col, img, "Basic", &["Which planet is the largest in this picture?<br><img src=\"planets.png\">", "Jupiter, by a wide margin"]);
    add(&mut col, img, "Basic", &["Which day had the highest value?", "Thursday (9)<br><img src=\"bar chart.png\">"]);
    add(&mut col, img, "Basic", &["How many hues are in the colour wheel?<br><img src=\"wheel.png\">", "72 slices of 5 degrees = a full 360"]);
    add(&mut col, img, "Basic", &["Describe this scene.<br><img src=\"sunset.jpg\">", "A sunset over a mountain range (big 1400x900 JPEG, to test scaling)"]);
    add(&mut col, img, "Basic", &["Name the four parts in the diagram.<br><img src=\"diagram.png\">", "Heart, Lungs, Body, Brain"]);
    add(&mut col, img, "Basic", &["Two small images inline: <img src=\"coin.png\"> and <img src=\"coin.png\"> how many coins?", "Two <img src=\"coin.png\">&nbsp;<img src=\"coin.png\">"]);
    add(&mut col, img, "Cloze", &["The {{c1::largest}} planet shown is {{c2::Jupiter}}.<br><img src=\"planets.png\">", ""]);
    let txt = "Demo::Text";
    add(&mut col, txt, "Demo Styled", &["<div class=\"term\">Photosynthesis</div><div class=\"hint\">hint: plants</div>", "Turning light, water and CO<sub>2</sub> into sugar and O<sub>2</sub>."]);
    add(&mut col, txt, "Demo Styled", &["Compare the two:", "<table><tr><th></th><th>Cat</th><th>Dog</th></tr><tr><td>Legs</td><td>4</td><td>4</td></tr><tr><td>Sound</td><td>meow</td><td>woof</td></tr></table>"]);
    add(&mut col, txt, "Demo Styled", &["Order the steps of making tea.", "<ol><li>Boil water</li><li>Add tea<ul><li>loose leaf</li><li>or a bag</li></ul></li><li>Wait 3 minutes</li><li>Remove the tea</li></ol>"]);
    add(&mut col, txt, "Basic (and reversed card)", &["cat", "gato"]);
    add(&mut col, txt, "Basic (and reversed card)", &["thank you", "gracias"]);
    add(&mut col, txt, "Basic", &["Play the chime", "Ding [sound:chime.mp3] (audio is not played on this device)"]);
    add(&mut col, txt, "Cloze", &["{{c1::Paris}} is the capital of {{c2::France}}, on the river {{c3::Seine}}.", ""]);
    let math = "Demo::Math";
    add(&mut col, math, "Basic", &["Area of a circle with radius r?", "\\(A=\\pi r^2\\)"]);
    add(&mut col, math, "Basic", &["Quadratic formula?", "\\[x=\\frac{-b\\pm\\sqrt{b^2-4ac}}{2a}\\]"]);
    add(&mut col, math, "Basic", &["Euler's identity?", "\\(e^{i\\pi}+1=0\\)"]);
    add(&mut col, math, "Basic", &["Sum of the first n integers?", "\\[\\sum_{k=1}^{n}k=\\frac{n(n+1)}{2}\\]"]);
    let edge = "Demo::EdgeCases";
    add(&mut col, edge, "Basic", &["Card with a script (should show a notice)", "Visible text <script>document.write('hidden')</script> after the script"]);
    add(&mut col, edge, "Basic", &["Missing image", "Answer <img src=\"does-not-exist.png\"> after a missing image"]);
    add(&mut col, edge, "Basic", &["A very long answer", &"Lorem ipsum dolor sit amet, consectetur adipiscing elit. ".repeat(40)]);
    add(&mut col, edge, "Basic", &["Unicode: 日本語 العربية Ελληνικά emoji 🙂", "Right-to-left: مرحبا بالعالم"]);

    let io = "Demo::Occlusion";
    col.add_image_occlusion_notetype().unwrap();
    let r = |l: f32, t: f32, w: f32, h: f32| format!("image-occlusion:rect:left={l}:top={t}:width={w}:height={h}");
    let (barn, mill, lake, orch) = (r(0.075, 0.12, 0.25, 0.24), r(0.4125, 0.14, 0.25, 0.22), r(0.7, 0.52, 0.2375, 0.3), r(0.1, 0.6, 0.2875, 0.26));
    // hide all, guess one (oi=1): two cards; hide one: three cards; one with an ellipse (needs scripting fallback)
    add(&mut col, io, "Image Occlusion", &[&format!("{{{{c1::{barn}:oi=1}}}}{{{{c2::{mill}:oi=1}}}}"), "<img src=\"farm-map.png\">", "Farm map: hide all", "Barn and mill", ""]);
    add(&mut col, io, "Image Occlusion", &[&format!("{{{{c1::{lake}}}}}{{{{c2::{orch}}}}}{{{{c3::{barn}}}}}"), "<img src=\"farm-map.png\">", "Farm map: hide one", "", ""]);
    add(&mut col, io, "Image Occlusion", &["{{c1::image-occlusion:ellipse:left=0.45:top=0.58:rx=0.06:ry=0.1}}", "<img src=\"farm-map.png\">", "Farm map: ellipse", "", ""]);

    let opts = ExportAnkiPackageOptions { with_scheduling: false, with_deck_configs: false, with_media: true, legacy: false };
    let out = root.join("demo.apkg");
    let exported = col.export_apkg(&out, opts, "", None).unwrap();
    assert_eq!(exported, n);
    // dump every card (relative media paths) for tools/render-eval/golden.sh
    let mut dump = vec![];
    for cid in col.search_cards("", anki::search::SortMode::NoOrder).unwrap() {
        let o = col.render_existing_card(cid, false, false).unwrap();
        dump.push(serde_json::json!({"id": cid.0, "q": o.question(), "a": o.answer(), "css": o.css}));
    }
    std::fs::write(root.join("demo-cards.json"), serde_json::to_string_pretty(&dump).unwrap()).unwrap();
}
