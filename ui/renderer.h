#pragma once

#include "coreclient.h"
#include "htmlview.h"
#include "penthread.h"
#include "simplify.h"

#include <QImage>
#include <QObject>
#include <QPainter>
#include <QPoint>
#include <QRect>
#include <QTimer>
#include <QVector>

class Renderer : public QObject
{
    Q_OBJECT

public:
    explicit Renderer(CoreClient *anki,
                      PenThread *penThread,
                      int width, int height,
                      QObject *parent = nullptr);
    ~Renderer() = default;

    void handleTouch(int x, int y, int inputType);

    const QImage &canvas() const { return m_canvas; }
    int refreshMode() const;
    // True once after a full-colour refresh was asked for (Settings button, long press on the title, every N cards, Refresh test).
    // main.cpp then follows the complete update with qtfb requestFullRefresh().
    bool takeFullRefresh() { const bool b = m_wantFull; m_wantFull = false; return b; }
    void requestFullRefresh() { m_wantFull = true; scheduleRender(); }

signals:
    void frameReady();

private slots:
    void scheduleRender();

private:
    enum Icon { BACK, CLOSE, PEN, GEAR, SYNC, UNDO, DOTS, CHEV_R, CHEV_D, CHECK, STATS, SEARCH };
    void render();
    void applyCardViews(bool front = true, bool back = true);           // (re)load both card views through the simplifier (setting on/off, new card)
    void drawRefreshTest(QPainter &p, const QRect &area);
    void drawHeader(QPainter &p);
    void drawLoadingView(QPainter &p, const QRect &area);
    void drawErrorView(QPainter &p, const QRect &area);
    void drawDecksView(QPainter &p, const QRect &area);
    void drawDoneView(QPainter &p, const QRect &area);
    void drawStudyView(QPainter &p, const QRect &area);
    void drawPreviewView(QPainter &p, const QRect &area);
    void drawCardsView(QPainter &p, const QRect &area);
    void drawFilteredView(QPainter &p, const QRect &area);
    void drawImportView(QPainter &p, const QRect &area);
    void drawFormView(QPainter &p, const QRect &area);
    void drawMoveView(QPainter &p, const QRect &area);
    void drawStatsView(QPainter &p, const QRect &area);
    void drawOptionsView(QPainter &p, const QRect &area);
    void drawBackupsView(QPainter &p, const QRect &area);
    void drawSearchView(QPainter &p, const QRect &area);
    void drawCardRows(QPainter &p, const QRect &list);
    void drawPopup(QPainter &p);
    void openCardMenu(const QVariantMap &card, const QRect &anchor);
    void reveal();
    QColor flagColor(int f) const;
    void drawStepper(QPainter &p, const QRect &cr, const QString &val, std::function<void(int)> step);
    void drawSettingsView(QPainter &p, const QRect &area);
    void drawAccountView(QPainter &p, const QRect &area);
    void drawSyncView(QPainter &p, const QRect &area);
    void drawKeyboard(QPainter &p, int top);
    void drawDeckMenu(QPainter &p);
    void drawCardFrame(QPainter &p, const QRect &frame, bool showBack);
    void drawIcon(QPainter &p, Icon ic, const QRect &r, const QColor &c);
    void drawButton(QPainter &p, const QRect &r, const QString &label,
                    const QColor &border, const QColor &bg, const QColor &fg,
                    int radius = 24, int borderWidth = 3, int fontSize = -1);
    void text(QPainter &p, const QRect &r, int flags, const QString &s, int px, bool bold = false,
              const QColor &c = Qt::black, bool italic = false, bool underline = false);
    void drawToggle(QPainter &p, const QRect &r, bool on);
    void goBack();
    QColor col(const char *hex) const { return m_anki->colorDisplay() ? QColor(hex) : QColor(Qt::black); }

    static constexpr int W      = 1620;
    static constexpr int H      = 2160;
    static constexpr int HDR_H  = 120;
    static constexpr int PAD    = 36;
    static constexpr int MARGIN = 60;
    static constexpr int KB_TOP = 1400;

    static constexpr int FS_HEADER = 48;
    static constexpr int FS_LARGE  = 72;
    static constexpr int FS_NORMAL = 52;
    static constexpr int FS_SMALL  = 40;
    static constexpr int FS_KEY    = 48;

    CoreClient *m_anki;
    PenThread  *m_penThread;
    QImage      m_canvas;
    HtmlView   *m_frontView;
    HtmlView   *m_backView;
    QTimer      m_renderTimer;

    bool m_answerRevealed  = false;
    bool m_wantFull = false, m_simplifyApplied = true;
    int  m_cardsSinceFull = 0;
    bool m_refreshTest = false; int m_testMode = -1; // hidden Settings > Refresh test (tap the "RmAnki" footer in Settings)
    QTimer m_longPress;
    bool m_confirmUpload = false; // sync prompt: second screen before replacing the server
    int  m_scroll = 0, m_scrollMax = 0;   // current list screen (decks, cards, import); reset on state change
    int  m_deckScroll = 0; QString m_prevState;       // deck list scroll kept while another screen is open
    int  m_kbLayer = 0;                   // keyboard: 0 lower, 1 upper, 2 symbols
    int  m_menuDeck = -1; bool m_menuConfirm = false; QRect m_menuAnchor; // deck overflow menu
    QString m_toast;
    struct PopItem { QString label; std::function<void()> fn; bool danger = false, flags = false; std::function<void(int)> flagFn; int curFlag = 0; };
    QVector<PopItem> m_pop; QRect m_popAnchor; qint64 m_rowConfirm = 0; // m_rowConfirm: card whose Delete awaits a second tap
    QRect m_eraserRect;
    QPoint m_pressPoint, m_touchDown; bool m_dragged = false;

    struct HitRect { QRect rect; std::function<void()> action; };
    QVector<HitRect> m_hitRects;
    void addHit(const QRect &r, std::function<void()> fn) {
        m_hitRects.push_back({r, std::move(fn)});
    }
};
