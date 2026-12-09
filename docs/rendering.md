# WP5 rendering evaluation (litehtml vs QTextDocument, math)

Harness: `tools/render-eval/` (Qt 6.12 host build; `./run.sh` renders `cards/*.html` with both engines into `out/`; `sheet1.png` and `sheet2.png` show QTextDocument on the left, litehtml on the right). Cards are invented, 1620x2160 canvas with 60 px padding, headless (`QT_QPA_PLATFORM=offscreen`). Build: `cmake -S . -B build && cmake --build build` (vendors litehtml, MicroTeX, tinyxml2 under `vendor/`, all shallow git clones).

## Licences (AGPL compatibility)
| component | licence | note |
|---|---|---|
| litehtml (+ bundled gumbo) | BSD-3-Clause (litehtml); gumbo is Apache-2.0 | compatible with AGPL-3.0 (one-way). Keep the notices in binary distributions. |
| MicroTeX code | MIT | compatible. |
| MicroTeX fonts (`res/fonts`, 272 KB of TTF used) | Knuth licence (CM), AMS/OFL-style (euler, msam, msbm), see `res/fonts/licences/` | redistributable, but the Knuth licence requires renamed fonts if modified. Do not modify the fonts. Not copyleft. |
| tinyxml2 (MicroTeX dep) | zlib | compatible. |

## Support matrix (verified by rendering `cards/`)
| feature | QTextDocument (today) | litehtml + QPainter container |
|---|---|---|
| bold/italic/underline, h1-h3, br, hr | ok; `text-align:center` on a div works, spacing is looser | ok, tighter and closer to browser output |
| images, `max-width:100%` | works but image is baseline-aligned inside the line, block images share the line with the preceding text (card 02 shows "Identify the diagram:" glued to the image) | correct block flow, inline image ok |
| cloze `{{c1::x}}` | needs preprocessing (both engines use the same regex; real cards arrive already rendered by rslib as `<span class="cloze">`) | same |
| tables | ignores `width:100%` from card CSS, narrow table, colspan ok | full width, colspan ok, borders ok |
| custom CSS colours, background, border, border-radius, padding, `display:flex`, letter-spacing, text-transform, small-caps | colours on text only; no body/box background, no border/radius, flex collapses to stacked blocks, `text-transform` ignored | background, border, radius (uniform), flex columns, text-transform all work; `font-variant:small-caps` not shown, letter-spacing ignored (container does not apply it) |
| nested lists | same disc at every depth, large vertical gaps | disc, circle, square per depth (container draws them); ordered numbering right |
| `@font-face`, web fonts | not supported | not supported by litehtml; container maps `font-family` to installed Qt fonts only. Needs our own loader (QFontDatabase::addApplicationFont on media files) if wanted. Not implemented in the harness. |
| gradients, box-shadow, opacity | no | hooks exist in the container API; left unimplemented in the harness (draw_* no-ops) |
| `\(x\)` / `\[x\]` | prototype strips it (card shows blank) | raw TeX by default; with MicroTeX renders as images, see below |
| `[sound:x.mp3]` | prototype leaves the marker as text | both: preprocessing replaces it with a small bordered "audio" label (done in the harness; same code can feed either engine) |
| JS (`<script>`, `<canvas>`) | script stripped, no execution | same: litehtml never executes JS (`<script>` ignored) |

Visual verdict: litehtml is clearly closer to what a browser shows for card 04 (table), 05 (CSS), 06 (lists) and 02 (images); parity on 01 and 03. Known litehtml gaps seen: no small-caps, letter-spacing; the harness container only approximates rounded borders and skips gradients.

## Timings and memory (host x86_64, Release, single card per process, 1620 wide)
Layout = parse + CSS + layout (+ image load), paint = QPainter into a 1620x2160 grayscale image. Includes first font construction, which dominates (about 10 ms).

| card | QTextDocument layout / paint ms | litehtml layout / paint ms | peak RSS KB (qt / lh) |
|---|---|---|---|
| 01 basic | 14.4 / 1.3 | 14.0 / 0.7 | 40.4k / 42.5k |
| 02 image | 12.3 / 0.5 | 13.3 / 0.7 | 40.8k / 42.9k |
| 03 cloze | 11.0 / 0.7 | 11.7 / 0.7 | 40.0k / 41.5k |
| 04 table | 15.8 / 0.7 | 15.2 / 0.5 | 42.3k / 44.6k |
| 05 css | 13.9 / 0.7 | 13.1 / 1.5 | 39.5k / 42.1k |
| 06 lists | 10.2 / 0.4 | 10.9 / 0.4 | 39.1k / 41.4k |
| 07 math | 10.1 / 0.2 | 3.1 / 0.5 (+9.9 MicroTeX, 3 formulas incl. one-time init) | 38.9k / 42.2k |
| 08 sound/js | 14.5 / 0.5 | 15.4 / 1.4 | 40.8k / 43.3k |

Process baseline (QGuiApplication alone) is about 38 MB; litehtml adds about 1.5 to 2.5 MB over QTextDocument (differences in the table above). Both engines are within noise of each other on layout time. Not measured on the device: no device access. The aarch64 binary was run under the SDK's `qemu-aarch64` (see below); its timings (1.3 s layout for litehtml card 01, 32 s for QTextDocument card 01) are emulation plus first-run font cache and mean nothing for the device.

## Math: MicroTeX
- Built and linked from source with Qt6 `Gui` (its `platform/qt` backend) plus vendored tinyxml2; no other deps (the upstream CMake wants pkg-config tinyxml2 and Widgets; `tools/render-eval/CMakeLists.txt` compiles the sources directly instead).
- Works from `\(...\)` and `\[...\]`: rewritten to `<img>` (rendered to an ARGB QImage at the right pixel size) before litehtml parsing. Result (card 07): `x^2+y^2=z^2`, `e^{i pi}+1=0`, display `\int_0^1 x^2 dx = 1/3` all render in Computer Modern. About 10 ms for the 3-formula card including one-time init (host); not split further.
- Needs two local fixes, kept in `tools/render-eval/microtex-qt-text.patch` (vendor clone is patched in place):
  1. Its Qt backend draws glyphs as 1 pt text under a ~50x painter scale; Qt renders nothing at that size. Patch draws glyph outlines via `QPainterPath::addText` at 100x. This also fixes non-uniform scales (radicals).
  2. MicroTeX under-reports ascent of scripts, so the image needs a margin (done in `mathimg.h`, 16 px).
- Font files are located by a relative path `res/fonts/...` regardless of `LaTeX::init(path)`; the process cwd must contain `res/`, or the QFile path fails and glyphs fall back to the default font. On device: ship `res/` (fonts 272 KB used; whole dir 512 KB) and `chdir` before init, or patch `RES_BASE` use.
- Remaining quality issues: integral limits slightly overlap the glyph; inline baseline alignment off by a few px. Acceptable for review; unresolved.
- Alternatives not tried: a KaTeX-to-SVG pipeline needs JS (no). Not evaluated further.

## Cross-compile (aarch64, SDK 5.6.75 at `~/Tools/remarkable-toolchain`)
`tools/render-eval/build-aarch64.sh` sources the env script, unsets `CFLAGS/CXXFLAGS/LDFLAGS/CPPFLAGS` (as in `docs/build-notes.md`), and uses the SDK's `OEToolchainConfig.cmake`. Result: litehtml, gumbo, tinyxml2, MicroTeX and the harness all build with no source changes except disabling litehtml's `LITEHTML_ENABLE_LINT` (it runs host clang-tidy against the target headers and fails). The SDK ships Qt 6.8.2 Gui and the `offscreen` platform plugin.
- `file`: ELF aarch64. Stripped harness 4.2 MB (Qt not included). Static libs: litehtml 7.6 MB, MicroTeX 5.9 MB (unstripped, with debug info).
- Needed: libQt6Gui/Core, libstdc++, libm, libgcc_s, libc; highest glibc symbol GLIBC_2.38 (the SDK sysroot provides it; the device's actual glibc not checked).
- Verified by running: the aarch64 binary executes under `qemu-aarch64 -L sysroot` with the sysroot's offscreen plugin and renders cards 01 and 07; the card 07 litehtml PNG differs from the host PNG in 10 pixels of 3.5 M. Not run on a real device.
- Note: the SDK Qt is a 6.8.2, host is 6.12.1; the rendering matches, so no API gap was hit.

## Recommendation
Use litehtml with a QPainter container for card HTML, and MicroTeX for math, behind a `CardRenderer` that produces a layout (height) for a width and draws into a QPainter, so `HtmlView` keeps its interface (`render(width)`, `draw`, `drawScaled`).
1. litehtml is faster to integrate than expected (about 300 lines of container, see `main.cpp`) and fixes the visible QTextDocument problems (tables, boxes, lists, block images). Cost: about 2 MB RSS more than QTextDocument on host; harness binary 4.2 MB stripped aarch64 including both libs.
2. Keep the existing preprocessing (script strip, TTS strip, `[sound:]` label) as a pre-pass. Replace math stripping with MicroTeX rewrite.
3. MicroTeX is usable but needs the patch, the `res/` fonts shipped and cwd/`RES_BASE` handled; cache rendered formula images per (tex, size).
4. Gaps to finish in the container before shipping: `@font-face` (load media fonts into QFontDatabase and map by family name), letter-spacing, small-caps, gradients/shadows (optional), proper per-corner border radii, dark/black-white colour reduction for e-ink (convert colours to gray, ensure contrast).
5. Do not run a golden-image test on exact pixels across hosts (font hinting differs); use the fixtures plus a tolerance (the same binary gave 10 differing pixels between x86_64 and qemu aarch64 here).

## Fallback design for unsupported cards
Design notes for cards the engine cannot run (the detection is no longer shown to the user):
- JS: any `<script` (with non-empty body or `src`), `<canvas`, inline event handlers (`on[a-z]+=`), or `<iframe`/`<video`. litehtml ignores them silently, so detection is only needed to tell the user.
- Image occlusion: note type with the stock IO template, which wraps the image in `<div id="image-occlusion-container">` plus `<canvas id="image-occlusion-canvas">` and runs `anki.imageOcclusion.setup()` (verified in `vendor/anki/rslib/src/image_occlusion/notetype.rs`). The mask shapes are cloze text of the form `{{c1::image-occlusion:rect:left=10:top=20:width=30:height=40}}` (verified in `rslib/src/cloze.rs` tests; percentages of image size, also `ellipse`, `polygon`, `text`).
Behaviour, in order:
1. If the card is IO and only `rect` shapes exist: native rendering without JS. Draw the image, overlay opaque rectangles for the active cloze ordinal on the question and outline on the answer. This is deterministic and needs about 80 lines; it covers the common case. (Not implemented here: design only.)
2. Otherwise (JS cards, non-rect occlusion): render the HTML as usual, silently. Scripts never run (litehtml ignores them; `<script>`, `<canvas>`, `<iframe>` are stripped); a non-rect occlusion card shows the plain image. No banner: it only repeated itself on every card side and said nothing the user could act on.
3. Never crash or hide the card: the rating buttons always work.
Audio: replace `[sound:x]` and `[anki:play:...]` with a small "audio" label (done in the harness); TTS tags are stripped.

## Reproduce
    cd tools/render-eval
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j8
    ./run.sh                      # PNGs in out/, one timing line per run on stdout
    ./build-aarch64.sh            # cross build; run with qemu-aarch64 -L $SDKTARGETSYSROOT, QT_PLUGIN_PATH=$SDKTARGETSYSROOT/usr/lib/plugins

## WP16/WP21 + card CSS (ui/htmlview.*)
**API**: `HtmlView::setMediaDir(dir)` then `setHtml(html, css)`. `css` is next_card's `css`. The html is wrapped in `<div class="card">`, preceded by `<style>.card{text-align:center}` + the notetype css, so card css wins over the built-in defaults and can set text-align, font-family, background, colours, `.cls` rules, tables, lists. Every `NNpx` in the card css is multiplied by 2.6 (`CSS_SCALE`): Anki css is written for a 20 px card font, the screen body is 52 px. Inline `style="..px"` in field html is not scaled.
- `@font-face { font-family:X; src:url(f.ttf) }`: file read from the media dir, registered with `QFontDatabase::addApplicationFontFromData`, family mapped via `QtContainer::fontAlias`. Rule removed from css; `@import` removed. Only local ttf/otf (woff/woff2 usually fail to load, then the fallback family is used). Not yet verified with a real font file (no font in fixtures).
- Still unsupported by litehtml/container: gradients and box-shadow (container hooks are no-ops), `opacity`, `letter-spacing`, `font-variant:small-caps`, per-corner border radii (uniform approximation), CSS transforms/animations, `position:fixed`, `@media` features other than width/height/colour, `:hover`, web fonts from URLs. `.card{background}` paints only the card div box (content height), not the screen frame.
- Verified: `docs/` fixture `Demo Styled` (serif, left aligned, `.term` 56 px bold with bottom border, `.hint` grey italic, tables with borders, `#fafafa` background) renders as written (`tools/render-eval/out/golden/08.png`, `09.png`, `10.png`).

**Image occlusion (native, rect only)**: detects `<div id="image-occlusion-container">`, reads mask divs (`class="cloze"` active on the question, `cloze-highlight` active on the answer, `cloze-inactive`; `data-left/top/width/height` are fractions of the image; `data-occludeInactive="1"` = "hide all, guess one"), composites a QImage at the image's natural size and shows it as one `<img>` (scaled to the width). Question: active mask opaque `#ff8e8e` with "?", inactive masks `#ffeba2` only in hide-all mode, none in hide-one. Answer (detected by `id="toggle"`): active mask removed and outlined in red/white, inactive as on the question. The script, canvas, hidden mask div and "Toggle Masks" button are dropped. Any non-rect shape (ellipse/polygon/text): the image is shown plain, silently. Fixtures: 3 IO notes (hide all, hide one, ellipse) on `farm-map.png`, deck `Demo::Occlusion`. Checked in `golden/27..32.png`.
**Audio**: `[sound:x]`, rslib's `rmanki-sound` span, `<audio>`/`<video>` (src or `<source>`) become an outlined pill "♪ x.mp3", no playback.
**Missing image**: the container draws a dashed-cross box with the file name instead of nothing.

## Golden images
`tools/render-eval/golden.sh [build]` renders every card of `tests/fixtures/demo-cards.json` (question over answer, through `HtmlView`, offscreen) into `tools/render-eval/out/golden/NN.png`. The JSON is written by `core/tests/gen_demo.rs` together with `demo.apkg` (`cargo test --release --test gen_demo -- --ignored`, with the env vars from `scripts/test-core.sh`). Eyeball them; no pixel comparison (see item 5 above). `render-eval hv` is the harness mode (env `HV_ANSWER`, `HV_CSS`, `HV_MEDIA`).

## Card simplifier (Settings > Simplify cards, default on)
Code: `ui/simplify.h/.cpp` (pure string functions), called from `HtmlView::setHtml(html, css, ctx)`; `Renderer::applyCardViews()` builds the context (deck full name, note tags from core ABI 6 `tags`, and for the answer side the question HTML). It runs at render time only, so the stored collection and what Anki desktop shows are never modified. Setting: `simplify` in `ui.json` (global; per-deck/notetype switch not implemented, the global toggle is enough).

Why cards looked doubled (confirmed on a real collection whose notetype is an Anki "Prettify" style template): the back template is `<div class="prettify-flashcard prettify-side-front"><div class="prettify-deck">{{Deck}}</div><div class="prettify-field">{{Front}}{{tts ...}}<hr class="prettify-divider prettify-divider--answer">{{Back}}</div>{{#Tags}}<div class="prettify-tags">{{clickable:Tags}}</div>{{/Tags}}</div>` plus three `<script>` blocks. The divider is `<hr class=...>` WITHOUT `id=answer`, so the app (which shows question box and answer box one under the other and cuts at `<hr id=answer>`) found no split and showed the whole card a second time. `{{Deck}}` is the card\'s full deck name (the script that would turn it into "A / B" does not run), `{{clickable:Tags}}` is the plain tag text, and the double frame is the notetype CSS: `.card{background:#cfd6d8;padding}` around `.prettify-flashcard{border,box-shadow,border-radius,background,max-width}` inside the app\'s own card frame. The scripts were what triggered the old banner, once per box.

Rules, in order (`rules()` in `simplify.cpp`; each is a public function covered by `ui/simplify_test.cpp`):
| rule | what it does |
|---|---|
| `dedupe-question` (answer only) | keeps only what follows `<hr id=answer>`; else drops a literal question prefix; else, if the answer has any `<hr>` (Prettify style), drops the question's blocks before it; else, for short questions (3 text blocks or fewer), drops the answer's leading blocks that equal the question's in order. It deliberately does not drop "any block seen in the question": MCQ question html holds explanations that its CSS hides, and the answer must keep them. Never reduces an answer to nothing. |
| `drop-noise-blocks` | removes blocks (text between div/p/h1-6/br/hr) that are: the deck's full name or `Deck::...`; a bare `A::B::C` path (capitalised parts, so `std::vector` stays); a tag line (every word is one of the note's tags); a generic label (`Front`, `Back`, `Question`, `Answer`, with or without a colon; a card that is only "Back" is left alone). Blocks with images, tables, lists, audio chips, cloze spans or `\(` math are never dropped. |
| `tidy` | removes empty div/p/span/heading/inline elements, collapses runs of `<br>` to one, trims leading/trailing breaks. |
| `inline-colours` | applies the colour rules to `style="..."` attributes. |
| `css-flatten-recolour` (notetype css) | on container selectors (`html`, `body`, any class or id containing `card`, `container`, `wrapper` or `frame`, plus `.content` and `#qa`) removes border, box-shadow, outline, padding, margin, width, min/max-width and light, tinted or image backgrounds; text styling stays. A deliberately dark container background (luminance < 0.15) is kept, and then light text is left alone. Colours: near-white backgrounds (luminance >= 0.85) become white; grey text lighter than dark becomes `#222`; coloured text keeps its hue but is darkened to at least 4.5:1 contrast against white; when text and background are both set the pair is moved to 4.5:1 (pastel on pastel fixed). |
Kept untouched: images, cloze highlights, tables, lists, MathJax/`\(..\)`, audio chips.

Known limits: the rules work on text between block tags, so a template that puts deck path, front and tags in one `<div>` separated by `<span>`s is not split; class names other than the container list are not flattened; border/padding on inner elements (`.term{border-bottom}`) is kept on purpose.

Tests: `sh scripts/test-ui-emu.sh simplify` (unit tests, golden before/after of 5 invented cards into `docs/simplify-shots/`, curated pair `docs/screenshots/simplify-before.png` / `simplify-after.png`). Manual: `tools/render-eval/simplify-golden.sh`; the `hv` harness mode takes `HV_SIMPLIFY=1 HV_DECK=.. HV_TAGS=..`.
