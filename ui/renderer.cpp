#include "renderer.h"
#include "common.h"
#include "timing.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QDebug>
#include <QFont>
#include <QFontMetrics>
#include <QPainterPath>
#include <QPen>
#include <QBrush>
#include <QColor>
#include <cmath>
#include <functional>

static const QColor GREY("#8a8a8a"), HAIR("#d9d9d9");

Renderer::Renderer(CoreClient *anki,
                   PenThread *penThread,
                   int width, int height,
                   QObject *parent)
    : QObject(parent)
    , m_anki(anki)
    , m_penThread(penThread)
    , m_canvas(width, height, QImage::Format_RGB888)
    , m_frontView(new HtmlView(this))
    , m_backView(new HtmlView(this))
{
    m_canvas.fill(Qt::white);
    m_frontView->setMediaDir(m_anki->mediaDir());
    m_backView->setMediaDir(m_anki->mediaDir());

    connect(m_anki, &CoreClient::currentStateChanged,    this, [this] {
        const QString st = m_anki->currentState();
        if (m_prevState == "DECKS" && st != "DECKS") m_deckScroll = m_scroll;
        const bool toDecks = st == "DECKS" && m_prevState != "DECKS";
        m_prevState = st;
        if (st != "STUDY") { std::lock_guard<std::mutex> lock(m_penThread->shmMutex()); m_penThread->clearStrokes(); } // leaving study: pen ink and undo stack go
        if (st != "SETTINGS") { m_refreshTest = false; m_testMode = -1; }
        m_scroll = toDecks ? m_deckScroll : 0; // coming back to the list keeps its place
        m_menuDeck = -1; m_menuConfirm = false; m_pop.clear(); m_rowConfirm = 0; scheduleRender(); });
    connect(m_anki, &CoreClient::noticeRaised,           this, [this](const QString &s) { m_toast = s; scheduleRender(); });
    connect(m_anki, &CoreClient::deckDataChanged,        this, [this] { m_hitRects.clear(); m_menuDeck = -1; scheduleRender(); }); // row indices changed: old hit rects are void
    connect(m_anki, &CoreClient::settingsChanged,        this, [this] { if (m_simplifyApplied != m_anki->simplifyCards) applyCardViews(); else scheduleRender(); });
    connect(m_anki, &CoreClient::syncChanged,            this, &Renderer::scheduleRender);
    connect(m_anki, &CoreClient::importFilesChanged,     this, &Renderer::scheduleRender);
    connect(m_anki, &CoreClient::currentFrontChanged,    this, [this] {
        m_answerRevealed = false;
        // Clear pen strokes on new card
        {
            std::lock_guard<std::mutex> lock(m_penThread->shmMutex());
            m_penThread->clearStrokes();
        }
        if (m_anki->currentState() == "STUDY" && m_anki->refreshEvery > 0 && ++m_cardsSinceFull >= m_anki->refreshEvery) { m_cardsSinceFull = 0; m_wantFull = true; }
        applyCardViews(true, false);
    });
    connect(m_anki, &CoreClient::revealRequested, this, [this] { m_answerRevealed = true; scheduleRender(); });
    connect(m_anki, &CoreClient::currentBackChanged,     this, [this] {
        applyCardViews(false, true);
    });
    connect(m_anki, &CoreClient::currentRemainingChanged,this, &Renderer::scheduleRender);
    connect(m_anki, &CoreClient::statusMessageChanged,   this, &Renderer::scheduleRender);
    connect(m_anki, &CoreClient::errorMessageChanged,    this, &Renderer::scheduleRender);
    connect(m_anki, &CoreClient::cardsReviewedChanged,   this, &Renderer::scheduleRender);

    connect(m_frontView, &HtmlView::imageLoaded, this, &Renderer::scheduleRender);
    connect(m_backView, &HtmlView::imageLoaded, this, &Renderer::scheduleRender);
    connect(penThread, &PenThread::penFirstStroke, this, &Renderer::scheduleRender);

    m_longPress.setSingleShot(true); m_longPress.setInterval(800);
    connect(&m_longPress, &QTimer::timeout, this, [this] { m_dragged = true; m_toast = QStringLiteral("Refreshing screen"); requestFullRefresh(); }); // long press on the title
    m_renderTimer.setSingleShot(true);
    m_renderTimer.setInterval(0);
    connect(&m_renderTimer, &QTimer::timeout, this, [this] { render(); });

    scheduleRender();
}

void Renderer::applyCardViews(bool front, bool back)
{
    m_simplifyApplied = m_anki->simplifyCards;
    simplify::Ctx qc; qc.deck = m_anki->currentDeckName(); qc.tags = m_anki->currentTags();
    simplify::Ctx ac = qc; ac.answer = true; ac.question = m_anki->currentFront();
    const bool on = m_anki->simplifyCards;
    if (front) m_frontView->setHtml(m_anki->currentFront(), m_anki->currentCss(), on ? &qc : nullptr);
    if (back) m_backView->setHtml(m_anki->currentBack(), m_anki->currentCss(), on ? &ac : nullptr);
    scheduleRender();
}

void Renderer::scheduleRender()
{
    if (!m_renderTimer.isActive())
        m_renderTimer.start();
}

// Waveform for FULL-frame updates (qtfb constants in ui/common.h, semantics: vendor/rm-appload/shim/src/fb-shim.cpp translateWaveformMode:
// GC16 0x02 -> CONTENT, GL16 0x03 -> UI, DU 0x01 -> FAST, A2 0x04 -> ANIMATE; UFAST is below DU).
// Colour on: Gallery 3 only shows full colour with the slow GC16-class waveform (CONTENT), so card screens and the deck list use it;
// forms/lists/settings use UI (GL16) to stay quicker. Pen strokes are the only thing sent with UFAST (PenThread), and the view mode is restored at pen-up.
// Colour off (B/W): FAST everywhere. The Refresh test screen can force any mode.
int Renderer::refreshMode() const
{
    if (m_refreshTest && m_testMode >= 0) return m_testMode;
    if (!m_anki->colorDisplay()) return REFRESH_MODE_FAST;
    const QString &st = m_anki->currentState();
    static const QSet<QString> colourScreens = {"STUDY", "DONE", "DECKS", "STATS", "PREVIEW"};
    return colourScreens.contains(st) ? REFRESH_MODE_CONTENT : REFRESH_MODE_UI;
}

void Renderer::text(QPainter &p, const QRect &r, int flags, const QString &s, int px, bool bold,
                    const QColor &c, bool italic, bool underline)
{
    p.save();
    QFont f; f.setPixelSize(px); f.setBold(bold); f.setItalic(italic); f.setUnderline(underline);
    p.setFont(f); p.setPen(c);
    p.drawText(r, flags, (flags & Qt::TextWordWrap) ? s : QFontMetrics(f).elidedText(s, Qt::ElideRight, r.width()));
    p.restore();
}

void Renderer::drawButton(QPainter &p,
                           const QRect &r, const QString &label,
                           const QColor &border, const QColor &bg, const QColor &fg,
                           int radius, int borderWidth, int fontSize)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(bg);
    p.setPen(QPen(border, borderWidth));
    p.drawRoundedRect(QRectF(r).adjusted(borderWidth / 2.0, borderWidth / 2.0, -borderWidth / 2.0, -borderWidth / 2.0), radius, radius);
    p.restore();
    text(p, r.adjusted(8, 0, -8, 0), Qt::AlignCenter, label, fontSize > 0 ? fontSize : FS_NORMAL, true, fg);
}

void Renderer::drawToggle(QPainter &p, const QRect &r, bool on)
{
    p.save(); p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Qt::black, 4)); p.setBrush(on ? Qt::black : Qt::white);
    p.drawRoundedRect(QRectF(r).adjusted(2, 2, -2, -2), r.height() / 2.0, r.height() / 2.0);
    const int d = r.height() - 22;
    p.setPen(Qt::NoPen); p.setBrush(on ? Qt::white : Qt::black);
    p.drawEllipse(QRect(on ? r.right() - 11 - d : r.left() + 11, r.top() + 11, d, d));
    p.restore();
}

void Renderer::drawIcon(QPainter &p, Icon ic, const QRect &r, const QColor &c)
{
    p.save(); p.setRenderHint(QPainter::Antialiasing);
    const double u = r.width(); const QPointF o = r.topLeft();
    auto P = [&](double x, double y) { return QPointF(o.x() + x * u, o.y() + y * u); };
    p.setPen(QPen(c, u * 0.075, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush);
    switch (ic) {
    case BACK:
        p.setPen(QPen(c, u * 0.12, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(P(.85, .5), P(.2, .5)); p.drawPolyline(QPolygonF{P(.45, .22), P(.18, .5), P(.45, .78)}); break;
    case CLOSE:
        p.drawLine(P(.3, .3), P(.7, .7)); p.drawLine(P(.7, .3), P(.3, .7)); break;
    case PEN:
        p.setPen(QPen(c, u * 0.13, Qt::SolidLine, Qt::RoundCap)); p.drawLine(P(.38, .62), P(.72, .28));
        p.setPen(Qt::NoPen); p.setBrush(c); p.drawPolygon(QPolygonF{P(.2, .8), P(.27, .55), P(.45, .73)}); break;
    case GEAR: {
        const double cx = .5, cy = .5;
        p.drawEllipse(P(cx, cy), u * .2, u * .2); p.drawEllipse(P(cx, cy), u * .07, u * .07);
        p.setPen(QPen(c, u * 0.1, Qt::SolidLine, Qt::FlatCap));
        for (int k = 0; k < 8; ++k) {
            const double a = k * M_PI / 4;
            p.drawLine(P(cx + .27 * cos(a), cy + .27 * sin(a)), P(cx + .38 * cos(a), cy + .38 * sin(a)));
        }
        break; }
    case SYNC: {
        const QRectF a(P(.2, .2), QSizeF(.6 * u, .6 * u));
        p.drawArc(a, 30 * 16, 130 * 16); p.drawArc(a, 210 * 16, 130 * 16);
        auto head = [&](double deg) { // arrowhead at the counter-clockwise end of an arc
            const double t = deg * M_PI / 180, R = .3;
            const QPointF e = P(.5 + R * cos(t), .5 - R * sin(t)), d(-sin(t), -cos(t)), n(-d.y(), d.x());
            p.save(); p.setPen(Qt::NoPen); p.setBrush(c);
            p.drawPolygon(QPolygonF{e + d * u * .14, e + n * u * .1, e - n * u * .1}); p.restore();
        };
        head(160); head(340); break; }
    case UNDO: {
        QPainterPath pa; pa.moveTo(P(.3, .4)); pa.lineTo(P(.6, .4)); pa.cubicTo(P(.92, .4), P(.92, .82), P(.6, .82)); pa.lineTo(P(.3, .82));
        p.drawPath(pa);
        p.setPen(Qt::NoPen); p.setBrush(c); p.drawPolygon(QPolygonF{P(.1, .4), P(.38, .18), P(.38, .62)}); break; }
    case DOTS:
        p.setPen(Qt::NoPen); p.setBrush(c);
        for (double y : {.2, .5, .8}) p.drawEllipse(P(.5, y), u * .07, u * .07);
        break;
    case CHEV_R: p.setPen(Qt::NoPen); p.setBrush(c); p.drawPolygon(QPolygonF{P(.3, .2), P(.3, .8), P(.75, .5)}); break;
    case CHEV_D: p.setPen(Qt::NoPen); p.setBrush(c); p.drawPolygon(QPolygonF{P(.2, .3), P(.8, .3), P(.5, .75)}); break;
    case STATS:
        p.setPen(Qt::NoPen); p.setBrush(c);
        p.drawRect(QRectF(P(.18, .55), P(.34, .85))); p.drawRect(QRectF(P(.42, .3), P(.58, .85))); p.drawRect(QRectF(P(.66, .15), P(.82, .85))); break;
    case SEARCH:
        p.setPen(QPen(c, u * 0.09, Qt::SolidLine, Qt::RoundCap)); p.drawEllipse(P(.43, .43), u * .22, u * .22); p.drawLine(P(.6, .6), P(.82, .82)); break;
    case CHECK:
        p.setPen(QPen(c, u * 0.05, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawEllipse(r.adjusted(4, 4, -4, -4));
        p.setPen(QPen(c, u * 0.065, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(QPolygonF{P(.28, .52), P(.45, .69), P(.74, .33)}); break;
    }
    p.restore();
}

void Renderer::goBack()
{
    const QString s = m_anki->currentState();
    if (m_refreshTest) { m_refreshTest = false; m_testMode = -1; scheduleRender(); return; }
    if (s == "PREVIEW") m_anki->backToCards();
    else if (s == "ACCOUNT" || s == "BACKUPS") m_anki->showSettings();
    else if (s == "FORM") m_anki->formClose();
    else if (s == "MOVE") m_anki->backToCards();
    else m_anki->showDecks();
}

void Renderer::render()
{
    QElapsedTimer rt; if (tOn()) rt.start();
    m_hitRects.clear();
    m_canvas.fill(Qt::white);

    QPainter p(&m_canvas);
    p.setRenderHint(QPainter::TextAntialiasing);

    const QString &state = m_anki->currentState();
    const QRect content(0, HDR_H, W, H - HDR_H);
    drawHeader(p);
    if (state == "LOADING") drawLoadingView(p, content);
    else if (state == "ERROR") drawErrorView(p, content);
    else if (state == "DECKS") drawDecksView(p, content);
    else if (state == "IMPORT") drawImportView(p, content);
    else if (state == "SETTINGS") drawSettingsView(p, content);
    else if (state == "ACCOUNT") drawAccountView(p, content);
    else if (state == "SYNC") drawSyncView(p, content);
    else if (state == "DONE") drawDoneView(p, content);
    else if (state == "STUDY") drawStudyView(p, content);
    else if (state == "CARDS") drawCardsView(p, content);
    else if (state == "PREVIEW") drawPreviewView(p, content);
    else if (state == "FILTERED") drawFilteredView(p, content);
    else if (state == "FORM") drawFormView(p, content);
    else if (state == "MOVE") drawMoveView(p, content);
    else if (state == "STATS") drawStatsView(p, content);
    else if (state == "OPTIONS") drawOptionsView(p, content);
    else if (state == "BACKUPS") drawBackupsView(p, content);
    else if (state == "SEARCH") drawSearchView(p, content);
    if (m_menuDeck >= 0 && state == "DECKS") drawDeckMenu(p);
    if (!m_pop.isEmpty()) drawPopup(p);
    if (!m_toast.isEmpty()) {
        QFont f; f.setPixelSize(40); f.setBold(true);
        const int w = qMin(W - 2 * PAD, QFontMetrics(f).horizontalAdvance(m_toast) + 80);
        const QRect r((W - w) / 2, HDR_H + 16, w, 96);
        p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); p.setBrush(Qt::black); p.drawRoundedRect(r, 24, 24);
        text(p, r.adjusted(20, 0, -20, 0), Qt::AlignCenter, m_toast, 40, true, Qt::white);
    }
    p.end();
    if (tOn()) TLOG("render %s: %lld ms", qPrintable(state), (long long)rt.elapsed());

    emit frameReady();
}

void Renderer::drawHeader(QPainter &p)
{
    const QString &state = m_anki->currentState();
    const bool deckList = state == "DECKS";
    const bool back = !deckList && state != "LOADING" && state != "ERROR" && !(state == "SYNC" && m_anki->syncMode() == "running");
    const QRect xR(W - PAD - 92, (HDR_H - 92) / 2, 92, 92);
    auto outlined = [&](const QRect &r, Icon ic, std::function<void()> fn) {
        p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(QPen(Qt::black, 3)); p.setBrush(Qt::white);
        p.drawRoundedRect(QRectF(r).adjusted(1.5, 1.5, -1.5, -1.5), 18, 18); p.restore();
        drawIcon(p, ic, r, Qt::black);
        addHit(r.adjusted(-8, -8, 8, 8), fn);
    };
    outlined(xR, CLOSE, [] { QCoreApplication::quit(); });

    if (back) {
        drawIcon(p, BACK, QRect(PAD - 6, (HDR_H - 76) / 2, 76, 76), Qt::black);
        addHit(QRect(0, 0, 200, HDR_H), [this] { goBack(); });
    }

    int titleX = back ? PAD + 100 : PAD;
    if (deckList) {
        QFont f; f.setPixelSize(56);
        const int nw = QFontMetrics(f).horizontalAdvance(QStringLiteral("RmAnki"));
        text(p, QRect(titleX, 0, nw + 10, HDR_H), Qt::AlignVCenter, QStringLiteral("RmAnki"), 56);
        text(p, QRect(titleX + nw + 24, 0, 560, HDR_H), Qt::AlignVCenter, QStringLiteral("— Offline flashcards"), 40, false, GREY);
        QRect r = xR.translated(-116, 0);
        outlined(r, SYNC, [this] { m_anki->startSync(); });
        if (m_anki->pendingChanges > 0) { // pending local changes: dot on the sync icon (B/W friendly)
            p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(QPen(Qt::white, 4)); p.setBrush(col("#e8590c"));
            p.drawEllipse(QPointF(r.right() - 8, r.top() + 8), 15, 15); p.restore();
        }
        r.translate(-116, 0);
        outlined(r, GEAR, [this] { m_anki->showSettings(); });
        r.translate(-116, 0);
        outlined(r, PEN, [this] { m_anki->notice(QStringLiteral("Edit mode: coming later")); });
        r.translate(-116, 0);
        outlined(r, STATS, [this] { m_anki->showStats(0, QStringLiteral("All decks")); });
        r.translate(-116, 0);
        outlined(r, SEARCH, [this] { m_anki->showSearch(); });
    } else {
        QString title = state == "STUDY" || state == "DONE" ? m_anki->currentDeckName()
                      : state == "CARDS" ? m_anki->cardsTitle()
                      : state == "PREVIEW" ? QStringLiteral("Card %1 of %2").arg(m_anki->previewIndex() + 1).arg(m_anki->previewTotal())
                      : state == "IMPORT" ? QStringLiteral("Import") : state == "SETTINGS" ? QStringLiteral("Settings")
                      : state == "ACCOUNT" ? QStringLiteral("AnkiWeb account") : state == "SYNC" ? QStringLiteral("Sync")
                      : state == "FILTERED" ? QStringLiteral("Create filtered deck") : state == "FORM" ? m_anki->formTitle
                      : state == "STATS" ? QStringLiteral("Statistics - ") + m_anki->statsTitle : state == "OPTIONS" ? QStringLiteral("Options - ") + m_anki->optTitle
                      : state == "BACKUPS" ? QStringLiteral("Backups") : state == "SEARCH" ? QStringLiteral("Search")
                      : state == "MOVE" ? QStringLiteral("Move %1 cards to...").arg(m_anki->sel.size()) : QStringLiteral("RmAnki");
        text(p, QRect(titleX, 0, W - titleX - 700, HDR_H), Qt::AlignVCenter, title, 48);
    }

    if (state == "STUDY") {
        const int total = m_anki->currentTotal(), remaining = m_anki->currentRemaining();
        const int right = xR.left() - 30, bw = 430;
        QFont f; f.setPixelSize(36);
        QFont fb; fb.setPixelSize(44); fb.setBold(true);
        const QString n = QString::number(remaining);
        const int nw = QFontMetrics(fb).horizontalAdvance(n);
        text(p, QRect(right - nw - 400, 6, 390, 56), Qt::AlignVCenter | Qt::AlignRight, QStringLiteral("In queue"), 36, false, GREY);
        text(p, QRect(right - nw - 12, 6, nw + 12, 56), Qt::AlignVCenter | Qt::AlignRight, n, 44, true);
        const QRect bar(right - bw, 70, bw, 22);
        p.save(); p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(col("#3649b8"), 3)); p.setBrush(m_anki->colorDisplay() ? QColor("#c3cdf0") : QColor(Qt::white));
        p.drawRoundedRect(bar, 11, 11);
        if (total > 0) {
            const int fill = int((bar.width() - 6) * (1.0 - double(remaining) / total));
            if (fill > 4) { p.setPen(Qt::NoPen); p.setBrush(col("#3649b8")); p.drawRoundedRect(QRect(bar.left() + 3, bar.top() + 3, fill, bar.height() - 6), 8, 8); }
        }
        p.restore();
    }
    p.fillRect(0, HDR_H - 2, W, 2, Qt::black);
}

void Renderer::drawLoadingView(QPainter &p, const QRect &area)
{
    text(p, area, Qt::AlignCenter, m_anki->statusMessage(), FS_LARGE);
}

void Renderer::drawErrorView(QPainter &p, const QRect &area)
{
    int cy = area.top() + area.height() / 2 - 100;
    text(p, QRect(MARGIN, cy, W - MARGIN * 2, 90), Qt::AlignCenter, QStringLiteral("Something went wrong"), FS_LARGE, true);
    text(p, QRect(MARGIN, cy + 110, W - MARGIN * 2, 120), Qt::AlignCenter | Qt::TextWordWrap, m_anki->errorMessage(), FS_NORMAL);
    QRect retryR((W - 400) / 2, cy + 260, 400, 110);
    drawButton(p, retryR, QStringLiteral("Retry"), Qt::black, Qt::white, Qt::black);
    addHit(retryR, [this] { m_anki->loadDecks(); });
}

// ---- done / empty (four.png) ----
void Renderer::drawDoneView(QPainter &p, const QRect &)
{
    const bool empty = m_anki->deckEmpty();
    const QColor green = col("#1db31d");
    drawIcon(p, CHECK, QRect(W / 2 - 55, 880, 110, 110), green);
    text(p, QRect(0, 1015, W, 100), Qt::AlignCenter, QStringLiteral("Nothing due"), 72, true, green);
    QString sub = empty ? QStringLiteral("This deck has no cards yet.") : QStringLiteral("You're done for today.");
    if (!empty && m_anki->cardsReviewed() > 0) sub += QStringLiteral(" Reviewed %1 card(s).").arg(m_anki->cardsReviewed());
    text(p, QRect(0, 1125, W, 70), Qt::AlignCenter, sub, 42, false, QColor("#444"));
    int y = 1240;
    const QRect a((W - 760) / 2, y, 760, 120);
    p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); p.setBrush(Qt::black); p.drawRoundedRect(a, 22, 22); p.restore();
    text(p, a, Qt::AlignCenter, empty ? QStringLiteral("Add cards to this deck") : QStringLiteral("Browse cards"), 46, true, Qt::white);
    addHit(a, [this, empty] { if (empty) m_anki->addCardsForm(m_anki->deckId(), "DONE"); else m_anki->browseCurrent(); });
    y += 150;
    const QRect b((W - 760) / 2, y, 760, 120);
    drawButton(p, b, QStringLiteral("Back to decks"), Qt::black, Qt::white, Qt::black, 22, 3, 46);
    addHit(b, [this] { m_anki->showDecks(); });
    if (m_anki->canUndo()) {
        y += 150;
        const QRect u((W - 760) / 2, y, 760, 100);
        drawButton(p, u, QStringLiteral("Undo last answer"), QColor("#999"), Qt::white, QColor("#444"), 22, 2, 40);
        addHit(u, [this] { m_anki->undoAnswer(); });
    }
}

// ---- deck list (one.png) ----
static const int ROW_H = 150, LIST_HDR = 96, COLX[4] = {1100, 1215, 1325, 1440};

void Renderer::drawDecksView(QPainter &p, const QRect &area)
{
    const QList<CoreClient::Deck> &decks = m_anki->decks();
    const QVector<int> &vis = m_anki->visibleDecks();
    text(p, QRect(PAD, area.top(), 300, LIST_HDR), Qt::AlignVCenter, QStringLiteral("Decks"), 46, true);
    const QRect nd(690, area.top(), 280, LIST_HDR);
    text(p, nd, Qt::AlignVCenter | Qt::AlignHCenter, QStringLiteral("+ New deck"), 36, false, QColor("#555"));
    addHit(nd, [this] { m_anki->newDeckForm(); });
    static const char *hdr[4] = {"New", "Learn", "Due", "Progress"}, *hc[4] = {"#1745b8", "#a00d4a", "#0d7a0d", "#1a2578"};
    for (int k = 0; k < 4; ++k)
        text(p, QRect(COLX[k] - 70, area.top(), 140, LIST_HDR), Qt::AlignCenter, QString::fromLatin1(hdr[k]), 32, !m_anki->colorDisplay(), col(hc[k]), false, !m_anki->colorDisplay() && k == 0);
    p.fillRect(PAD, area.top() + LIST_HDR, W - 2 * PAD, 2, Qt::black);

    if (decks.isEmpty()) {
        m_scrollMax = 0;
        if (!m_anki->decksLoaded()) { text(p, QRect(0, 800, W, 100), Qt::AlignCenter, QStringLiteral("Loading decks..."), 64, true, QColor("#555")); return; }
        text(p, QRect(0, 800, W, 100), Qt::AlignCenter, QStringLiteral("No decks yet"), 64, true);
        text(p, QRect(0, 910, W, 70), Qt::AlignCenter, QStringLiteral("Import a .apkg or .colpkg file to get started."), 42, false, QColor("#555"));
        const QRect b((W - 640) / 2, 1020, 640, 120);
        p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); p.setBrush(Qt::black); p.drawRoundedRect(b, 22, 22); p.restore();
        text(p, b, Qt::AlignCenter, QStringLiteral("Import deck file"), 46, true, Qt::white);
        addHit(b, [this] { m_anki->showImport(); });
        return;
    }

    const bool anyKids = m_anki->anyChildren();
    const int top = area.top() + LIST_HDR + 4;
    m_scrollMax = qMax(0, top + int(vis.size()) * ROW_H + 40 - H);
    m_scroll = qBound(0, m_scroll, m_scrollMax);
    p.save(); p.setClipRect(QRect(0, top, W, H - top));
    const bool colour = m_anki->colorDisplay();
    // only the rows that intersect the screen are touched, however many decks there are
    const int k0 = qMax(0, m_scroll / ROW_H), k1 = qMin(int(vis.size()) - 1, (m_scroll + H - top) / ROW_H);
    for (int k = k0; k <= k1; ++k) {
        const int i = vis[k];
        const CoreClient::Deck &d = decks[i];
        const QRect rowR(0, top - m_scroll + k * ROW_H, W, ROW_H);
        if (rowR.bottom() < top || rowR.top() > H) continue;
        const QRect vr = rowR.intersected(QRect(0, top, W, H - top));
        addHit(QRect(W - 150, vr.top(), 150, vr.height()), [this, i, rowR] { m_menuDeck = i; m_menuConfirm = false; m_menuAnchor = rowR; scheduleRender(); });
        const bool filtered = d.filtered, kids = d.hasChildren;
        int x = PAD + d.indent * 64;
        if (kids) {
            const QRect chev(x - 10, rowR.top(), 90, ROW_H);
            drawIcon(p, m_anki->isCollapsed(i) ? CHEV_R : CHEV_D, QRect(x + 6, rowR.center().y() - 22, 44, 44), QColor("#555"));
            addHit(chev.intersected(vr), [this, i] { m_anki->toggleDeck(i); });
        }
        addHit(vr, [this, i] { m_anki->startStudy(i, true); });
        if (anyKids) x += 70;
        text(p, QRect(x, rowR.top(), 1030 - x, ROW_H), Qt::AlignVCenter, d.title, 54, true, Qt::black, filtered, filtered && !colour);
        const int cnt[3] = {d.newC, d.learnC, d.dueC};
        static const char *cc[3] = {"#1745b8", "#a00d4a", "#0d7a0d"};
        for (int c = 0; c < 3; ++c)
            text(p, QRect(COLX[c] - 60, rowR.top(), 120, ROW_H), Qt::AlignCenter, QString::number(cnt[c]), 42, cnt[c] > 0 && !colour, cnt[c] ? col(cc[c]) : QColor("#999"));
        // progress = cards_studied / cards_total of the deck and its subdecks (empty deck: dash)
        text(p, QRect(COLX[3] - 60, rowR.top(), 120, ROW_H), Qt::AlignCenter,
             d.cardsTotal > 0 ? QStringLiteral("%1%").arg(qRound(d.progress * 100)) : QStringLiteral("—"), 42, false, col("#2d3a99"));
        drawIcon(p, DOTS, QRect(W - PAD - 70, rowR.center().y() - 35, 70, 70), Qt::black);
        p.fillRect(PAD, rowR.bottom() - 1, W - 2 * PAD, 2, HAIR);
    }
    p.restore();
    if (m_scrollMax > 0) p.fillRect(W - 12, top + int(double(m_scroll) / m_scrollMax * (H - top - 200)), 8, 160, Qt::black);
}

void Renderer::drawDeckMenu(QPainter &p)
{
    const int i = m_menuDeck;
    if (i < 0 || i >= m_anki->decks().size()) { m_menuDeck = -1; return; }
    const CoreClient::Deck d = m_anki->decks()[i];
    const bool filtered = d.filtered;
    struct Item { QString label; std::function<void()> fn; bool keep = false; };
    QVector<Item> it;
    it.push_back({QStringLiteral("Rename"), [this, i] { m_anki->renameDeckForm(i); }});
    it.push_back({QStringLiteral("Browse cards"), [this, i] { m_anki->showCards(i); }});
    if (d.hasChildren) it.push_back({QStringLiteral("Study without subdecks"), [this, i] { m_anki->startStudy(i, false); }});
    it.push_back({QStringLiteral("Options"), [this, i] { m_anki->showOptions(i); }});
    it.push_back({QStringLiteral("Statistics"), [this, i, d] { m_anki->showStats(d.id, d.fullName); }});
    it.push_back({QStringLiteral("Create filtered deck"), [this, i] { m_anki->showFiltered(i); }});
    if (filtered) {
        it.push_back({QStringLiteral("Rebuild"), [this, i] { m_anki->filteredOp(i, 0); }});
        it.push_back({QStringLiteral("Empty"), [this, i] { m_anki->filteredOp(i, 1); }});
    }
    it.push_back({m_menuConfirm ? QStringLiteral("Tap again to delete") : QStringLiteral("Delete"), [this, i, filtered] {
        if (!m_menuConfirm) { m_menuConfirm = true; m_menuDeck = i; scheduleRender(); return; }
        if (filtered) m_anki->filteredOp(i, 2); else m_anki->deleteDeck(i);
    }, true});
    const int w = 700, ih = 130, h = it.size() * ih;
    const QRect box(W - PAD - 80 - w, qBound(HDR_H + 10, m_menuAnchor.center().y() - 40, H - h - 40), w, h);
    QVector<HitRect> hits;
    p.save(); p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Qt::black, 3)); p.setBrush(Qt::white); p.drawRoundedRect(box, 22, 22); p.restore();
    for (int k = 0; k < it.size(); ++k) {
        const QRect r(box.left(), box.top() + k * ih, w, ih);
        if (k) p.fillRect(r.left() + 24, r.top(), r.width() - 48, 2, HAIR);
        const bool del = it[k].label.contains("elete");
        text(p, r.adjusted(40, 0, -20, 0), Qt::AlignVCenter, it[k].label, 46, del, del ? col("#b3261e") : Qt::black);
        auto fn = it[k].fn; const bool keep = it[k].keep;
        hits.push_back({r, [this, fn, keep] { if (!keep) m_menuDeck = -1; fn(); scheduleRender(); }});
    }
    hits.push_back({QRect(0, 0, W, H), [this] { m_menuDeck = -1; m_menuConfirm = false; scheduleRender(); }});
    m_hitRects = hits + m_hitRects; // items, then a dismiss-all, in front of the screen
}

// ---- card frame shared by study and preview (two/three.png) ----
void Renderer::drawCardFrame(QPainter &p, const QRect &fr, bool showBack)
{
    const int flag = m_anki->cardFlag();
    p.save(); p.setRenderHint(QPainter::Antialiasing); p.setBrush(Qt::white); p.setPen(QPen(flag ? flagColor(flag) : QColor(Qt::black), flag ? 12 : 3));
    p.drawRoundedRect(fr, 28, 28); p.restore();
    const QString deck = m_anki->currentState() == "PREVIEW" ? m_anki->cardsTitle() : m_anki->currentDeckName();
    text(p, QRect(fr.left() + 36, fr.top() + 20, fr.width() - 700, 60), Qt::AlignVCenter, deck, 34, false, QColor("#777"));
    { // state chips (flag, leech, suspended, buried) left of the menu button; text so they survive B/W
        QStringList ch; if (flag) ch << QStringLiteral("Flag %1").arg(flag); if (m_anki->cardLeech()) ch << QStringLiteral("Leech");
        if (m_anki->cardSuspended()) ch << QStringLiteral("Suspended"); if (m_anki->cardBuried()) ch << QStringLiteral("Buried");
        int x = fr.right() - 36 - 64 - 90 - 90;
        for (int k = ch.size() - 1; k >= 0; --k) {
            QFont f; f.setPixelSize(30); f.setBold(true); const int w = QFontMetrics(f).horizontalAdvance(ch[k]) + 36; x -= w;
            const QRect cr(x, fr.top() + 24, w, 52); x -= 14;
            const bool fl = ch[k].startsWith("Flag");
            drawButton(p, cr, ch[k], fl ? flagColor(flag) : QColor("#555"), fl && m_anki->colorDisplay() ? flagColor(flag) : QColor(Qt::white), fl && m_anki->colorDisplay() ? Qt::white : Qt::black, 14, 2, 30);
        }
        const QRect dr(fr.right() - 36 - 64 - 90 - 90 + 90, fr.top() + 14, 80, 80);
        drawIcon(p, DOTS, dr, Qt::black);
        const bool prev = m_anki->currentState() == "PREVIEW";
        addHit(dr.adjusted(-10, -14, 10, 14), [this, prev, dr] {
            openCardMenu(QVariantMap{{"id", prev ? m_anki->previewCardId() : m_anki->cardId()}, {"flag", m_anki->cardFlag()}, {"suspended", m_anki->cardSuspended()},
                                     {"buried", m_anki->cardBuried()}, {"leech", m_anki->cardLeech()}}, dr);
        });
    }
    p.fillRect(fr.left() + 36, fr.top() + 86, fr.width() - 72, 2, HAIR);

    const QRect reg(fr.left() + 36, fr.top() + 110, fr.width() - 72, fr.height() - 110 - 144);
    const int cw = reg.width(), sepH = showBack ? 44 : 0;
    int fh = m_frontView->render(cw), bh = showBack ? m_backView->render(cw) : 0, ch = fh + sepH + bh;
    double sc = 1.0;
    if (ch > reg.height()) {
        sc = qMax(0.25, double(reg.height()) / ch);
        const int vw = int(cw / sc);
        fh = m_frontView->render(vw); bh = showBack ? m_backView->render(vw) : 0; ch = fh + sepH + bh;
        sc = qMax(0.25, double(reg.height()) / ch);
    }
    const int y = reg.top() + qMax(0, (reg.height() - int(ch * sc)) / 2);
    p.save(); p.setClipRect(reg); p.translate(reg.left(), y); p.scale(sc, sc);
    m_frontView->draw(p, 0, 0);
    if (showBack) {
        const double vw = cw / sc;
        p.setPen(QPen(QColor(0, 0, 0, 200), 3 / sc)); p.drawLine(QPointF(vw * .15, fh + sepH / 2), QPointF(vw * .85, fh + sepH / 2));
        p.translate(0, fh + sepH);
        m_backView->draw(p, 0, 0);
    }
    p.restore();
}

void Renderer::reveal()
{
    if (m_answerRevealed) return;
    if (m_anki->hasTyped()) m_anki->compareTyped(); // async: shows the diff, then revealRequested
    else { m_answerRevealed = true; scheduleRender(); }
}

QColor Renderer::flagColor(int f) const
{
    static const char *c[] = {"#000000", "#e03131", "#f08c00", "#2f9e44", "#1c7ed6", "#e64980", "#12b886", "#7048e8"};
    return col(c[qBound(0, f, 7)]);
}

void Renderer::drawStudyView(QPainter &p, const QRect &)
{
    const bool typing = m_anki->hasTyped() && !m_answerRevealed; // question side of a typed card: compact frame, input line, keyboard
    const QRect fr(33, HDR_H + 28, W - 66, (typing ? 1290 : 1940) - HDR_H - 28);
    drawCardFrame(p, fr, m_answerRevealed);
    const bool hasStrokes = m_penThread->hasStrokes();
    const QRect bar(fr.left() + 24, fr.bottom() - 124, fr.width() - 48, 100);
    p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); p.setBrush(QColor("#f1f1f1")); p.drawRoundedRect(bar, 14, 14); p.restore();
    const QRect showR(bar.center().x() - 230, bar.center().y() - 42, 460, 84);
    drawButton(p, showR, m_answerRevealed ? QStringLiteral("Show question") : QStringLiteral("Show answer"), Qt::black, Qt::white, Qt::black, 42, 3, 46);
    m_eraserRect = QRect(bar.right() - 24 - 170, bar.center().y() - 35, 170, 70);
    drawButton(p, m_eraserRect, QStringLiteral("Erase"), QColor("#555"), Qt::white, Qt::black, 14, 2, 34);
    if (hasStrokes) drawButton(p, m_eraserRect.translated(-190, 0), QStringLiteral("Undo"), QColor("#555"), Qt::white, Qt::black, 14, 2, 34);

    addHit(m_eraserRect, [this] {
        { std::lock_guard<std::mutex> lock(m_penThread->shmMutex()); m_penThread->clearStrokes(); }
        scheduleRender();
    });
    if (hasStrokes) addHit(m_eraserRect.translated(-190, 0), [this] { m_penThread->undoStroke(); });
    addHit(showR.adjusted(-30, -20, 30, 20), [this] { if (m_answerRevealed) { m_answerRevealed = false; scheduleRender(); } else reveal(); });
    if (m_anki->canUndo()) {
        drawIcon(p, UNDO, QRect(fr.right() - 36 - 64, fr.top() + 14, 64, 64), Qt::black);
        addHit(QRect(fr.right() - 160, fr.top(), 160, 110), [this] { m_anki->undoAnswer(); });
    }
    if (typing) {
        const QRect in(PAD, 1302, W - 2 * PAD, 88);
        p.save(); p.setPen(QPen(Qt::black, 5)); p.setBrush(Qt::white); p.drawRect(in); p.restore();
        const QString t = m_anki->typed();
        text(p, in.adjusted(16, 0, -16, 0), Qt::AlignVCenter | Qt::AlignLeft, t.isEmpty() ? QStringLiteral("Type your answer") : t + QStringLiteral("|"), 46, false, t.isEmpty() ? QColor("#888") : QColor(Qt::black));
        drawKeyboard(p, KB_TOP);
    }
    if (!m_answerRevealed) { // finger tap on the card body reveals (pen draws; touch is UI only). Write-then-reveal mode: only the button reveals.
        if (m_anki->penReveal && !typing)
            text(p, QRect(fr.left(), bar.top() - 80, fr.width(), 60), Qt::AlignCenter, QStringLiteral("Write your answer with the pen, then tap Show answer"), 36, false, QColor("#888"));
        if (!m_anki->penReveal && !typing)
            addHit(QRect(fr.left(), fr.top() + 110, fr.width(), bar.top() - fr.top() - 110), [this] { reveal(); });
        return;
    }
    const QStringList &lab = m_anki->currentButtonLabels();
    static const char *names[] = {"Again", "Hard", "Good", "Easy"}, *cols[] = {"#a3001b", "#b34700", "#0d6b0d", "#14308a"};
    const int bw = 290, bh = 115, gap = 40, x0 = (W - (4 * bw + 3 * gap)) / 2, by = 2025;
    const bool colour = m_anki->colorDisplay();
    for (int i = 0; i < 4; ++i) {
        const QRect r(x0 + i * (bw + gap), by, bw, bh);
        text(p, QRect(r.left(), by - 62, bw, 56), Qt::AlignCenter, i < lab.size() ? lab[i] : QString(), 40, true);
        const QColor c = col(cols[i]);
        drawButton(p, r, QString::fromLatin1(names[i]), c, colour ? c : QColor(Qt::white), colour ? QColor(Qt::white) : c, 28, colour ? 4 : (i == 0 ? 7 : 4), 54);
        addHit(r, [this, i] { m_anki->answerCard(i + 1); });
    }
    if (m_anki->tapZones) { // optional: tap the card body, left to right = Again / Hard / Good / Easy (quarters)
        const QRect body(fr.left(), fr.top() + 110, fr.width(), bar.top() - fr.top() - 110);
        for (int i = 0; i < 4; ++i) addHit(QRect(body.left() + i * body.width() / 4, body.top(), body.width() / 4, body.height()), [this, i] { m_anki->answerCard(i + 1); });
        for (int i = 1; i < 4; ++i) p.fillRect(body.left() + i * body.width() / 4 - 1, body.top() + 40, 2, body.height() - 80, HAIR);
    }
}

void Renderer::drawPreviewView(QPainter &p, const QRect &)
{
    const QRect fr(33, HDR_H + 28, W - 66, 1940 - HDR_H - 28);
    drawCardFrame(p, fr, true);
    const QRect bar(fr.left() + 24, fr.bottom() - 124, fr.width() - 48, 100);
    p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); p.setBrush(QColor("#f1f1f1")); p.drawRoundedRect(bar, 14, 14); p.restore();
    const bool first = m_anki->previewIndex() <= 0, last = m_anki->previewIndex() >= m_anki->previewTotal() - 1;
    const QRect prev(bar.center().x() - 460, bar.center().y() - 42, 420, 84), next(bar.center().x() + 40, bar.center().y() - 42, 420, 84);
    drawButton(p, prev, QStringLiteral("‹ Previous"), first ? QColor("#bbb") : Qt::black, Qt::white, first ? QColor("#bbb") : Qt::black, 42, 3, 44);
    drawButton(p, next, QStringLiteral("Next ›"), last ? QColor("#bbb") : Qt::black, Qt::white, last ? QColor("#bbb") : Qt::black, 42, 3, 44);
    const qint64 id = m_anki->previewCardId();
    if (!first) addHit(prev, [this, id] { m_anki->previewCard(id, -1); });
    if (!last) addHit(next, [this, id] { m_anki->previewCard(id, 1); });
}

// ---- card list (five.png) ----
// Row: [flag] question text [state chip] [Edit] [Delete] [dots]; in select mode a checkbox replaces the buttons.
void Renderer::drawCardRows(QPainter &p, const QRect &list)
{
    const int rowH = 130;
    const QVariantList cards = m_anki->cards();
    m_scrollMax = qMax(0, cards.size() * rowH + 40 - list.height());
    m_scroll = qBound(0, m_scroll, m_scrollMax);
    p.save(); p.setClipRect(list);
    for (int i = 0; i < cards.size(); ++i) {
        const QRect r(0, list.top() + i * rowH - m_scroll, W, rowH);
        if (r.bottom() < list.top() || r.top() > list.bottom()) continue;
        const QVariantMap c = cards[i].toMap();
        const qint64 id = c["id"].toLongLong(); const int flag = c["flag"].toInt();
        const bool susp = c["suspended"].toBool(), bury = c["buried"].toBool(), leech = c["leech"].toBool(), sel = m_anki->sel.contains(id);
        const QRect vis = r.intersected(list);
        const int cy = r.center().y();
        const QRect dots(W - PAD - 80, cy - 40, 80, 80), dl(dots.left() - 16 - 150, cy - 40, 150, 80), ed(dl.left() - 16 - 190, cy - 40, 190, 80);
        QStringList chips; if (susp) chips << QStringLiteral("Suspended"); if (bury) chips << QStringLiteral("Buried"); if (leech) chips << QStringLiteral("Leech");
        const QString chip = chips.join(QStringLiteral(" · "));
        QFont cf; cf.setPixelSize(30); cf.setBold(true);
        const int chipW = chip.isEmpty() ? 0 : QFontMetrics(cf).horizontalAdvance(chip) + 36;
        const int right = m_anki->selectMode ? W - PAD : ed.left() - 16;
        int tx = PAD;
        if (m_anki->selectMode) { // checkbox
            const QRect cb(PAD, cy - 30, 60, 60);
            p.save(); p.setPen(QPen(Qt::black, 4)); p.setBrush(sel ? Qt::black : Qt::white); p.drawRoundedRect(cb, 10, 10);
            if (sel) { p.setPen(QPen(Qt::white, 6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.drawPolyline(QPolygon{QPoint(cb.left() + 13, cy), QPoint(cb.left() + 26, cy + 14), QPoint(cb.left() + 48, cy - 14)}); }
            p.restore(); tx += 84;
        }
        if (flag) { // coloured square with the flag number (B/W: black)
            const QRect fl(tx, cy - 24, 48, 48);
            p.save(); p.setPen(Qt::NoPen); p.setBrush(flagColor(flag)); p.drawRoundedRect(fl, 8, 8); p.restore();
            text(p, fl, Qt::AlignCenter, QString::number(flag), 32, true, Qt::white);
        }
        tx += 64;
        text(p, QRect(tx, r.top(), right - chipW - tx - 12, rowH), Qt::AlignVCenter, c["text"].toString(), 42, false, susp ? QColor("#888") : QColor(Qt::black), susp);
        if (chipW) drawButton(p, QRect(right - chipW, cy - 26, chipW, 52), chip, QColor("#666"), Qt::white, QColor("#333"), 12, 2, 30);
        if (!m_anki->selectMode) {
            const bool ask = m_rowConfirm == id;
            drawButton(p, ed, QStringLiteral("Edit"), Qt::black, Qt::white, Qt::black, 16, 3, 38);
            drawButton(p, dl, ask ? QStringLiteral("Sure?") : QStringLiteral("Delete"), Qt::black, ask ? QColor(Qt::black) : QColor(Qt::white), ask ? QColor(Qt::white) : QColor(Qt::black), 16, 3, 38);
            drawIcon(p, DOTS, dots, Qt::black);
            const QString ls = m_anki->listState;
            addHit(ed.intersected(list), [this, id, ls] { m_anki->openEdit(id, ls); });
            addHit(dl.intersected(list), [this, id] { if (m_rowConfirm != id) { m_rowConfirm = id; scheduleRender(); } else { m_rowConfirm = 0; m_anki->cardAction(id, "delete"); } });
            addHit(dots.adjusted(-10, -20, 10, 20).intersected(list), [this, c, dots] { m_rowConfirm = 0; openCardMenu(c, dots); });
            addHit(QRect(0, vis.top(), ed.left() - 10, vis.height()), [this, id] { m_rowConfirm = 0; m_anki->previewCard(id); });
        } else
            addHit(vis, [this, id] { if (!m_anki->sel.remove(id)) m_anki->sel.insert(id); scheduleRender(); });
        p.fillRect(PAD, r.bottom() - 1, W - 2 * PAD, 2, HAIR);
    }
    p.restore();
    if (cards.isEmpty()) text(p, QRect(0, list.top() + 200, W, 100), Qt::AlignCenter, m_anki->listState == "SEARCH" && !m_anki->searchDone ? QString() : QStringLiteral("No cards."), 48, false, QColor("#555"));
    if (m_scrollMax > 0) p.fillRect(W - 12, list.top() + int(double(m_scroll) / m_scrollMax * (list.height() - 200)), 8, 160, Qt::black);
}

void Renderer::drawCardsView(QPainter &p, const QRect &area)
{
    const int sub = 110, top = area.top() + sub + 4;
    const bool sm = m_anki->selectMode;
    text(p, QRect(PAD, area.top(), 700, sub), Qt::AlignVCenter, sm ? QStringLiteral("%1 selected").arg(m_anki->sel.size()) : QStringLiteral("%1 cards").arg(m_anki->cardsTotal()), 38, false, QColor("#666"));
    const QRect b3(W - PAD - 290, area.top() + 14, 290, 82), b2(b3.left() - 20 - 270, b3.top(), 270, 82), b1(b2.left() - 20 - 270, b3.top(), 270, 82);
    if (!sm) {
        drawButton(p, b2, QStringLiteral("Add cards"), Qt::black, Qt::white, Qt::black, 16, 3, 38);
        drawButton(p, b3, QStringLiteral("Move cards"), Qt::black, Qt::white, Qt::black, 16, 3, 38);
        addHit(b2, [this] { m_anki->addCardsForm(m_anki->cardsDeckId, "CARDS"); });
        addHit(b3, [this] { m_anki->selectMode = true; m_anki->sel.clear(); scheduleRender(); });
    } else {
        drawButton(p, b1, QStringLiteral("All"), Qt::black, Qt::white, Qt::black, 16, 3, 38);
        drawButton(p, b2, QStringLiteral("Cancel"), Qt::black, Qt::white, Qt::black, 16, 3, 38);
        p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); p.setBrush(Qt::black); p.drawRoundedRect(b3, 16, 16); p.restore();
        text(p, b3, Qt::AlignCenter, QStringLiteral("Move to..."), 38, true, Qt::white);
        addHit(b1, [this] { for (const QVariant &v : m_anki->cards()) m_anki->sel.insert(v.toMap()["id"].toLongLong()); scheduleRender(); });
        addHit(b2, [this] { m_anki->selectMode = false; m_anki->sel.clear(); scheduleRender(); });
        addHit(b3, [this] { m_anki->startMove(); });
    }
    p.fillRect(PAD, top - 2, W - 2 * PAD, 2, HAIR);
    drawCardRows(p, QRect(0, top, W, H - top));
}

void Renderer::drawSearchView(QPainter &p, const QRect &area)
{
    const bool kb = m_anki->searchKb;
    const QRect in(PAD, area.top() + 16, W - 2 * PAD - 280, 100), go(in.right() + 20, in.top(), 260, 100);
    p.save(); p.setPen(QPen(Qt::black, kb ? 6 : 2)); p.setBrush(Qt::white); p.drawRect(in); p.restore();
    const QString q = m_anki->searchQuery;
    text(p, in.adjusted(16, 0, -16, 0), Qt::AlignVCenter | Qt::AlignLeft, q.isEmpty() ? QStringLiteral("Search cards") : q + (kb ? QStringLiteral("|") : QString()), 46, false, q.isEmpty() ? QColor("#888") : QColor(Qt::black));
    p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); p.setBrush(Qt::black); p.drawRoundedRect(go, 22, 22); p.restore();
    text(p, go, Qt::AlignCenter, QStringLiteral("Search"), 46, true, Qt::white);
    addHit(in, [this] { m_anki->searchKb = true; scheduleRender(); });
    addHit(go, [this] { m_anki->runSearch(); });
    text(p, QRect(PAD, in.bottom() + 6, W - 2 * PAD, 54), Qt::AlignVCenter, m_anki->searchDone ? QStringLiteral("%1 cards").arg(m_anki->cardsTotal())
         : QStringLiteral("Anki syntax: deck:Name  tag:x  is:due  is:suspended  flag:1  -word  \"a phrase\""), 32, false, QColor("#666"));
    const int top = in.bottom() + 66;
    p.fillRect(PAD, top - 2, W - 2 * PAD, 2, HAIR);
    drawCardRows(p, QRect(0, top, W, (kb ? KB_TOP : H) - top));
    if (kb) drawKeyboard(p, KB_TOP);
}

// ---- filtered deck creation ----
void Renderer::drawFilteredView(QPainter &p, const QRect &area)
{
    static const char *lab[2] = {"Name", "Search"};
    int y = area.top() + 30;
    for (int i = 0; i < 2; ++i, y += 120) {
        const QRect box(PAD + 260, y, W - 2 * PAD - 260, 100);
        text(p, QRect(PAD, y, 260, 100), Qt::AlignVCenter, QString::fromLatin1(lab[i]), 48, true);
        p.save(); p.setPen(QPen(Qt::black, m_anki->focusField() == i ? 6 : 2)); p.setBrush(Qt::white); p.drawRect(box); p.restore();
        text(p, box.adjusted(16, 0, -16, 0), Qt::AlignVCenter, m_anki->ffField(i) + (m_anki->focusField() == i ? QStringLiteral("|") : QString()), 46);
        addHit(box, [this, i] { m_anki->focus(i); });
    }
    text(p, QRect(PAD, y, 260, 100), Qt::AlignVCenter, QStringLiteral("Limit"), 48, true);
    const QRect minus(PAD + 260, y + 5, 90, 90), plus(PAD + 260 + 90 + 220, y + 5, 90, 90);
    drawButton(p, minus, QStringLiteral("−"), Qt::black, Qt::white, Qt::black, 16, 3, 56);
    drawButton(p, plus, QStringLiteral("+"), Qt::black, Qt::white, Qt::black, 16, 3, 56);
    text(p, QRect(minus.right(), y, 220, 100), Qt::AlignCenter, m_anki->filteredLimitText(), 52, true);
    addHit(minus, [this] { m_anki->stepFilteredLimit(-1); });
    addHit(plus, [this] { m_anki->stepFilteredLimit(1); });
    y += 120;
    text(p, QRect(PAD, y, 260, 100), Qt::AlignVCenter, QStringLiteral("Order"), 48, true);
    const QRect ord(PAD + 260, y, W - 2 * PAD - 260, 100);
    drawButton(p, ord, CoreClient::orderName(m_anki->filteredOrder()) + QStringLiteral("   ›"), Qt::black, Qt::white, Qt::black, 16, 3, 44);
    addHit(ord, [this] { m_anki->cycleFilteredOrder(); });
    y += 130;
    const QRect ok(PAD, y, 560, 110), cancel(PAD + 600, y, 360, 110);
    p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); p.setBrush(Qt::black); p.drawRoundedRect(ok, 22, 22); p.restore();
    text(p, ok, Qt::AlignCenter, QStringLiteral("Create filtered deck"), 44, true, Qt::white);
    drawButton(p, cancel, QStringLiteral("Cancel"), Qt::black, Qt::white, Qt::black, 22, 3, 44);
    addHit(ok, [this] { m_anki->createFiltered(); });
    addHit(cancel, [this] { m_anki->showDecks(); });
    drawKeyboard(p, KB_TOP);
}

void Renderer::drawImportView(QPainter &p, const QRect &area)
{
    static const int ROW = 130, TOP = 120;
    text(p, QRect(MARGIN, area.top(), W - MARGIN * 2, 110), Qt::AlignVCenter, QStringLiteral(".apkg / .colpkg in ") + m_anki->importDir(), 40, false, QColor("#555"));
    const QStringList files = m_anki->importFiles();
    if (files.isEmpty())
        text(p, QRect(MARGIN, area.top() + 130, W - MARGIN * 2, 200), Qt::AlignLeft | Qt::TextWordWrap,
             QStringLiteral("No .apkg or .colpkg files found. Copy one there and reopen this screen."), FS_NORMAL);
    const QRect list(0, area.top() + TOP, W, area.height() - TOP);
    m_scrollMax = qMax(0, files.size() * ROW - list.height());
    m_scroll = qBound(0, m_scroll, m_scrollMax);
    p.save(); p.setClipRect(list);
    for (int i = 0; i < files.size(); ++i) {
        const QRect r(MARGIN, list.top() + i * ROW - m_scroll, W - MARGIN * 2, 110);
        if (r.bottom() < list.top() || r.top() > list.bottom()) continue;
        const bool pkg = files[i].endsWith(QStringLiteral(".colpkg"), Qt::CaseInsensitive), ask = m_anki->importConfirm() == i;
        drawButton(p, r, ask ? QStringLiteral("Tap again: REPLACES all data with ") + files[i].left(24)
                             : files[i].left(pkg ? 30 : 40) + (pkg ? QStringLiteral("  (replaces all)") : QString()),
                   Qt::black, ask ? QColor(Qt::black) : QColor(Qt::white), ask ? QColor(Qt::white) : QColor(Qt::black), 24, 3, ask ? FS_SMALL : FS_NORMAL);
        addHit(r.intersected(list), [this, i] { m_anki->importFile(i); });
    }
    p.restore();
    if (m_scrollMax > 0) p.fillRect(W - 24, list.top() + int(double(m_scroll) / m_scrollMax * (list.height() - 160)), 10, 160, Qt::black);
}

void Renderer::drawSyncView(QPainter &p, const QRect &area)
{
    const QString mode = m_anki->syncMode();
    QFont f; f.setPixelSize(FS_LARGE); f.setBold(true); p.setFont(f); p.setPen(Qt::black);
    const bool cu = mode == "choice" && m_confirmUpload;
    const QString head = cu ? "Replace AnkiWeb?" : mode == "running" ? "Syncing..." : mode == "choice" ? "Full sync needed" : mode == "failed" ? "Sync failed" : "Done";
    p.drawText(QRect(MARGIN, area.top() + 100, W - MARGIN * 2, 100), Qt::AlignCenter, head);
    f.setBold(false); f.setPixelSize(FS_NORMAL); p.setFont(f);
    p.drawText(QRect(MARGIN, area.top() + 230, W - MARGIN * 2, 500), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, cu ? QStringLiteral("This REPLACES everything on AnkiWeb with this tablet's collection (%1 cards here). Cannot be undone.").arg(m_anki->localCardCount()) : m_anki->syncText());
    int y = area.top() + 800;
    auto btn = [&](const QString &t, std::function<void()> fn) {
        QRect r((W - 900) / 2, y, 900, 110); y += 140;
        drawButton(p, r, t, Qt::black, Qt::white, Qt::black); addHit(r, fn);
    };
    if (mode == "running") btn(QStringLiteral("Abort"), [this] { m_anki->abortSync(); });
    if (mode == "choice" && m_confirmUpload) {
        btn(QStringLiteral("Cancel"), [this] { m_confirmUpload = false; scheduleRender(); });
        btn(QStringLiteral("Yes, replace AnkiWeb"), [this] { m_confirmUpload = false; m_anki->syncFull(true); });
    } else if (mode == "choice") {
        if (m_anki->syncChoiceCanUpload()) btn(QStringLiteral("Upload (replace server)"), [this] { m_confirmUpload = true; scheduleRender(); });
        if (m_anki->syncChoiceCanDownload()) btn(QStringLiteral("Download (replace this device)"), [this] { m_anki->syncFull(false); });
        btn(QStringLiteral("Cancel"), [this] { m_anki->showDecks(); });
        if (m_anki->syncChoiceCanDownload()) { f.setPixelSize(FS_NORMAL); p.setFont(f); p.drawText(QRect(MARGIN, y, W - MARGIN * 2, 80), Qt::AlignCenter, QStringLiteral("Download replaces this tablet's collection.")); }
    }
    if (mode == "failed") { btn(QStringLiteral("Account"), [this] { m_anki->showSettings(); }); btn(QStringLiteral("Decks"), [this] { m_anki->showDecks(); }); }
    if (mode == "done") btn(QStringLiteral("OK"), [this] { m_anki->showDecks(); });
}

// ---- settings (six.png), scrollable ----

void Renderer::drawStepper(QPainter &p, const QRect &cr, const QString &val, std::function<void(int)> step)
{
    const QRect mn(cr.left(), cr.center().y() - 45, 90, 90), pl(cr.right() - 89, cr.center().y() - 45, 90, 90);
    drawButton(p, mn, QStringLiteral("−"), Qt::black, Qt::white, Qt::black, 16, 3, 56);
    drawButton(p, pl, QStringLiteral("+"), Qt::black, Qt::white, Qt::black, 16, 3, 56);
    text(p, QRect(mn.right(), cr.top(), pl.left() - mn.right(), cr.height()), Qt::AlignCenter, val, 52, true);
    addHit(mn, [step] { step(-1); }); addHit(pl, [step] { step(1); });
}

void Renderer::drawRefreshTest(QPainter &p, const QRect &area)
{
    int y = area.top() + 24;
    static const char *names[] = {"UFAST", "FAST", "ANIMATE", "CONTENT", "UI"};
    const int cur = m_testMode;
    text(p, QRect(PAD, y, W - 2 * PAD, 150), Qt::AlignLeft | Qt::TextWordWrap, QStringLiteral("Refresh test. Tap a mode: this whole screen is redrawn with that qtfb waveform (numbers from qtfb common.h). Compare the colour patches and the text, then tell the developer which mode looks best."), 38, false, QColor("#444"));
    y += 170;
    text(p, QRect(PAD, y, W - 2 * PAD, 60), Qt::AlignVCenter, cur < 0 ? QStringLiteral("Last mode sent: app default for this screen (%1)").arg(QString::fromLatin1(names[refreshMode()])) : QStringLiteral("Last mode sent: %1 (%2)%3").arg(QString::fromLatin1(names[cur])).arg(cur).arg(m_wantFull ? QStringLiteral(" + full refresh") : QString()), 42, true);
    y += 80;
    static const char *sw[] = {"#d00000", "#e86a00", "#f2c200", "#0a8a0a", "#00a0b0", "#1040d0", "#7020c0", "#d0108a"};
    const int sw_w = (W - 2 * PAD) / 8;
    for (int i = 0; i < 8; ++i) p.fillRect(QRect(PAD + i * sw_w, y, sw_w - 8, 150), QColor(sw[i]));
    y += 160;
    for (int i = 0; i < 8; ++i) p.fillRect(QRect(PAD + i * sw_w, y, sw_w - 8, 90), QColor::fromRgb(i * 255 / 7, i * 255 / 7, i * 255 / 7));
    y += 110;
    for (int i = 0; i < 8; ++i) { const QColor c = QColor(sw[i]).lighter(170); p.fillRect(QRect(PAD + i * sw_w, y, sw_w - 8, 90), c); }
    y += 120;
    text(p, QRect(PAD, y, W - 2 * PAD, 140), Qt::AlignLeft | Qt::TextWordWrap, QStringLiteral("The quick brown fox jumps over the lazy dog. Cardi/o- heart. 0123456789"), 52, false, Qt::black);
    y += 160;
    for (int m = 0; m <= 5; ++m) {
        const QRect r(PAD, y, W - 2 * PAD, 130);
        const bool full = m == 5, on = full ? (m_wantFull) : cur == m;
        const QString label = full ? QStringLiteral("3  CONTENT + request full refresh (flashes the whole screen)") : QStringLiteral("%1  %2").arg(m).arg(QString::fromLatin1(names[m]));
        drawButton(p, r, label, Qt::black, on ? Qt::black : Qt::white, on ? Qt::white : Qt::black, 24, 3, 48);
        addHit(r, [this, m, full] { m_testMode = full ? REFRESH_MODE_CONTENT : m; if (full) requestFullRefresh(); else scheduleRender(); });
        y += 150;
    }
}

void Renderer::drawSettingsView(QPainter &p, const QRect &area)
{
    if (m_refreshTest) { drawRefreshTest(p, area); return; }
    int y = area.top() + 24 - m_scroll;
    p.save(); p.setClipRect(area);
    const QRect clip = area;
    auto hit = [&](const QRect &r, std::function<void()> fn) { addHit(r.intersected(clip), std::move(fn)); };
    auto heading = [&](const QString &s) { text(p, QRect(PAD + 6, y, W, 64), Qt::AlignVCenter, s, 38, true, QColor("#777")); y += 70; };
    auto row = [&](const QString &title, const QString &desc, int ctlW, std::function<void(const QRect &)> ctl) {
        const int tw = W - 2 * PAD - 80 - ctlW - 20;
        QFont f; f.setPixelSize(36);
        const int dh = QFontMetrics(f).boundingRect(QRect(0, 0, tw, 3000), Qt::TextWordWrap, desc).height();
        const QRect box(PAD, y, W - 2 * PAD, qMax(150, 28 + 64 + dh + 28));
        p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(QPen(Qt::black, 3)); p.setBrush(Qt::white);
        p.drawRoundedRect(QRectF(box).adjusted(1.5, 1.5, -1.5, -1.5), 26, 26); p.restore();
        text(p, QRect(box.left() + 40, box.top() + 20, tw, 64), Qt::AlignVCenter, title, 50, true);
        text(p, QRect(box.left() + 40, box.top() + 86, tw, dh + 4), Qt::AlignLeft | Qt::TextWordWrap, desc, 36, false, QColor("#444"));
        ctl(QRect(box.right() - 40 - ctlW, box.top(), ctlW, box.height()));
        y += box.height() + 24;
    };
    auto btn = [&](const QRect &cr, int slot, int cnt, const QString &t, std::function<void()> fn, int w = 230) {
        const int x = cr.right() - (cnt - slot) * w - (cnt - 1 - slot) * 20 + 1;
        const QRect r(x, cr.center().y() - 42, w, 84);
        drawButton(p, r, t, Qt::black, Qt::white, Qt::black, 18, 3, 38); hit(r, fn);
    };
    auto toggle = [&](const QString &title, const QString &desc, bool on, std::function<void()> fn) {
        row(title, desc, 150, [&](const QRect &cr) { drawToggle(p, QRect(cr.left(), cr.center().y() - 38, 150, 76), on); hit(cr, fn); });
    };

    heading(QStringLiteral("Scheduling"));
    row(QStringLiteral("FSRS scheduler"), QStringLiteral("Uses AI-based scheduling instead of the default algorithm, for every deck in this collection."), 150,
        [&](const QRect &cr) { const QRect t(cr.left(), cr.center().y() - 38, 150, 76); drawToggle(p, t, m_anki->fsrs()); hit(cr, [this] { m_anki->toggleFsrs(); }); });
    if (m_anki->fsrs())
        row(QStringLiteral("Desired retention"), QStringLiteral("How likely you want to remember a card when it comes due. Higher means more reviews. Shared by decks using the same options preset."), 400,
            [&](const QRect &cr) { drawStepper(p, cr, QStringLiteral("%1%").arg(qRound(m_anki->retention() * 100)), [this](int d) { m_anki->stepRetention(d); }); });
    heading(QStringLiteral("AnkiWeb account"));
    const bool in = m_anki->loggedIn();
    const QString srv = m_anki->syncEndpoint().isEmpty() ? QStringLiteral("AnkiWeb") : m_anki->syncEndpoint();
    row(in ? m_anki->syncUser() : QStringLiteral("Not signed in"),
        in ? QStringLiteral("Signed in to ") + srv : QStringLiteral("Sign in to sync. Leave the server empty for AnkiWeb, or enter a custom sync server."), 480,
        [&](const QRect &cr) {
            if (in) { btn(cr, 0, 2, QStringLiteral("Sync now"), [this] { m_anki->startSync(); }); btn(cr, 1, 2, QStringLiteral("Sign out"), [this] { m_anki->logout(); }); }
            else btn(cr, 0, 1, QStringLiteral("Sign in"), [this] { m_anki->showAccount(); });
        });
    heading(QStringLiteral("Display"));
    toggle(QStringLiteral("Color display"), QStringLiteral("Turn off for black-and-white tablets, or for faster screen updates on Paper Pro."), m_anki->colorDisplay(),
           [this] { m_anki->setColorDisplay(!m_anki->colorDisplay()); });
    toggle(QStringLiteral("Simplify cards"), QStringLiteral("Cleans cards for the e-ink screen as they are drawn: no repeated question, no nested boxes, no deck path or tag line, no Front/Back labels, stronger colours. Your cards are not changed."), m_anki->simplifyCards,
           [this] { m_anki->setPref("simplify", !m_anki->simplifyCards); });
    row(QStringLiteral("Full colour refresh"), QStringLiteral("Redraw the whole screen with the slow full-colour waveform after this many cards (0 = never). Clears ghosting and washed-out colour; the screen flashes."), 560,
        [&](const QRect &cr) { drawStepper(p, cr, m_anki->refreshEvery ? QString::number(m_anki->refreshEvery) : QStringLiteral("off"), [this](int d) { m_anki->setPref("refreshEvery", qBound(0, m_anki->refreshEvery + 5 * d, 100)); }); });
    row(QStringLiteral("Refresh screen now"), QStringLiteral("One full-colour refresh of the whole screen. Holding the title bar does the same, on any screen."), 260,
        [&](const QRect &cr) { btn(cr, 0, 1, QStringLiteral("Refresh"), [this] { requestFullRefresh(); }); });
    toggle(QStringLiteral("Write, then reveal"), QStringLiteral("Pen mode: write your answer on the question first. Tapping the card does not reveal it; only Show answer does, and your strokes stay."), m_anki->penReveal,
           [this] { m_anki->setPref("penReveal", !m_anki->penReveal); });
    heading(QStringLiteral("Sync"));
    toggle(QStringLiteral("Sync on open"), QStringLiteral("Sync when the app starts. Only with an account; otherwise nothing happens."), m_anki->syncOnOpen,
           [this] { m_anki->setPref("syncOpen", !m_anki->syncOnOpen); });
    toggle(QStringLiteral("Sync on close"), QStringLiteral("Sync when the app closes, if there are local changes. Closing waits for the sync."), m_anki->syncOnClose,
           [this] { m_anki->setPref("syncClose", !m_anki->syncOnClose); });
    row(QStringLiteral("Last synced"),
        (m_anki->lastSync ? QDateTime::fromSecsSinceEpoch(m_anki->lastSync).toString(QStringLiteral("yyyy-MM-dd HH:mm")) : QStringLiteral("Never"))
            + QStringLiteral("  -  ") + (m_anki->pendingChanges > 0 ? QStringLiteral("local changes waiting to sync") : QStringLiteral("no local changes waiting")), 0, [](const QRect &) {});
    heading(QStringLiteral("Gestures"));
    toggle(QStringLiteral("Swipe to answer"), QStringLiteral("On the question, any swipe shows the answer. On the answer: left Again, down Hard, right Good, up Easy."), m_anki->swipeGrade,
           [this] { m_anki->setPref("swipe", !m_anki->swipeGrade); });
    toggle(QStringLiteral("Tap zones"), QStringLiteral("On the answer, tapping the card body grades by quarter: Again, Hard, Good, Easy from left to right."), m_anki->tapZones,
           [this] { m_anki->setPref("tapZones", !m_anki->tapZones); });
    heading(QStringLiteral("Backups"));
    row(QStringLiteral("Collection backups"), QStringLiteral("Taken automatically before a sync that replaces data or a .colpkg import."), 500,
        [&](const QRect &cr) { btn(cr, 0, 2, QStringLiteral("Back up"), [this] { m_anki->backupNow(); }); btn(cr, 1, 2, QStringLiteral("Restore"), [this] { m_anki->showBackups(); }); });
    row(QStringLiteral("Keep last backups"), QStringLiteral("Older backups are deleted."), 400,
        [&](const QRect &cr) { drawStepper(p, QRect(cr.left(), cr.top(), cr.width(), cr.height()), QString::number(m_anki->backupKeep), [this](int d) { m_anki->backupKeepStep(d); }); });
    heading(QStringLiteral("Import"));
    row(QStringLiteral("Import deck file"), QStringLiteral("Add .apkg or .colpkg files copied to ") + m_anki->importDir(), 260,
        [&](const QRect &cr) { btn(cr, 0, 1, QStringLiteral("Import"), [this] { m_anki->showImport(); }); });
    text(p, QRect(0, y + 10, W, 50), Qt::AlignCenter, QStringLiteral("RmAnki"), 34, true, QColor("#555"));
    hit(QRect(W / 2 - 200, y, 400, 70), [this] { m_refreshTest = true; m_testMode = -1; scheduleRender(); }); // hidden: tap the footer for the Refresh test
    p.restore();
    m_scrollMax = qMax(0, y + m_scroll + 80 - H);
    if (m_scrollMax > 0) p.fillRect(W - 12, area.top() + int(double(m_scroll) / m_scrollMax * (area.height() - 200)), 8, 160, Qt::black);
}

// ---- forms (new deck, rename, add cards, edit card) ----
void Renderer::drawFormView(QPainter &p, const QRect &area)
{
    const QString kind = m_anki->formKind;
    int y = area.top() + 14;
    text(p, QRect(PAD, y, W - 2 * PAD, 60), Qt::AlignVCenter, m_anki->formInfo, 38, true, kind == "edit" || kind == "add" ? col("#1f7a1e") : Qt::black);
    y += 70;
    if (kind == "add") {
        text(p, QRect(PAD, y, 260, 100), Qt::AlignVCenter, QStringLiteral("Type"), 44, true);
        const QRect r(PAD + 260, y, W - 2 * PAD - 260, 100);
        drawButton(p, r, m_anki->formNotetype + QStringLiteral("   ›"), Qt::black, Qt::white, Qt::black, 16, 3, 44);
        addHit(r, [this] { m_anki->cycleNotetype(); });
        y += 120;
    }
    const int n = m_anki->form.size(), bw = W - 2 * PAD - 260;
    QFont f; f.setPixelSize(42);
    for (int i = 0; i < n; ++i) {
        const bool fo = m_anki->formFocus == i;
        const QString v = m_anki->form[i] + (fo ? QStringLiteral("|") : QString());
        const int flags = Qt::TextWordWrap | Qt::TextWrapAnywhere | Qt::AlignLeft | Qt::AlignTop;
        const int need = QFontMetrics(f).boundingRect(QRect(0, 0, bw - 32, 5000), flags, v).height() + 40;
        const int h = qBound(100, need, n <= 3 ? 260 : 110);
        const QRect box(PAD + 260, y, bw, h);
        text(p, QRect(PAD, y, 250, 100), Qt::AlignVCenter, m_anki->formLabels.value(i), 40, true);
        p.save(); p.setPen(QPen(Qt::black, fo ? 6 : 2)); p.setBrush(Qt::white); p.drawRect(box); p.restore();
        p.save(); p.setClipRect(box.adjusted(4, 4, -4, -4)); // long text: show the end where the caret is
        const int th = QFontMetrics(f).boundingRect(QRect(0, 0, bw - 32, 5000), flags, v).height();
        text(p, QRect(box.left() + 16, box.top() + 18 - qMax(0, th + 36 - h), bw - 32, qMax(th, h)), flags, v, 42);
        p.restore();
        addHit(box, [this, i] { m_anki->formFocus = i; scheduleRender(); });
        y += h + 20;
    }
    const int by = KB_TOP - 130;
    const QString ok = kind == "newdeck" ? QStringLiteral("Create") : kind == "rename" ? QStringLiteral("Rename") : kind == "add" ? QStringLiteral("Add") : QStringLiteral("Save");
    const QRect okR(PAD, by, 420, 110), c2(PAD + 460, by, 360, 110), c3(PAD + 860, by, 420, 110);
    p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); p.setBrush(Qt::black); p.drawRoundedRect(okR, 22, 22); p.restore();
    text(p, okR, Qt::AlignCenter, ok, 46, true, Qt::white);
    drawButton(p, c2, kind == "add" ? QStringLiteral("Done") : m_anki->formSaved ? QStringLiteral("Close") : QStringLiteral("Cancel"), Qt::black, Qt::white, Qt::black, 22, 3, 46);
    addHit(okR, [this] { m_anki->formSubmit(); });
    addHit(c2, [this] { m_anki->formClose(); });
    if (kind == "edit" && m_anki->formSaved) { drawButton(p, c3, QStringLiteral("Undo edit"), Qt::black, Qt::white, Qt::black, 22, 3, 46); addHit(c3, [this] { m_anki->formUndo(); }); }
    drawKeyboard(p, KB_TOP);
}

void Renderer::drawMoveView(QPainter &p, const QRect &area)
{
    const auto ch = m_anki->deckChoices();
    const int rowH = 110;
    m_scrollMax = qMax(0, ch.size() * rowH + 40 - area.height());
    m_scroll = qBound(0, m_scroll, m_scrollMax);
    p.save(); p.setClipRect(area);
    for (int i = 0; i < ch.size(); ++i) {
        const QRect r(0, area.top() + i * rowH - m_scroll, W, rowH);
        if (r.bottom() < area.top() || r.top() > area.bottom()) continue;
        text(p, r.adjusted(PAD + 10, 0, -PAD, 0), Qt::AlignVCenter, ch[i].second, 46, true);
        p.fillRect(PAD, r.bottom() - 1, W - 2 * PAD, 2, HAIR);
        addHit(r.intersected(area), [this, i] { m_anki->moveTo(i); });
    }
    p.restore();
}

// ---- statistics ----
void Renderer::drawStatsView(QPainter &p, const QRect &area)
{
    const QJsonObject st = m_anki->stats;
    const bool colour = m_anki->colorDisplay();
    int y = area.top() + 16;
    auto pct = [](const QJsonValue &v) { return v.isNull() || v.isUndefined() ? QStringLiteral("—") : QStringLiteral("%1%").arg(qRound(v.toDouble())); };
    const QJsonObject ra = st["retention_all"].toObject(), sk = st["streak"].toObject();
    const int tw = (W - 2 * PAD - 40) / 3;
    const QString vals[3] = {pct(ra["month"].toObject()["pct"]), pct(ra["all_time"].toObject()["pct"]), QStringLiteral("%1 d").arg(sk["current"].toInt())};
    const QString labs[3] = {QStringLiteral("Retention, 30 days"), QStringLiteral("Retention, all time"), QStringLiteral("Streak (best %1)").arg(sk["longest"].toInt())};
    for (int k = 0; k < 3; ++k) {
        const QRect r(PAD + k * (tw + 20), y, tw, 170);
        p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(QPen(Qt::black, 3)); p.setBrush(Qt::white); p.drawRoundedRect(r.adjusted(2, 2, -2, -2), 26, 26); p.restore();
        text(p, QRect(r.left(), r.top() + 14, r.width(), 90), Qt::AlignCenter, vals[k], 68, true);
        text(p, QRect(r.left(), r.top() + 108, r.width(), 50), Qt::AlignCenter, labs[k], 32, false, QColor("#555"));
    }
    y += 200;
    // forecast
    const QJsonArray fc = st["forecast"].toArray();
    text(p, QRect(PAD, y, 900, 60), Qt::AlignVCenter, QStringLiteral("Reviews due, next 30 days"), 40, true);
    text(p, QRect(W / 2, y, W / 2 - PAD, 60), Qt::AlignVCenter | Qt::AlignRight, QStringLiteral("Overdue: %1").arg(st["overdue"].toInt()), 34, false, QColor("#555"));
    y += 70;
    int mx = 1; for (const auto &v : fc) mx = qMax(mx, v.toInt());
    const QRect ch(PAD + 70, y + 10, W - 2 * PAD - 70, 280);
    const double bwid = double(ch.width()) / qMax(1, fc.size());
    p.fillRect(ch.left(), ch.bottom(), ch.width(), 3, Qt::black);
    for (int i = 0; i < fc.size(); ++i) {
        const int h = int(ch.height() * double(fc[i].toInt()) / mx);
        if (h > 0) p.fillRect(QRectF(ch.left() + i * bwid + 3, ch.bottom() - h, bwid - 6, h), col("#3b5bdb"));
    }
    text(p, QRect(PAD, ch.top() - 14, 66, 40), Qt::AlignRight | Qt::AlignVCenter, QString::number(mx), 30, false, QColor("#555"));
    for (int i : {0, 10, 20, 29})
        text(p, QRect(int(ch.left() + i * bwid) - 40, ch.bottom() + 6, int(bwid) + 80, 44), Qt::AlignHCenter | Qt::AlignTop, i == 0 ? QStringLiteral("today") : QStringLiteral("+%1d").arg(i), 30, false, QColor("#555"));
    y = ch.bottom() + 70;
    // heatmap, 12 weeks (monochrome: hatch patterns, not just shades)
    text(p, QRect(PAD, y, 900, 60), Qt::AlignVCenter, QStringLiteral("Reviews, last 12 weeks"), 40, true);
    const QJsonArray rv = st["reviews"].toArray();
    int rmax = 1; for (const auto &v : rv) rmax = qMax(rmax, v.toObject()["count"].toInt());
    static const char *shade[5] = {"#ffffff", "#d3f0cc", "#9bd99a", "#4fae5a", "#1b6e34"};
    static const Qt::BrushStyle pat[5] = {Qt::NoBrush, Qt::Dense7Pattern, Qt::Dense5Pattern, Qt::Dense3Pattern, Qt::SolidPattern};
    auto cell = [&](const QRect &r, int lvl, bool today) {
        p.save();
        p.setPen(Qt::NoPen); p.setBrush(colour ? QBrush(QColor(shade[lvl])) : QBrush(Qt::white)); p.drawRect(r);
        if (!colour && lvl) { p.setBrush(QBrush(Qt::black, pat[lvl])); p.drawRect(r); }
        p.setBrush(Qt::NoBrush); p.setPen(QPen(today ? Qt::black : QColor(lvl ? "#555" : "#bbb"), today ? 5 : 2)); p.drawRect(r);
        p.restore();
    };
    { // legend: less .. more
        const int lx = W - PAD - 5 * 52 - 190;
        text(p, QRect(lx - 100, y, 96, 60), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("less"), 30, false, QColor("#555"));
        for (int l = 0; l < 5; ++l) cell(QRect(lx + l * 52, y + 10, 40, 40), l, false);
        text(p, QRect(lx + 5 * 52 + 4, y, 130, 60), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("more"), 30, false, QColor("#555"));
    }
    y += 70;
    if (!rv.isEmpty()) {
        const int dow0 = QDate::fromString(rv[0].toObject()["date"].toString(), QStringLiteral("yyyy-MM-dd")).dayOfWeek() - 1;
        const int cs = 96, gap = 10, x0 = PAD + 90;
        static const char *dn[7] = {"Mon", "", "Wed", "", "Fri", "", "Sun"};
        for (int r = 0; r < 7; ++r) text(p, QRect(PAD, y + r * (cs + gap), 86, cs), Qt::AlignRight | Qt::AlignVCenter, QString::fromLatin1(dn[r]), 28, false, QColor("#555"));
        for (int k = 0; k < rv.size(); ++k) {
            const QJsonObject o = rv[k].toObject(); const int pos = dow0 + k, c = o["count"].toInt();
            const int lvl = c == 0 ? 0 : qBound(1, int(std::ceil(4.0 * c / rmax)), 4);
            cell(QRect(x0 + (pos / 7) * (cs + gap), y + (pos % 7) * (cs + gap), cs, cs), lvl, k == rv.size() - 1);
        }
        y += 7 * (cs + gap) + 20;
    }
    // cards by state
    const QJsonObject cd = st["cards"].toObject();
    text(p, QRect(PAD, y, 900, 60), Qt::AlignVCenter, QStringLiteral("Cards by state (%1)").arg(cd["total"].toInt()), 40, true);
    y += 70;
    struct S { const char *key, *name, *colr; Qt::BrushStyle pat; };
    static const S ss[6] = {{"new", "New", "#2f6fdb", Qt::BDiagPattern}, {"learning", "Learning", "#c2185b", Qt::FDiagPattern}, {"young", "Young", "#7fc97f", Qt::Dense6Pattern},
                            {"mature", "Mature", "#1f7a3a", Qt::SolidPattern}, {"suspended", "Suspended", "#f0c000", Qt::CrossPattern}, {"buried", "Buried", "#888888", Qt::HorPattern}};
    auto sw = [&](const QRect &r, const S &s) {
        p.save(); p.setPen(QPen(Qt::black, 2)); p.setBrush(colour ? QBrush(QColor(s.colr)) : QBrush(Qt::white)); p.drawRect(r);
        if (!colour) { p.setBrush(QBrush(Qt::black, s.pat)); p.drawRect(r); }
        p.restore();
    };
    const int total = qMax(1, cd["total"].toInt()), barW = W - 2 * PAD; int bx = PAD;
    for (const S &s : ss) {
        const int w = int(double(barW) * cd[s.key].toInt() / total);
        if (w > 0) { sw(QRect(bx, y, w, 70), s); bx += w; }
    }
    y += 90;
    for (int k = 0; k < 6; ++k) {
        const int x = PAD + (k % 3) * 520, yy = y + (k / 3) * 64;
        sw(QRect(x, yy + 8, 40, 40), ss[k]);
        text(p, QRect(x + 56, yy, 450, 56), Qt::AlignVCenter, QStringLiteral("%1  %2").arg(QString::fromLatin1(ss[k].name)).arg(cd[ss[k].key].toInt()), 36);
    }
}

// ---- study options ----
void Renderer::drawOptionsView(QPainter &p, const QRect &area)
{
    int y = area.top() + 20;
    const QJsonObject o = m_anki->opt;
    text(p, QRect(PAD, y, W - 2 * PAD, 60), Qt::AlignVCenter, QStringLiteral("Preset: %1 (used by %2 deck%3)").arg(o["preset_name"].toString()).arg(o["preset_use_count"].toInt()).arg(o["preset_use_count"].toInt() == 1 ? "" : "s"), 38, false, QColor("#555"));
    y += 80;
    auto row = [&](const QString &t, const QString &d, std::function<void(const QRect &)> ctl) {
        const QRect box(PAD, y, W - 2 * PAD, 170);
        p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(QPen(Qt::black, 3)); p.setBrush(Qt::white); p.drawRoundedRect(QRectF(box).adjusted(1.5, 1.5, -1.5, -1.5), 26, 26); p.restore();
        text(p, QRect(box.left() + 40, box.top() + 20, 880, 64), Qt::AlignVCenter, t, 48, true);
        text(p, QRect(box.left() + 40, box.top() + 88, 880, 60), Qt::AlignVCenter, d, 32, false, QColor("#444"));
        ctl(QRect(box.right() - 40 - 480, box.top(), 480, box.height()));
        y += 194;
    };
    struct St { const char *key, *title, *desc; int step; };
    static const St st[3] = {{"new_per_day", "New cards per day", "Applies to the whole preset unless 'this deck only' is on.", 5},
                             {"reviews_per_day", "Maximum reviews per day", "Steps of 20.", 20},
                             {"learn_ahead_minutes", "Learn ahead limit (minutes)", "Collection-wide setting.", 5}};
    for (const St &s : st)
        row(QString::fromLatin1(s.title), QString::fromLatin1(s.desc), [&, s](const QRect &cr) {
            drawStepper(p, cr, QString::number(o[s.key].toInt()), [this, s](int d) { m_anki->optStep(QString::fromLatin1(s.key), d * s.step); }); });
    row(QStringLiteral("New card order"), QStringLiteral("Tap to switch."), [&](const QRect &cr) {
        const QRect r(cr.left(), cr.center().y() - 42, cr.width(), 84);
        drawButton(p, r, o["new_order"].toInt() ? QStringLiteral("Random") : QStringLiteral("Sequential"), Qt::black, Qt::white, Qt::black, 18, 3, 42); addHit(r, [this] { m_anki->optToggleOrder(); }); });
    row(QStringLiteral("This deck only"), o["preset_use_count"].toInt() > 1 ? QStringLiteral("Copies the shared preset for this deck.") : QStringLiteral("Preset is not shared; nothing to copy."), [&](const QRect &cr) {
        drawToggle(p, QRect(cr.right() - 149, cr.center().y() - 38, 150, 76), m_anki->optThisDeck); addHit(cr, [this] { m_anki->optThisDeck = !m_anki->optThisDeck; scheduleRender(); }); });
    const QRect ok(PAD, y + 10, 420, 110), cn(PAD + 460, y + 10, 360, 110);
    p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); p.setBrush(Qt::black); p.drawRoundedRect(ok, 22, 22); p.restore();
    text(p, ok, Qt::AlignCenter, QStringLiteral("Save"), 46, true, Qt::white);
    drawButton(p, cn, QStringLiteral("Cancel"), Qt::black, Qt::white, Qt::black, 22, 3, 46);
    addHit(ok, [this] { m_anki->optSave(); }); addHit(cn, [this] { m_anki->showDecks(); });
}

// ---- backups list ----
void Renderer::drawBackupsView(QPainter &p, const QRect &area)
{
    const QRect now(PAD, area.top() + 16, 520, 100);
    p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); p.setBrush(Qt::black); p.drawRoundedRect(now, 22, 22); p.restore();
    text(p, now, Qt::AlignCenter, QStringLiteral("Back up now"), 46, true, Qt::white);
    addHit(now, [this] { m_anki->backupNow(); });
    text(p, QRect(now.right() + 30, now.top(), W - now.right() - 30 - PAD, 100), Qt::AlignVCenter | Qt::AlignRight, QStringLiteral("Keeping the last %1").arg(m_anki->backupKeep), 38, false, QColor("#555"));
    const int top = now.bottom() + 30, rowH = 140;
    p.fillRect(PAD, top - 2, W - 2 * PAD, 2, HAIR);
    const QVariantList bl = m_anki->backups;
    if (bl.isEmpty()) text(p, QRect(0, top + 200, W, 100), Qt::AlignCenter, QStringLiteral("No backups yet."), 48, false, QColor("#555"));
    m_scrollMax = qMax(0, bl.size() * rowH + 40 - (H - top)); m_scroll = qBound(0, m_scroll, m_scrollMax);
    const QRect list(0, top, W, H - top);
    p.save(); p.setClipRect(list);
    for (int i = 0; i < bl.size(); ++i) {
        const QVariantMap b = bl[i].toMap();
        const QRect r(0, top + i * rowH - m_scroll, W, rowH);
        if (r.bottom() < top || r.top() > H) continue;
        const QString name = b["name"].toString(); const bool ask = m_anki->restoreConfirm == name;
        const QRect rs(W - PAD - 420, r.center().y() - 45, 420, 90);
        text(p, QRect(PAD, r.top() + 14, rs.left() - PAD - 20, 60), Qt::AlignVCenter, QDateTime::fromSecsSinceEpoch(b["time"].toLongLong()).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")), 44, true);
        text(p, QRect(PAD, r.top() + 76, rs.left() - PAD - 20, 50), Qt::AlignVCenter, QStringLiteral("%1  -  %2 KB").arg(name).arg(b["size"].toLongLong() / 1024), 30, false, QColor("#666"));
        drawButton(p, rs, ask ? QStringLiteral("Tap again: restore") : QStringLiteral("Restore"), Qt::black, ask ? QColor(Qt::black) : QColor(Qt::white), ask ? QColor(Qt::white) : QColor(Qt::black), 18, 3, ask ? 36 : 42);
        addHit(rs.intersected(list), [this, name] { m_anki->backupRestore(name); });
        p.fillRect(PAD, r.bottom() - 1, W - 2 * PAD, 2, HAIR);
    }
    p.restore();
}

// ---- card menu popup (study, preview, list rows, search results) ----
void Renderer::openCardMenu(const QVariantMap &c, const QRect &anchor)
{
    const qint64 id = c["id"].toLongLong(); const QString st = m_anki->currentState();
    const bool susp = c["suspended"].toBool(), bury = c["buried"].toBool(), study = st == "STUDY", prev = st == "PREVIEW";
    const int flag = c["flag"].toInt();
    m_pop.clear(); m_popAnchor = anchor;
    if (!study && !prev) m_pop.push_back({QStringLiteral("Preview"), [this, id] { m_anki->previewCard(id); }});
    m_pop.push_back({QStringLiteral("Edit"), [this, id, st] { m_anki->openEdit(id, st); }});
    m_pop.push_back({susp ? QStringLiteral("Unsuspend") : QStringLiteral("Suspend"), [this, id, susp] { m_anki->cardAction(id, "suspend", susp ? 0 : 1); }});
    m_pop.push_back({bury ? QStringLiteral("Unbury") : QStringLiteral("Bury until tomorrow"), [this, id, bury] { if (bury) m_anki->cardAction(id, "suspend", 0); else m_anki->cardAction(id, "bury"); }});
    PopItem fl; fl.flags = true; fl.curFlag = flag; fl.flagFn = [this, id, flag](int n) { m_anki->cardAction(id, "flag", n == flag ? 0 : n); };
    m_pop.push_back(fl);
    const bool ask = m_rowConfirm == id && !study; // study screen: row confirm id unused, use it too
    const bool ask2 = m_rowConfirm == id;
    Q_UNUSED(ask);
    m_pop.push_back({ask2 ? QStringLiteral("Tap again to delete") : QStringLiteral("Delete card"), [this, c, anchor, id, ask2] {
        if (!ask2) { m_rowConfirm = id; openCardMenu(c, anchor); } else { m_rowConfirm = 0; m_anki->cardAction(id, "delete"); } }, true});
    scheduleRender();
}

void Renderer::drawPopup(QPainter &p)
{
    const int w = 700, ih = 120, fh = 170;
    int h = 0; for (const PopItem &i : m_pop) h += i.flags ? fh : ih;
    const QRect box(qBound(20, m_popAnchor.right() - w, W - w - 20), qBound(HDR_H + 10, m_popAnchor.bottom() + 10, H - h - 30), w, h);
    QVector<HitRect> hits;
    p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(QPen(Qt::black, 3)); p.setBrush(Qt::white); p.drawRoundedRect(box, 22, 22); p.restore();
    int y = box.top();
    for (int k = 0; k < m_pop.size(); ++k) {
        const PopItem &it = m_pop[k];
        const QRect r(box.left(), y, w, it.flags ? fh : ih); y += r.height();
        if (k) p.fillRect(r.left() + 24, r.top(), r.width() - 48, 2, HAIR);
        if (it.flags) {
            text(p, QRect(r.left() + 40, r.top() + 6, 400, 50), Qt::AlignVCenter, QStringLiteral("Flag"), 34, false, QColor("#555"));
            for (int f = 1; f <= 7; ++f) {
                const QRect s(r.left() + 24 + (f - 1) * 93, r.top() + 60, 80, 80);
                const bool cur = it.curFlag == f;
                p.save(); p.setRenderHint(QPainter::Antialiasing); p.setPen(QPen(Qt::black, cur ? 8 : 2)); p.setBrush(flagColor(f)); p.drawRoundedRect(s, 14, 14); p.restore();
                text(p, s, Qt::AlignCenter, QString::number(f), 38, true, Qt::white);
                auto fn = it.flagFn;
                hits.push_back({s, [this, fn, f] { m_pop.clear(); fn(f); scheduleRender(); }});
            }
        } else {
            text(p, r.adjusted(40, 0, -20, 0), Qt::AlignVCenter, it.label, 46, it.danger, it.danger ? col("#b3261e") : Qt::black);
            auto fn = it.fn;
            hits.push_back({r, [this, fn] { m_pop.clear(); fn(); scheduleRender(); }});
        }
    }
    hits.push_back({QRect(0, 0, W, H), [this] { m_pop.clear(); m_rowConfirm = 0; scheduleRender(); }});
    m_hitRects = hits + m_hitRects;
}

void Renderer::drawAccountView(QPainter &p, const QRect &area)
{
    QFont f; f.setPixelSize(FS_SMALL); p.setFont(f); p.setPen(Qt::black);
    const bool in = m_anki->loggedIn();
    const QString srv = m_anki->syncEndpoint().isEmpty() ? QStringLiteral("AnkiWeb") : m_anki->syncEndpoint();
    text(p, QRect(MARGIN, area.top() + 10, W - MARGIN * 2, 100), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextWordWrap,
         in ? QStringLiteral("Logged in as %1 on %2. Only the auth key is stored.").arg(m_anki->syncUser(), srv)
            : QStringLiteral("Log in once. The password is not stored. Server empty = AnkiWeb."), FS_SMALL);
    int y = area.top() + 140;
    if (!in) {
        static const char *labels[3] = {"User", "Password", "Server"};
        for (int i = 0; i < 3; ++i, y += 120) {
            QString v = m_anki->field(i);
            if (i == 1) v = QString(v.size(), QChar(0x2022));
            const QRect box(MARGIN + 300, y, W - MARGIN * 2 - 300, 100);
            text(p, QRect(MARGIN, y, 300, 100), Qt::AlignVCenter, QString::fromLatin1(labels[i]), FS_NORMAL);
            p.save(); p.setPen(QPen(Qt::black, m_anki->focusField() == i ? 6 : 2)); p.setBrush(Qt::white); p.drawRect(box); p.restore();
            text(p, box.adjusted(16, 0, -16, 0), Qt::AlignVCenter | Qt::AlignLeft, v + (m_anki->focusField() == i ? QStringLiteral("|") : QString()), FS_NORMAL);
            addHit(box, [this, i] { m_anki->focus(i); });
        }
        QRect lr(MARGIN, y + 10, 500, 110);
        drawButton(p, lr, QStringLiteral("Log in"), Qt::black, Qt::white, Qt::black); addHit(lr, [this] { m_anki->login(); });
        drawKeyboard(p, KB_TOP);
    } else {
        QRect o(MARGIN, y, 500, 110), s(MARGIN + 540, y, 500, 110);
        drawButton(p, o, QStringLiteral("Log out"), Qt::black, Qt::white, Qt::black); addHit(o, [this] { m_anki->logout(); });
        drawButton(p, s, QStringLiteral("Sync now"), Qt::black, Qt::white, Qt::black); addHit(s, [this] { m_anki->startSync(); });
    }
}

void Renderer::drawKeyboard(QPainter &p, int top)
{
    static const QStringList L[3] = {
        {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"},
        {"1234567890", "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"},
        {"1234567890", "@#$%&*()!?", "-_=+:;/.,'", "~\"<>[]{}\\|"}};
    const int kw = (W - MARGIN * 2) / 10, kh = 120;
    auto key = [&](const QRect &r, const QString &label, std::function<void()> fn) {
        drawButton(p, r.adjusted(4, 4, -4, -4), label, Qt::black, Qt::white, Qt::black, 12, 2, FS_NORMAL);
        addHit(r, std::move(fn));
    };
    for (int row = 0; row < 4; ++row) {
        const QString s = L[m_kbLayer][row];
        const int x0 = MARGIN + (10 - s.size()) * kw / 2;
        for (int i = 0; i < s.size(); ++i) {
            const QString ch(s[i]);
            key(QRect(x0 + i * kw, top + row * 130, kw, kh), ch, [this, ch] {
                m_anki->typeText(ch); if (m_kbLayer == 1) m_kbLayer = 0; scheduleRender(); });
        }
    }
    const int y = top + 4 * 130;
    key(QRect(MARGIN, y, kw * 2, kh), m_kbLayer == 1 ? QStringLiteral("abc") : QStringLiteral("SHIFT"), [this] { m_kbLayer = m_kbLayer == 1 ? 0 : 1; scheduleRender(); });
    key(QRect(MARGIN + kw * 2, y, kw * 2, kh), m_kbLayer == 2 ? QStringLiteral("abc") : QStringLiteral("#+="), [this] { m_kbLayer = m_kbLayer == 2 ? 0 : 2; scheduleRender(); });
    key(QRect(MARGIN + kw * 4, y, kw * 4, kh), QStringLiteral("space"), [this] { m_anki->typeText(" "); });
    key(QRect(MARGIN + kw * 8, y, kw * 2, kh), QStringLiteral("⌫"), [this] { m_anki->backspace(); });
}

void Renderer::handleTouch(int x, int y, int inputType)
{
    if (inputType == INPUT_TOUCH_PRESS) {
        m_touchDown = QPoint(x, y); m_dragged = false; m_pressPoint = m_touchDown;
        if (y < HDR_H && x > 120 && x < 800) m_longPress.start(); // title: hold for a full-colour refresh
    } else if (inputType == INPUT_TOUCH_RELEASE) {
        m_longPress.stop();
        if (m_dragged) return;
        if (!m_toast.isEmpty()) { m_toast.clear(); scheduleRender(); }
        const QPoint d = QPoint(x, y) - m_pressPoint;
        if (m_anki->swipeGrade && m_anki->currentState() == "STUDY" && m_pop.isEmpty() && d.manhattanLength() >= 200) {
            if (!m_answerRevealed) reveal();
            else if (qAbs(d.x()) >= qAbs(d.y())) m_anki->answerCard(d.x() < 0 ? 1 : 3); // left Again, right Good
            else m_anki->answerCard(d.y() < 0 ? 4 : 2);                                   // up Easy, down Hard
            return;
        }
        if (d.manhattanLength() < 30) {
            for (const auto &hr : m_hitRects) {
                if (hr.rect.contains(x, y)) {
                    hr.action();
                    return;
                }
            }
        }
    } else if (inputType == INPUT_TOUCH_UPDATE) {
        if ((QPoint(x, y) - m_pressPoint).manhattanLength() > 30) m_longPress.stop();
        const QString s = m_anki->currentState();
        const bool list = s == "IMPORT" || s == "DECKS" || s == "CARDS" || s == "SETTINGS" || s == "MOVE" || s == "BACKUPS" || s == "SEARCH";
        if (list && m_menuDeck < 0 && m_pop.isEmpty()) {
            const int dy = m_touchDown.y() - y;
            if (m_dragged || qAbs(dy) > 20) {
                m_dragged = true;
                m_scroll = qBound(0, m_scroll + dy, m_scrollMax);
                m_touchDown.setY(y);
                scheduleRender();
            }
        }
    }
}
