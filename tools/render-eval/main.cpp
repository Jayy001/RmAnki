// Usage: render-eval <qt|lh> <card.html> <out.png> [width=1620] [height=2160]
// Prints: mode layout_ms paint_ms content_h peak_rss_kb
#include <QGuiApplication>
#include <QTextDocument>
#include <QAbstractTextDocumentLayout>
#include <QPainter>
#include <QImage>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QFontMetricsF>
#include <QRegularExpression>
#include <QElapsedTimer>
#include <QHash>
#include <litehtml.h>
#include <sys/resource.h>
#include <cstdio>
#include <cmath>
using namespace litehtml;

static QString common(QString s, bool &unsupported) {
    auto I = QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption;
    unsupported = s.contains("<script", Qt::CaseInsensitive) || s.contains("<canvas", Qt::CaseInsensitive);
    s.remove(QRegularExpression("<script[^>]*>.*?</script>", I));
    s.replace(QRegularExpression("\\{\\{c\\d+::([^:}]+)(?:::[^}]*)?\\}\\}"), "<span class=\"cloze\">\\1</span>");
    s.replace(QRegularExpression("\\[sound:[^\\]]*\\]"), "<span style=\"font-size:60%;border:1px solid #000;padding:0 6px\">&#9835; audio</span>");
    s.replace(QRegularExpression("\\[anki:play:[^\\]]*\\]"), "");
    return s;
}

#include "../../ui/qtcontainer.h"
#include "../../ui/htmlview.h"

static long rss() { struct rusage u; getrusage(RUSAGE_SELF, &u); return u.ru_maxrss; }

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    QGuiApplication app(argc, argv);
    QString mode = argv[1], in = argv[2], out = argv[3];
    int W = argc > 4 ? atoi(argv[4]) : 1620, H = argc > 5 ? atoi(argv[5]) : 2160, pad = 60;
    QFile f(in); f.open(QIODevice::ReadOnly); QString html = QString::fromUtf8(f.readAll());
    QString base = QFileInfo(in).absolutePath();
    if (mode == "hv") { // production path: HtmlView on question (+ optional answer) like the study screen. env: HV_ANSWER, HV_CSS, HV_MEDIA
        auto rd = [](const QString &p) { QFile f(p); return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString(); };
        const QString css = rd(qEnvironmentVariable("HV_CSS")), ans = rd(qEnvironmentVariable("HV_ANSWER"));
        HtmlView q, a; q.setMediaDir(qEnvironmentVariable("HV_MEDIA", base)); a.setMediaDir(qEnvironmentVariable("HV_MEDIA", base));
        // HV_SIMPLIFY=1 [HV_DECK="A::B" HV_TAGS="t1 t2"]: run the card simplifier like the app does
        simplify::Ctx qc, ac; const bool simp = qEnvironmentVariable("HV_SIMPLIFY") == "1";
        qc.deck = ac.deck = qEnvironmentVariable("HV_DECK"); qc.tags = ac.tags = qEnvironmentVariable("HV_TAGS").split(' ', Qt::SkipEmptyParts);
        ac.answer = true; ac.question = html;
        q.setHtml(html, css, simp ? &qc : nullptr); a.setHtml(ans, css, simp ? &ac : nullptr);
        const int cw = W - 2 * pad, qh = q.render(cw), ah = a.render(cw), sep = ans.isEmpty() ? 0 : 44;
        QImage im(W, qMax(300, qh + sep + ah + 2 * pad), QImage::Format_RGB888); im.fill(Qt::white);
        QPainter p(&im); p.setRenderHint(QPainter::Antialiasing); p.setRenderHint(QPainter::TextAntialiasing);
        q.draw(p, pad, pad);
        if (sep) { p.setPen(QPen(QColor(0, 0, 0, 200), 3)); p.drawLine(pad + cw * .15, pad + qh + sep / 2, pad + cw * .85, pad + qh + sep / 2); a.draw(p, pad, pad + qh + sep); }
        p.end(); im.save(out); printf("%s hv q_h=%d a_h=%d \n", argv[2], qh, ah); return 0;
    }
    bool unsup; QElapsedTimer t; double lay, pnt, mathms = 0; int ch;
    QImage img(W, H, QImage::Format_Grayscale8); img.fill(Qt::white);
    if (mode == "qt") {
        html = common(html, unsup);
        // prototype strips MathJax delimiters and their content
        html.remove(QRegularExpression("\\\\\\[.*?\\\\\\]", QRegularExpression::DotMatchesEverythingOption));
        html.remove(QRegularExpression("\\\\\\(.*?\\\\\\)", QRegularExpression::DotMatchesEverythingOption));
        t.start(); QTextDocument d; QFont fo = d.defaultFont(); fo.setPixelSize(52); d.setDefaultFont(fo); d.setDefaultStyleSheet(DEFAULT_CSS);
        for (auto m = QRegularExpression("<img[^>]*src=\"([^\"]+)\"").globalMatch(html); m.hasNext();) { auto s = m.next().captured(1); d.addResource(QTextDocument::ImageResource, QUrl(s), QImage(base + "/" + s)); }
        d.setHtml(html); d.setTextWidth(W - 2 * pad); ch = d.size().height(); lay = t.nsecsElapsed() / 1e6;
        t.restart(); QPainter p(&img); p.setRenderHint(QPainter::Antialiasing); p.setRenderHint(QPainter::TextAntialiasing); p.translate(pad, pad);
        QAbstractTextDocumentLayout::PaintContext c; c.palette.setColor(QPalette::Text, Qt::black); d.documentLayout()->draw(&p, c); pnt = t.nsecsElapsed() / 1e6;
    } else {
        QtContainer c; c.base = base; c.W = W - 2 * pad; c.H = H - 2 * pad;
        html = common(html, unsup);
        QElapsedTimer mt; mt.start(); html = c.math.rewrite(html); mathms = mt.nsecsElapsed() / 1e6; // \(..\) -> <img src="math:..."> if a math lib is linked, else leaves raw TeX
        t.start();
        auto doc = document::createFromString(html.toUtf8().constData(), &c, master_css, DEFAULT_CSS);
        doc->render(P(c.W)); ch = (int)V(doc->height()); lay = t.nsecsElapsed() / 1e6;
        t.restart(); QPainter p(&img); p.setRenderHint(QPainter::Antialiasing); p.setRenderHint(QPainter::TextAntialiasing); p.translate(pad, pad); c.p = &p;
        position clip(P(0), P(0), P(c.W), P(c.H)); doc->draw((uint_ptr)&p, P(0), P(0), &clip); pnt = t.nsecsElapsed() / 1e6;
    }
    img.save(out);
    printf("%s %s math_ms=%.1f layout_ms=%.1f paint_ms=%.1f content_h=%d rss_kb=%ld unsupported_flag=%d\n", argv[2], argv[1], mathms, lay, pnt, ch, rss(), (int)unsup);
}
