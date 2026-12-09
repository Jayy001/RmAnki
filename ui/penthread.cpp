#include "penthread.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QPainter>
#include <QPen>

#include <linux/input.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <cmath>
#include <algorithm>

// Pen evdev device
static constexpr const char *PEN_EVDEV = "/dev/input/event2";

// Evdev axis maxima (ABS_X 0-11180 -> 1620px, ABS_Y 0-15340 -> 2160px)
static constexpr float EVDEV_X_MAX = 11180.0f;
static constexpr float EVDEV_Y_MAX = 15340.0f;
static constexpr float PRESSURE_MAX = 4096.0f;       // as in the prototype; unverified on device
static constexpr int   MIN_UPDATE_MS_X10 = 83;        // 120 Hz cap on update messages
static constexpr int   ERASE_RADIUS = 20;

static double usSince(std::chrono::steady_clock::time_point t)
{
    return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t).count();
}

PenThread::PenThread(qtfb::ClientConnection *qtfb, int screenW, int screenH, QObject *parent)
    : QObject(parent), m_qtfb(qtfb), m_screenW(screenW), m_screenH(screenH)
{
    if (qtfb->shm)
        m_shmImg = QImage(qtfb->shm, screenW, screenH, screenW * 3, QImage::Format_RGB888);
    m_logging = qEnvironmentVariableIsSet("RMANKI_PEN_LOG");
    m_lastSend = Clock::now();
}

PenThread::~PenThread() { stop(); }

void PenThread::start()
{
    m_running.store(true, std::memory_order_relaxed);
    m_thread = std::thread(&PenThread::run, this);
}

void PenThread::stop()
{
    m_running.store(false, std::memory_order_relaxed);
    if (m_thread.joinable())
        m_thread.join();
}

void PenThread::refreshStrokesFlag()
{
    m_hasStrokes.store(!m_strokes.empty(), std::memory_order_relaxed);
}

void PenThread::clearStrokes()
{
    m_strokes.clear();
    m_drawing = false;
    refreshStrokesFlag();
}

// ---- painting -------------------------------------------------------------------------------------

// Piece k of a stroke: quadratic Bezier from mid(p[k-1],p[k]) to mid(p[k],p[k+1]) with control p[k]
// (C1-smooth through all samples, one-sample lag), width interpolated from pressure.
QRect PenThread::paintPiece(QPainter &p, const Stroke &s, size_t k)
{
    const auto &v = s.p;
    const size_t n = v.size();
    auto mid = [](const Pt &a, const Pt &b) { return QPointF((a.x + b.x) / 2, (a.y + b.y) / 2); };
    const QPointF c(v[k].x, v[k].y);
    const QPointF a = k ? mid(v[k - 1], v[k]) : c;
    const QPointF e = (k + 1 < n) ? mid(v[k], v[k + 1]) : c;
    const float wa = k ? (v[k - 1].w + v[k].w) / 2 : v[k].w;
    const float we = (k + 1 < n) ? (v[k].w + v[k + 1].w) / 2 : v[k].w;
    const float len = std::hypot(c.x() - a.x(), c.y() - a.y()) + std::hypot(e.x() - c.x(), e.y() - c.y());
    const float wmax = std::max(wa, we);

    QPen pen(Qt::black, wmax, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    if (len < 0.01f) {
        pen.setWidthF(wa); p.setPen(pen); p.drawPoint(a);
    } else {
        const int steps = std::max(1, int(len / 3));
        QPointF prev = a;
        for (int i = 1; i <= steps; ++i) {
            const float t = float(i) / steps, u = 1 - t;
            const QPointF q = a * (u * u) + c * (2 * t * u) + e * (t * t);
            pen.setWidthF(wa + (we - wa) * t);
            p.setPen(pen);
            p.drawLine(prev, q);
            prev = q;
        }
    }
    const int pad = int(wmax / 2) + 2;
    QRectF bb = QRectF(a, QSizeF(0, 0)).united(QRectF(c, QSizeF(0, 0))).united(QRectF(e, QSizeF(0, 0)));
    return bb.toAlignedRect().adjusted(-pad, -pad, pad, pad);
}

void PenThread::replay(QPainter &p, const QRect &clip)
{
    p.setRenderHint(QPainter::Antialiasing);
    p.setClipRect(clip);
    for (const Stroke &s : m_strokes) {
        if (!s.box.intersects(clip)) continue;
        for (size_t k = 0; k < s.p.size(); ++k) paintPiece(p, s, k);
    }
}

void PenThread::compose(const QImage &base)
{
    if (m_shmImg.isNull() || base.format() != QImage::Format_RGB888 ||
        base.width() != m_screenW || base.height() != m_screenH) return;
    std::lock_guard<std::mutex> lk(m_shmMutex);
    m_base = base; // implicit share; renderer detaches on its next paint
    std::memcpy(m_shmImg.bits(), base.constBits(), size_t(m_screenW) * m_screenH * 3);
    if (!m_strokes.empty()) {
        QPainter p(&m_shmImg);
        replay(p, QRect(0, 0, m_screenW, m_screenH));
    }
}

void PenThread::restoreRect(const QRect &r0)
{
    const QRect r = r0.intersected(QRect(0, 0, m_screenW, m_screenH));
    if (r.isEmpty() || m_base.isNull()) return;
    for (int y = r.top(); y <= r.bottom(); ++y)
        std::memcpy(m_shmImg.scanLine(y) + r.left() * 3, m_base.constScanLine(y) + r.left() * 3, size_t(r.width()) * 3);
    QPainter p(&m_shmImg);
    replay(p, r);
}

// ---- update coalescing ----------------------------------------------------------------------------

void PenThread::sendRect(const QRect &r0, int mode)
{
    const QRect r = r0.intersected(QRect(0, 0, m_screenW, m_screenH));
    if (r.isEmpty()) return;
    std::lock_guard<std::mutex> lk(m_writeMutex);
    m_qtfb->setRefreshMode(mode);
    m_qtfb->sendPartialUpdate(r.x(), r.y(), r.width(), r.height());
    m_stBytes += (long long)r.width() * r.height() * 3;
    ++m_stUpd;
}

void PenThread::addDirty(const QRect &r)
{
    if (m_dirty.isNull()) m_oldestPending = Clock::now();
    m_dirty = m_dirty.united(r);
}

void PenThread::flush(bool force)
{
    if (m_dirty.isNull()) return;
    if (!force && usSince(m_lastSend) < MIN_UPDATE_MS_X10 * 100.0) return;
    const QRect r = m_dirty;
    m_dirty = QRect();
    sendRect(r, REFRESH_MODE_UFAST);
    m_lastSend = Clock::now();
    const double us = usSince(m_oldestPending);
    m_stSendSum += us; m_stSendMax = std::max(m_stSendMax, us);
}

// ---- stroke state machine -------------------------------------------------------------------------

static float widthFor(int pressure, float prev)
{
    float w = 2.0f + 6.0f * std::min<float>(std::max(pressure, 0), PRESSURE_MAX) / PRESSURE_MAX;
    return prev > 0 ? prev * 0.5f + w * 0.5f : w;
}

void PenThread::feed(int x, int y, int pressure, bool down, bool eraser)
{
    const bool wasDown = m_penDown.load(std::memory_order_relaxed);
    const auto t0 = Clock::now();
    if (down && !wasDown) {
        m_penDown.store(true, std::memory_order_relaxed);
        m_erasing = eraser;
        m_stPts = m_stUpd = 0; m_stDrawSum = m_stDrawMax = m_stSendSum = m_stSendMax = 0; m_stBytes = 0;
        { std::lock_guard<std::mutex> lk(m_shmMutex); m_hadStrokesAtDown = !m_strokes.empty();
          if (eraser) { m_lastX = x; m_lastY = y; eraseAt(x, y); } else beginStroke(x, y, pressure); }
    } else if (down) {
        std::lock_guard<std::mutex> lk(m_shmMutex);
        if (m_erasing) eraseAt(x, y); else extendStroke(x, y, pressure);
    } else if (wasDown) {
        endStroke();
        return;
    } else return;
    ++m_stPts;
    const double d = usSince(t0);
    m_stDrawSum += d; m_stDrawMax = std::max(m_stDrawMax, d);
    flush(false);
}

void PenThread::beginStroke(int x, int y, int pressure) // shm lock held
{
    Stroke s;
    s.p.push_back({float(x), float(y), widthFor(pressure, 0)});
    s.box = QRect(x, y, 1, 1);
    m_strokes.push_back(std::move(s));
    m_drawing = true;
    m_hasStrokes.store(true, std::memory_order_relaxed);
    QPainter p(&m_shmImg); p.setRenderHint(QPainter::Antialiasing);
    QRect r = paintPiece(p, m_strokes.back(), 0);
    m_strokes.back().box = r;
    addDirty(r);
    { std::lock_guard<std::mutex> lk(m_writeMutex); m_qtfb->setRefreshMode(REFRESH_MODE_UFAST); }
}

void PenThread::extendStroke(int x, int y, int pressure) // shm lock held
{
    if (!m_drawing || m_strokes.empty()) return;
    Stroke &s = m_strokes.back();
    if (int(s.p.back().x) == x && int(s.p.back().y) == y) return;
    s.p.push_back({float(x), float(y), widthFor(pressure, s.p.back().w)});
    QPainter p(&m_shmImg); p.setRenderHint(QPainter::Antialiasing);
    QRect r = paintPiece(p, s, s.p.size() - 2); // piece now has both neighbours
    s.box = s.box.united(r);
    addDirty(r);
}

void PenThread::endStroke()
{
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(m_shmMutex);
        if (m_drawing && !m_strokes.empty() && !m_erasing) {
            Stroke &s = m_strokes.back();
            QPainter p(&m_shmImg); p.setRenderHint(QPainter::Antialiasing);
            QRect r = paintPiece(p, s, s.p.size() - 1); // tail piece to the last sample
            s.box = s.box.united(r);
            addDirty(r);
        }
        m_drawing = false;
        changed = m_hadStrokesAtDown != !m_strokes.empty();
        refreshStrokesFlag();
    }
    flush(true);
    m_penDown.store(false, std::memory_order_relaxed);
    // restore the view's waveform; no extra update (the next frame uses it)
    { std::lock_guard<std::mutex> lk(m_writeMutex); m_qtfb->setRefreshMode(m_viewMode.load()); }
    if (m_logging)
        fprintf(stderr, "PEN %s samples=%d updates=%d draw_us mean=%.0f max=%.0f send_us mean=%.0f max=%.0f bytes=%lld\n",
                m_erasing ? "erase" : "stroke", m_stPts, m_stUpd, m_stDrawSum / std::max(1, m_stPts), m_stDrawMax,
                m_stSendSum / std::max(1, m_stUpd), m_stSendMax, m_stBytes);
    if (changed)
        QMetaObject::invokeMethod(this, [this] { emit penFirstStroke(); }, Qt::QueuedConnection);
}

void PenThread::eraseAt(int x, int y) // shm lock held: removes strokes touched by the segment last->(x,y)
{
    const QLineF seg(m_lastX, m_lastY, x, y);
    const QRect hit = QRect(QPoint(std::min(m_lastX, x), std::min(m_lastY, y)),
                            QPoint(std::max(m_lastX, x), std::max(m_lastY, y))).adjusted(-ERASE_RADIUS, -ERASE_RADIUS, ERASE_RADIUS, ERASE_RADIUS);
    m_lastX = x; m_lastY = y;
    QRect gone;
    for (size_t i = m_strokes.size(); i-- > 0;) {
        if (!m_strokes[i].box.intersects(hit)) continue;
        bool touched = false;
        for (const Pt &q : m_strokes[i].p) {
            // distance point -> segment
            const QPointF a = seg.p1(), d = seg.p2() - a;
            const double l2 = d.x() * d.x() + d.y() * d.y();
            double t = l2 > 0 ? ((q.x - a.x()) * d.x() + (q.y - a.y()) * d.y()) / l2 : 0;
            t = std::clamp(t, 0.0, 1.0);
            if (std::hypot(q.x - (a.x() + t * d.x()), q.y - (a.y() + t * d.y())) <= ERASE_RADIUS) { touched = true; break; }
        }
        if (touched) { gone = gone.united(m_strokes[i].box); m_strokes.erase(m_strokes.begin() + i); }
    }
    if (!gone.isNull()) { restoreRect(gone); addDirty(gone); }
}

void PenThread::undoStroke()
{
    if (penDown()) return;
    QRect r; bool empty;
    {
        std::lock_guard<std::mutex> lk(m_shmMutex);
        if (m_strokes.empty()) return;
        r = m_strokes.back().box;
        m_strokes.pop_back();
        restoreRect(r);
        empty = m_strokes.empty();
        refreshStrokesFlag();
    }
    sendRect(r, m_viewMode.load());
    if (empty) emit penFirstStroke();
}

// ---- input loop -----------------------------------------------------------------------------------

void PenThread::run()
{
    const int qtfbFd = m_qtfb->socketFd();

    // Guard: if the device is unreadable we run on, qtfb pen messages (emulator) feed the same path.
    const int evFd = open(PEN_EVDEV, O_RDONLY | O_NONBLOCK);

    struct pollfd pfds[2];
    pfds[0] = {qtfbFd, POLLIN, 0};
    pfds[1] = {evFd, POLLIN, 0};

    int evX = 0, evY = 0, evPressure = 0;
    bool touch = false, rubber = false;
    const float scaleX = (float)m_screenW / EVDEV_X_MAX;
    const float scaleY = (float)m_screenH / EVDEV_Y_MAX;
    auto clampX = [&](int v) { return std::max(0, std::min(m_screenW - 1, v)); };
    auto clampY = [&](int v) { return std::max(0, std::min(m_screenH - 1, v)); };

    while (m_running.load(std::memory_order_relaxed)) {
        int timeout = -1; // idle: sleep until a qtfb/evdev event arrives (no 20 Hz wakeups)
        if (!m_dirty.isNull()) {
            // wake when the 120 Hz budget allows the pending update
            timeout = std::max(1, (int)std::ceil(MIN_UPDATE_MS_X10 / 10.0 - usSince(m_lastSend) / 1000.0));
        }
        int ret = poll(pfds, (evFd >= 0) ? 2 : 1, timeout);
        if (ret <= 0) { flush(false); continue; }
        if (pfds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) break; // qtfb server gone: stop instead of spinning on a dead socket

        if (evFd >= 0 && (pfds[1].revents & POLLIN)) {
            struct input_event ev;
            while (read(evFd, &ev, sizeof(ev)) == sizeof(ev)) {
                if (ev.type == EV_ABS) {
                    if      (ev.code == ABS_X)        evX        = ev.value;
                    else if (ev.code == ABS_Y)        evY        = ev.value;
                    else if (ev.code == ABS_PRESSURE) evPressure = ev.value;
                } else if (ev.type == EV_KEY) {
                    if      (ev.code == BTN_TOUCH)       touch  = ev.value;
                    else if (ev.code == BTN_TOOL_RUBBER) rubber = ev.value; // eraser end of the marker
                } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
                    feed(clampX((int)(evX * scaleX + 0.5f)), clampY((int)(evY * scaleY + 0.5f)), evPressure, touch, rubber);
                }
            }
        }

        if (pfds[0].revents & POLLIN) {
            qtfb::ServerMessage msg;
            while (recv(qtfbFd, &msg, sizeof(msg), MSG_DONTWAIT) >= 1) {
                switch (msg.type) {
                case MESSAGE_USERINPUT: {
                    const auto &ui = msg.userInput;
                    switch (ui.inputType) {
                    case INPUT_TOUCH_PRESS:
                    case INPUT_TOUCH_RELEASE:
                    case INPUT_TOUCH_UPDATE: {
                        int x = ui.x, y = ui.y, t = ui.inputType;
                        QMetaObject::invokeMethod(this, [this, x, y, t]() {
                            emit touchReceived(x, y, t);
                        }, Qt::QueuedConnection);
                        break;
                    }
                    case INPUT_PEN_PRESS:
                    case INPUT_PEN_UPDATE:
                    case INPUT_PEN_RELEASE:
                        // On device the evdev path is authoritative; qtfb pen messages would double-draw.
                        if (evFd < 0)
                            feed(clampX(ui.x), clampY(ui.y), ui.d, ui.inputType != INPUT_PEN_RELEASE, ui.devId == 1);
                        break;
                    default: break;
                    }
                    break;
                }
                case MESSAGE_TERMINATE:
                    QMetaObject::invokeMethod(this, [this]() {
                        emit terminateReceived();
                    }, Qt::QueuedConnection);
                    if (evFd >= 0) close(evFd);
                    return;
                default:
                    break;
                }
            }
        }
        flush(false);
    }

    if (evFd >= 0) close(evFd);
}
