// Unit tests for ui/simplify.* (invented cards only). Exit code 0 = all pass. Run by scripts/test-ui-emu.sh (scenario "simplify").
#include "simplify.h"
#include <QCoreApplication>
#include <cstdio>
using namespace simplify;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    Ctx c; c.deck = "Anatomy::Roots"; c.tags = {"combining_form", "anatomy"};
    // rule: deck path / tag line / labels dropped, content kept
    const QString q = "<div class=\"card-container\"><div class=\"deck\">Anatomy::Roots::Heart and vessels</div><div>Front</div><div class=\"f\">Cardi/o-</div><div class=\"tags\">combining_form anatomy</div></div>";
    const QString sq = html(q, c);
    CHECK(sq.contains("Cardi/o-")); CHECK(!sq.contains("Skin, hair")); CHECK(!sq.contains("combining_form")); CHECK(!sq.contains(">Front<"));
    CHECK(isNoiseText("Anatomy::Roots", c)); CHECK(isNoiseText("A::B::C", c)); CHECK(!isNoiseText("std::vector", c));
    CHECK(isNoiseText("Answer:", c)); CHECK(!isNoiseText("A", c)); CHECK(html("<div>Back</div>", c).contains("Back")); CHECK(!isNoiseText("Answering machines", c));
    CHECK(isNoiseText("anatomy combining_form", c)); CHECK(!isNoiseText("anatomy of the heart", c));
    // rule: answer repeats the question -> shown once
    c.answer = true; c.question = q;
    const QString a = "<div class=\"card-container\"><div class=\"deck\">Anatomy::Roots::Heart and vessels</div><div class=\"f\">Cardi/o-</div><div><b>Definition:</b> shield-shaped</div><div class=\"tags\">combining_form anatomy</div></div>";
    const QString sa = html(a, c);
    CHECK(!sa.contains("Cardi/o-")); CHECK(sa.contains("Definition:")); CHECK(!sa.contains("combining_form"));
    CHECK(dedupeQuestion("<div>Q</div><hr id=answer><div>A</div>", Ctx{"", {}, "<div>Q</div>", true}) == "<div>A</div>");
    CHECK(dedupeQuestion("<div>Q</div><div>A</div>", Ctx{"", {}, "<div>Q</div>", true}) == "<div>A</div>");
    { Ctx k; k.answer = true; k.question = "<div>Same</div>"; CHECK(dedupeQuestion("<p>Same</p>", k).contains("Same")); } // never empties an answer
    // MCQ shape: the question html holds blocks its css hides (explanations); the answer must keep them
    { Ctx k; k.answer = true; k.question = "<div class=\"q\"><p>Stem?</p></div><div class=\"answers\"><div><p>Opt A</p></div><div class=\"exp\"><p>Because A is long explained.</p></div><div><p>Opt B</p></div><div class=\"exp\"><p>B is wrong.</p></div></div>";
      const QString r = dedupeQuestion("<div class=\"back q\"><p>Stem?</p></div><div class=\"answers\"><div><p>Opt A</p></div><div class=\"exp\"><p>Because A is long explained.</p></div><div><p>Opt B</p></div><div class=\"exp\"><p>B is wrong.</p></div></div>", k);
      CHECK(r.contains("Because A is long explained.")); CHECK(r.contains("B is wrong.")); }
    // divider shape (Prettify-like): copy of the question, <hr>, back
    { Ctx k; k.answer = true; k.question = "<div><p>Term</p></div>";
      const QString r = html("<div><p>Term</p><hr class=\"d\"><p>Meaning</p></div>", k); CHECK(r.contains("Meaning")); CHECK(!r.contains("Term")); CHECK(!r.contains("<hr")); }
    // protected content survives
    c.answer = false;
    CHECK(html("<div>Front</div><img src=\"a.png\"><div>x</div>", c).contains("<img"));
    CHECK(html("<div>Front</div><span class=\"cloze\">y</span>", c).contains("cloze"));
    CHECK(html("<div>\\(x^2\\)</div>", c).contains("\\(x^2\\)"));
    CHECK(html("<table><tr><td>Front</td></tr></table>", c).contains("<table"));
    // rule: tidy
    CHECK(tidy("<div> </div><p>&nbsp;</p><br><br><br>text<br><br>") == "text");
    CHECK(tidy("a<br><br><br>b") == "a<br>b");
    // rule: css flatten
    bool dark = false;
    const QString css1 = ".card{font-size:20px; text-align:left; border:2px solid #ccc; box-shadow:0 0 4px #000; background:#fafafa; padding:20px; max-width:600px; width:80%; color:#444}"
                         ".term{font-size:30px; border-bottom:1px solid #000}";
    const QString o = flattenAndRecolour(css1, &dark);
    CHECK(!dark); CHECK(!o.contains("box-shadow")); CHECK(!o.contains("padding:20")); CHECK(!o.contains("max-width")); CHECK(!o.contains("background"));
    CHECK(!o.contains("2px solid #ccc")); CHECK(o.contains("font-size:20px")); CHECK(o.contains("text-align:left")); CHECK(o.contains("border-bottom:1px solid #000")); // inner element keeps its rule
    // dark theme card keeps its background and light text
    const QString od = flattenAndRecolour(".card{background:#111; color:#eee; padding:9px} .x{color:#ddd}", &dark);
    CHECK(dark); CHECK(od.contains("background:#111")); CHECK(od.contains("#eee")); CHECK(od.contains("#ddd")); CHECK(!od.contains("padding"));
    // rule: colours
    CHECK(flattenAndRecolour(".a{color:#bbb}").contains("#222222"));          // light grey text -> dark
    CHECK(flattenAndRecolour(".a{background:#fcfcfc}").contains("#ffffff"));  // near-white -> white
    { const QString r = flattenAndRecolour(".a{color:#9fd3a6; background:#c8f0cf}"); const QColor f(r.mid(r.indexOf("color:") + 6, 7)); CHECK(contrast(f, QColor("#c8f0cf")) >= 4.5); } // pastel on pastel
    { const QString r = flattenAndRecolour(".r{color:#ff0000}"); CHECK(r.contains("color:#")); const QColor f(r.mid(r.indexOf("color:") + 6, 7)); CHECK(f.red() > 150 && f.green() < 40); CHECK(contrast(f, Qt::white) >= 4.5); } // red stays red
    CHECK(contrast(ensureContrast(QColor("#00ffff"), Qt::white), Qt::white) >= 4.5);
    CHECK(fixInlineColours("<span style=\"color:#ccc\">x</span>", Ctx{}).contains("#222222"));
    CHECK(ruleNames().size() == 5);
    printf(fails ? "simplify_test: %d FAILED\n" : "simplify_test: all passed\n", fails);
    return fails ? 1 : 0;
}
