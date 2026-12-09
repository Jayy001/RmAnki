#include "htmlview.h"
#include <QRegularExpression>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QUrl>

// Image occlusion (rect masks only). Returns s with the IO container replaced by one composited <img>;
// fallback=true when a non-rect shape exists (image is then shown plain, caller shows the notice).
static const double CSS_SCALE = 2.6; // 52 px screen body / 20 px Anki default

QString HtmlView::imageOcclusion(QString s, bool &fallback)
{
    using R = QRegularExpression;
    const auto I = R::CaseInsensitiveOption | R::DotMatchesEverythingOption;
    fallback = false;
    const R box("<div id=\"image-occlusion-container\">.*?</div>", I);
    auto bm = box.match(s);
    if (!bm.hasMatch()) return s;
    auto im = R("<img[^>]*\\ssrc=\"([^\"]+)\"", I).match(bm.captured(0));
    const bool back = s.contains("id=\"toggle\"");
    QString src = im.hasMatch() ? im.captured(1) : QString(), repl;
    struct M { QRectF r; bool active, hideInactive; };
    QVector<M> masks;
    for (auto it = R("<div class=\"cloze(-inactive|-highlight)?\"\\s+([^>]*)></div>", I).globalMatch(s); it.hasNext();) {
        auto m = it.next(); QHash<QString, double> v; QString shape;
        for (auto a = R("data-([\\w-]+)=\"([^\"]*)\"", I).globalMatch(m.captured(2)); a.hasNext();) {
            auto x = a.next(); const QString k = x.captured(1).toLower();
            if (k == "shape") shape = x.captured(2); else v[k] = x.captured(2).toDouble();
        }
        if (shape != "rect") { fallback = true; continue; }
        masks.append({QRectF(v["left"], v["top"], v["width"], v["height"]), m.captured(1) != "-inactive", v.value("occludeinactive") == 1});
    }
    QImage img;
    if (!src.isEmpty()) img.load(src.startsWith("/") ? src : m_media + "/" + src);
    if (!fallback && !img.isNull()) {
        QImage c = img.convertToFormat(QImage::Format_ARGB32); QPainter p(&c); p.setRenderHint(QPainter::Antialiasing);
        const double w = c.width(), h = c.height(), u = qMax(w, h) / 800.0;
        for (const M &m : masks) { // masks are fractions of the image
            const QRectF r(m.r.x() * w, m.r.y() * h, m.r.width() * w, m.r.height() * h);
            if (m.active && back) { // answer: reveal, outline
                p.setBrush(Qt::NoBrush); const QRectF o = r.adjusted(-6 * u, -6 * u, 6 * u, 6 * u); // outside the shape so it stays visible on dark art
                p.setPen(QPen(Qt::white, 10 * u)); p.drawRect(o); p.setPen(QPen(QColor("#d01010"), 5 * u)); p.drawRect(o);
            } else if (m.active || m.hideInactive) { // question: opaque; inactive only in "hide all, guess one"
                p.setBrush(QColor(m.active ? "#ff8e8e" : "#ffeba2")); p.setPen(QPen(QColor("#212121"), 2 * u)); p.drawRect(r);
                if (m.active) { QFont f; f.setPixelSize(int(qMin(r.height() * .6, r.width() * .6))); f.setBold(true); p.setFont(f); p.drawText(r, Qt::AlignCenter, "?"); }
            }
        }
        p.end();
        const QString key = QString("io%1").arg(m_ioCount++); m_c->mem[key] = c; repl = "<img src=\"mem:" + key + "\" style=\"width:100%\">";
    } else if (!src.isEmpty())
        repl = "<img src=\"" + src + "\" style=\"width:100%\">";
    s.replace(bm.capturedStart(0), bm.capturedLength(0), repl);
    s.remove(R("<div style=\"display: none\">(<div class=\"cloze(-inactive|-highlight)?\"[^>]*></div>)+</div>", I));
    s.remove(R("<button[^>]*>.*?</button>", I));
    if (!fallback) { s.remove(R("<script[^>]*>.*?</script>", I)); }
    return s;
}

QString HtmlView::preprocess(const QString &html, bool &unsupported)
{
    using R = QRegularExpression;
    const auto I = R::CaseInsensitiveOption | R::DotMatchesEverythingOption;
    QString s = html;
    bool ioFallback = false;
    s = imageOcclusion(s, ioFallback);
    // audio/video: no playback, show a chip with the file name
    const QString chipStyle = "font-size:60%;border:2px solid #000;border-radius:20px;padding:0 14px;white-space:nowrap";
    auto chip = [&](const QString &name) { return "<span style=\"" + chipStyle + "\">&#9835; " + name.toHtmlEscaped() + "</span>"; };
    s.replace(R("<(audio|video)\\b([^>]*)>(.*?)</\\1>|<(audio|video)\\b([^>]*)/?>", I), "\x01\\2\\3\\5\x02"); // temp marker, resolved below
    for (;;) {
        int a = s.indexOf('\x01'); if (a < 0) break;
        int b = s.indexOf('\x02', a);
        auto m = R("\\ssrc\\s*=\\s*[\"']([^\"']+)[\"']", I).match(s.mid(a, b - a));
        s.replace(a, b - a + 1, chip(m.hasMatch() ? QFileInfo(m.captured(1)).fileName() : QString("media")));
    }
    unsupported = ioFallback || s.contains(R("<(script|canvas|iframe)\\b|\\son[a-z]+\\s*=", R::CaseInsensitiveOption));
    s.remove(R("<script[^>]*>.*?</script>", I));
    s.remove(R("<(canvas|iframe)[^>]*>(.*?</\\1>)?", I));
    s.remove(R("<mjx-[^>]*>.*?</mjx-[^>]*>", I));
    s.remove(R("\\{\\{tts[^}]*\\}\\}"));
    s.remove(R("\\[anki:tts[^\\]]*\\].*?\\[/anki:tts\\]", R::DotMatchesEverythingOption));
    s.replace(R("\\{\\{c\\d+::([^:}]+)(?:::[^}]*)?\\}\\}"), "<span class=\"cloze\">\\1</span>");
    s.replace(R("\\[anki:play:[^\\]]*\\]"), "");
    // rslib emits <span class="rmanki-sound" data-src=".."> (file name after "[sound: "); raw [sound:x] also handled
    s.replace(R("<span class=\"rmanki-sound\" data-src=\"[^\"]*\">\\[sound: ([^\\]]*)\\]</span>"), chip("\\1"));
    s.replace(R("\\[sound:([^\\]]*)\\]"), chip("\\1"));
    if (unsupported)
        s.prepend("<div style=\"border:3px solid #000;padding:8px 12px;margin-bottom:16px;font-size:70%\">"
                  "This card needs scripting (not supported). Showing static content.</div>");
    return s;
}

// @font-face { font-family:X; src:url(f.ttf) } -> QFontDatabase (files from the media dir); rule removed from css.
void HtmlView::loadFonts(QString &css)
{
    using R = QRegularExpression;
    static QHash<QString, QString> loaded; // file -> family, process lifetime
    const R ff("@font-face\\s*\\{([^}]*)\\}", R::CaseInsensitiveOption);
    for (auto it = ff.globalMatch(css); it.hasNext();) {
        const QString body = it.next().captured(1);
        auto fam = R("font-family\\s*:\\s*[\"']?([^;\"']+)", R::CaseInsensitiveOption).match(body);
        auto url = R("url\\(\\s*[\"']?([^)\"']+)", R::CaseInsensitiveOption).match(body);
        if (!fam.hasMatch() || !url.hasMatch()) continue;
        const QString file = QUrl::fromPercentEncoding(url.captured(1).toUtf8()), path = file.startsWith("/") ? file : m_media + "/" + file;
        if (!loaded.contains(path)) {
            QFile f(path); int id = f.open(QIODevice::ReadOnly) ? QFontDatabase::addApplicationFontFromData(f.readAll()) : -1;
            loaded[path] = id >= 0 && !QFontDatabase::applicationFontFamilies(id).isEmpty() ? QFontDatabase::applicationFontFamilies(id).first() : QString();
        }
        if (!loaded[path].isEmpty()) m_c->fontAlias[fam.captured(1).trimmed().toLower()] = loaded[path];
    }
    css.remove(ff);
    css.remove(R("@import[^;]*;", R::CaseInsensitiveOption));
}

void HtmlView::setHtml(const QString &html, const QString &css)
{
    m_html = html; m_doc.reset(); m_docHeight = m_layoutWidth = 0; m_ioCount = 0;
    if (html.trimmed().isEmpty()) return;
    m_c.reset(new QtContainer);
    m_c->W = 1620; m_c->H = 2160; m_c->base = m_media;
    QString c = css; loadFonts(c);
    // Anki css assumes a ~20 px card font on a desktop; the screen body here is 52 px, so scale px lengths to match
    { QString o; qsizetype last = 0; const QRegularExpression px("(?<![\\w.])(\\d+(?:\\.\\d+)?)px");
      for (auto it = px.globalMatch(c); it.hasNext();) { auto m = it.next(); o += c.mid(last, m.capturedStart() - last) + QString::number(m.captured(1).toDouble() * CSS_SCALE, 'f', 1) + "px"; last = m.capturedEnd(); }
      c = o + c.mid(last); }
    QString s = preprocess(html, m_unsupported);
    if (s.contains("\\(") || s.contains("\\[")) s = m_c->math.rewrite(s);
    s = "<style>.card{text-align:center}" + c + "</style><div class=\"card\">" + s + "</div>";
    m_doc = document::createFromString(s.toUtf8().constData(), m_c.get(), master_css, DEFAULT_CSS);
}

int HtmlView::render(int width)
{
    if (!m_doc || width <= 0) return 0;
    if (width != m_layoutWidth) {
        m_layoutWidth = width; m_c->W = width;
        m_doc->render(pixel_t((float)width));
        m_docHeight = (int)m_doc->height().value();
    }
    return m_docHeight;
}

void HtmlView::draw(QPainter &p, int ox, int oy)
{
    if (!m_doc) return;
    p.save(); p.translate(ox, oy); m_c->p = &p;
    position clip(pixel_t(0.f), pixel_t(0.f), pixel_t((float)m_layoutWidth), pixel_t((float)m_docHeight));
    m_doc->draw((uint_ptr)&p, pixel_t(0.f), pixel_t(0.f), &clip);
    p.restore();
}
