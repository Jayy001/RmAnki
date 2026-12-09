#include "simplify.h"
#include <QRegularExpression>
#include <functional>
#include <cmath>

namespace simplify {
using R = QRegularExpression;
static const auto CI = R::CaseInsensitiveOption;
static const auto CIS = R::CaseInsensitiveOption | R::DotMatchesEverythingOption;

QString plainText(const QString &h)
{
    QString s = h;
    s.replace(R("<br\\s*/?>", CI), " ");
    s.remove(R("<[^>]*>"));
    s.replace("&nbsp;", " ").replace("&lt;", "<").replace("&gt;", ">").replace("&quot;", "\"").replace("&#39;", "'").replace("&amp;", "&");
    s.replace(QChar(0xA0), ' ');
    return s.simplified();
}

// ---- tokeniser: text segments between block-level tags ----
struct Seg { QString s; bool tag; };
static QVector<Seg> split(const QString &h)
{
    static const R blk("</?(?:div|p|h[1-6]|br|hr)\\b[^>]*>", CI);
    QVector<Seg> v; qsizetype last = 0;
    for (auto it = blk.globalMatch(h); it.hasNext();) {
        auto m = it.next();
        if (m.capturedStart() > last) v.append({h.mid(last, m.capturedStart() - last), false});
        v.append({m.captured(0), true}); last = m.capturedEnd();
    }
    if (last < h.size()) v.append({h.mid(last), false});
    return v;
}
// Content that must never be dropped as "noise": images, media, math, cloze, tables, lists, audio chips.
static bool protectedSeg(const QString &s)
{
    static const R p("<(img|table|svg|ul|ol|li|audio|video)\\b|\\\\[(\\[]|class=\"cloze|rmanki-sound|\\[sound:|&#9835;", CI);
    return s.contains(p);
}

bool isNoiseText(const QString &text, const Ctx &c)
{
    const QString t = text.trimmed(), lo = t.toLower();
    if (t.isEmpty()) return false;
    static const QStringList labels = {"front", "back", "question", "answer", "front side", "back side"};
    { QString l = lo; while (l.endsWith(':')) l.chop(1); if (labels.contains(l.trimmed())) return true; }
    if (!c.deck.isEmpty()) {
        const QString d = c.deck.toLower();
        if (lo == d || lo.startsWith(d + "::")) return true;
    }
    if (t.size() <= 160 && t.contains("::")) { // a bare "A::B::C" path; code like std::vector has lowercase parts and is kept
        const QStringList parts = t.split("::");
        bool ok = parts.size() >= 2;
        for (const QString &p : parts) { const QString q = p.trimmed(); if (q.isEmpty() || !q[0].isUpper() || q.contains(R("[(){};=<>]"))) ok = false; }
        if (ok) return true;
    }
    if (!c.tags.isEmpty()) {
        QStringList tl; for (const QString &x : c.tags) tl << x.toLower();
        bool all = true, any = false;
        for (QString w : lo.split(' ', Qt::SkipEmptyParts)) {
            while (w.startsWith('#')) w.remove(0, 1);
            while (w.endsWith(',')) w.chop(1);
            if (w.isEmpty()) continue;
            any = true; if (!tl.contains(w)) all = false;
        }
        if (any && all) return true;
    }
    return false;
}

QString dropNoiseBlocks(const QString &h, const Ctx &c)
{
    QString out; bool left = false;
    for (const Seg &g : split(h)) {
        if (!g.tag && !protectedSeg(g.s) && isNoiseText(plainText(g.s), c)) continue;
        if (!g.tag && (protectedSeg(g.s) || !plainText(g.s).isEmpty())) left = true;
        out += g.s;
    }
    return left ? out : h; // a card that is only "Back" (a vocabulary word) is not blanked
}

QString dedupeQuestion(const QString &h, const Ctx &c)
{
    if (!c.answer || c.question.trimmed().isEmpty()) return h;
    static const R hr("<hr[^>]+id\\s*=\\s*[\"']?answer[\"']?[^>]*>", CI);
    if (auto m = hr.match(h); m.hasMatch()) return h.mid(m.capturedEnd());
    const QString q = c.question.trimmed(), a = h.trimmed();
    if (a.startsWith(q)) return a.mid(q.size());
    // Key of a segment for comparison: protected blocks by their html, text by plain text.
    auto key = [](const Seg &g) { return protectedSeg(g.s) ? g.s.trimmed() : plainText(g.s); };
    QVector<QString> qs; // question text blocks without noise (deck, tags, labels)
    for (const Seg &g : split(c.question)) if (!g.tag && !key(g).isEmpty() && (protectedSeg(g.s) || !isNoiseText(plainText(g.s), c))) qs << key(g);
    // The answer must keep everything the question does not show: the question side can contain blocks that its CSS hides
    // (MCQ explanations), so a plain "text seen in the question" test would eat real answer content. Two safe shapes only:
    static const R hrAny("<hr\\b[^>]*>", CI);
    QString out; bool kept = false;
    if (auto m = hrAny.match(h); m.hasMatch()) {
        // [copy of the question] <hr> [back]: drop question blocks before the divider
        QSet<QString> seen(qs.begin(), qs.end());
        for (const Seg &g : split(h.left(m.capturedStart()))) { if (!g.tag && seen.contains(key(g))) continue; out += g.s; }
        out += h.mid(m.capturedStart());
        for (const Seg &g : split(h.mid(m.capturedEnd()))) if (!g.tag && !plainText(g.s).isEmpty()) kept = true;
        return kept ? out : h;
    }
    if (qs.size() > 3) return h; // long question (MCQ and the like): leave the answer alone
    int k = 0; bool stop = false; // ordered run: the answer starts with the question's blocks, in order
    for (const Seg &g : split(h)) {
        const QString t = g.tag ? QString() : key(g);
        if (!g.tag && !stop && !t.isEmpty() && !isNoiseText(plainText(g.s), c)) {
            if (k < qs.size() && t == qs[k]) { ++k; continue; }
            stop = true;
        }
        if (!g.tag && !plainText(g.s).isEmpty()) kept = kept || stop;
        if (!g.tag && protectedSeg(g.s)) kept = true;
        out += g.s;
    }
    return kept ? out : h; // never reduce an answer to nothing
}

QString tidy(const QString &h)
{
    QString s = h;
    static const R empty("<(div|p|span|h[1-6]|b|i|u|em|strong)\\b[^>]*>(?:\\s|&nbsp;|<br\\s*/?>)*</\\1>", CI);
    static const R brs("(?:<br\\s*/?>\\s*){2,}", CI);
    static const R lead("^(?:\\s|<br\\s*/?>|<hr\\b[^>]*>)+", CI), trail("(?:\\s|<br\\s*/?>)+$", CI);
    for (int i = 0; i < 8; ++i) { const QString b = s; s.remove(empty); s.replace(brs, "<br>"); if (b == s) break; }
    static const R lead_hr("^((?:\\s|<(?:div|p|span)\\b[^>]*>)*)<hr\\b[^>]*>", CI); // divider left at the top by the question dedupe
    s.replace(lead_hr, "\\1");
    s.remove(lead); s.remove(trail);
    return s;
}

// ---- colour ----
static double lum(const QColor &c)
{
    auto f = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * f(c.redF()) + 0.7152 * f(c.greenF()) + 0.0722 * f(c.blueF());
}
double contrast(const QColor &a, const QColor &b)
{
    const double x = lum(a), y = lum(b);
    return (qMax(x, y) + 0.05) / (qMin(x, y) + 0.05);
}
QColor ensureContrast(QColor fg, const QColor &bg, double minRatio)
{
    const QColor target = lum(bg) > 0.4 ? QColor(Qt::black) : QColor(Qt::white);
    for (int i = 0; i < 40 && contrast(fg, bg) < minRatio; ++i)
        fg = QColor::fromRgbF(fg.redF() + (target.redF() - fg.redF()) * .08, fg.greenF() + (target.greenF() - fg.greenF()) * .08, fg.blueF() + (target.blueF() - fg.blueF()) * .08);
    return fg;
}
static QColor parseColour(QString v)
{
    v = v.trimmed();
    static const R rgb("^rgba?\\(\\s*(\\d+)\\s*,\\s*(\\d+)\\s*,\\s*(\\d+)", CI);
    if (auto m = rgb.match(v); m.hasMatch()) return QColor(qMin(255, m.captured(1).toInt()), qMin(255, m.captured(2).toInt()), qMin(255, m.captured(3).toInt()));
    if (v.contains(R("^[#a-zA-Z0-9]+$"))) return QColor(v); // hex or SVG name; invalid -> !isValid()
    return QColor();
}
static bool greyish(const QColor &c) { return c.hsvSaturationF() < 0.2; }
static QString hex(const QColor &c) { return c.name(); }

// Rewrites colours in a declaration list. dark = the card background is dark on purpose: only pair contrast is enforced.
static QString fixDecls(QString d, bool dark, bool isContainer)
{
    static const R colRe("(^|[;\\s])(color)(\\s*:\\s*)([^;!}]+)", CI), bgRe("(^|[;\\s])(background(?:-color)?)(\\s*:\\s*)([^;!}]+)", CI);
    auto find = [&](const R &re, QColor &c, QRegularExpressionMatch &m) { m = re.match(d); if (m.hasMatch()) c = parseColour(m.captured(4)); };
    QColor fg, bg; QRegularExpressionMatch mf, mb;
    find(colRe, fg, mf); find(bgRe, bg, mb);
    // background shorthand with url()/gradient: parseColour fails; leave it
    if (bg.isValid() && !dark && lum(bg) >= 0.85 && !isContainer) { bg = QColor(Qt::white); d.replace(mb.capturedStart(4), mb.capturedLength(4), "#ffffff"); }
    if (fg.isValid()) {
        QColor n = fg;
        if (bg.isValid()) n = ensureContrast(fg, bg, 4.5);
        else if (!dark) {
            if (greyish(fg) && lum(fg) > 0.1) n = QColor("#222222"); // light/mid grey text becomes dark
            else n = ensureContrast(fg, Qt::white, 4.5);              // coloured emphasis keeps its hue, only darker
        }
        if (n != fg) { mf = colRe.match(d); d.replace(mf.capturedStart(4), mf.capturedLength(4), hex(n)); }
    }
    return d;
}

QString fixInlineColours(const QString &h, const Ctx &c)
{
    static const R st("(style\\s*=\\s*\")([^\"]*)(\")", CI);
    QString out; qsizetype last = 0;
    for (auto it = st.globalMatch(h); it.hasNext();) {
        auto m = it.next();
        out += h.mid(last, m.capturedStart(2) - last) + fixDecls(m.captured(2), c.dark, false); last = m.capturedEnd(2);
    }
    return out + h.mid(last);
}

// ---- css ----
static bool containerSelector(const QString &sel)
{
    static const R last("[\\s>+~]");
    static const R cont("^(?:html|body|[.#](?:content|qa)(?![\\w-])|[.#][\\w-]*(?:card|container|wrapper|frame)[\\w-]*)(?![\\w-])", CI);
    for (QString s : sel.split(',')) { s = s.trimmed(); const int i = s.lastIndexOf(last); if (cont.match(i >= 0 ? s.mid(i + 1) : s).hasMatch()) return true; }
    return false;
}

QString flattenAndRecolour(const QString &css, bool *darkOut)
{
    static const R rule("([^{}@]+)\\{([^{}]*)\\}");
    // pass 1: is any container background dark? then the deck is a dark theme and light text is intended
    bool dark = false;
    for (auto it = rule.globalMatch(css); it.hasNext();) {
        auto m = it.next(); if (!containerSelector(m.captured(1))) continue;
        auto b = R("(?:^|[;\\s])background(?:-color)?\\s*:\\s*([^;!}]+)", CI).match(m.captured(2));
        if (b.hasMatch()) { const QColor c = parseColour(b.captured(1)); if (c.isValid() && lum(c) < 0.15) dark = true; }
    }
    if (darkOut) *darkOut = dark;
    QString out; qsizetype last = 0;
    static const R strip("(?:^|(?<=;))\\s*(?:border[\\w-]*|box-shadow|outline[\\w-]*|padding[\\w-]*|margin[\\w-]*|max-width|min-width|width)\\s*:[^;]*;?", CI);
    for (auto it = rule.globalMatch(css); it.hasNext();) {
        auto m = it.next(); QString d = m.captured(2);
        const bool cont = containerSelector(m.captured(1));
        if (cont) {
            d.remove(strip);
            // light/tinted or image/gradient backgrounds go; a deliberately dark one stays
            QString nd; for (QString part : d.split(';')) {
                static const R bgp("^\\s*background(?:-color|-image)?\\s*:\\s*(.*)$", CI);
                if (auto b = bgp.match(part); b.hasMatch()) { const QColor c = parseColour(b.captured(1)); if (!(c.isValid() && lum(c) < 0.15)) continue; }
                nd += part + ";";
            }
            d = nd;
        }
        d = fixDecls(d, dark, cont);
        out += css.mid(last, m.capturedStart(2) - last) + d; last = m.capturedEnd(2);
    }
    return out + css.mid(last);
}

// ---- rule list: one place ----
struct Rule { const char *name; bool answerOnly; std::function<QString(const QString &, const Ctx &)> fn; };
static const QVector<Rule> &rules()
{
    static const QVector<Rule> v = {
        {"dedupe-question",   true,  dedupeQuestion},
        {"drop-noise-blocks", false, dropNoiseBlocks},   // deck path, tag line, Front/Back/Question/Answer labels
        {"tidy",              false, [](const QString &s, const Ctx &) { return tidy(s); }},
        {"inline-colours",    false, fixInlineColours},
    };
    return v;
}
QStringList ruleNames() { QStringList l; for (const Rule &r : rules()) l << r.name; l << "css-flatten-recolour"; return l; }

QString html(const QString &h, const Ctx &c)
{
    QString s = h;
    for (const Rule &r : rules()) if (!r.answerOnly || c.answer) s = r.fn(s, c);
    return s;
}
QString css(const QString &c, bool *dark) { return flattenAndRecolour(c, dark); }

} // namespace simplify
