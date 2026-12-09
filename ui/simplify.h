#pragma once
// Render-time card simplifier for the reMarkable (pure string functions, no litehtml; unit-tested by simplify_test).
// The stored collection is never modified: HtmlView runs these on the HTML/CSS it is about to lay out.
#include <QColor>
#include <QString>
#include <QStringList>

namespace simplify {

struct Ctx {
    QString deck;        // full name of the card's deck ("A::B")
    QStringList tags;    // the note's tags (rmanki ABI 6 "tags")
    QString question;    // answer side only: the question HTML shown above
    bool answer = false; // true: html is the answer part
    bool dark = false;   // set by css(): the notetype css uses a dark card background, so light text is intended
};

// ---- individual rules (the list in simplify.cpp strings them together) ----
QString plainText(const QString &html);                       // tags removed, entities decoded, whitespace collapsed
bool isNoiseText(const QString &text, const Ctx &c);          // deck path, tag line, generic label (text = plainText)
QString dropNoiseBlocks(const QString &html, const Ctx &c);   // removes noise blocks
QString dedupeQuestion(const QString &html, const Ctx &c);    // answer side: drop what the question already shows
QString tidy(const QString &html);                            // empty elements, repeated <br>
QString fixInlineColours(const QString &html, const Ctx &c);  // style="color:..;background:.."
QString flattenAndRecolour(const QString &css, bool *dark = nullptr); // card css: no boxes, e-ink friendly colours
double contrast(const QColor &a, const QColor &b);            // WCAG ratio 1..21
QColor ensureContrast(QColor fg, const QColor &bg, double minRatio = 4.5); // moves fg toward black/white, keeps hue

QString html(const QString &html, const Ctx &c);              // all html rules in order
QString css(const QString &css, bool *dark = nullptr);

// rule names in application order (for docs/tests)
QStringList ruleNames();

} // namespace simplify
