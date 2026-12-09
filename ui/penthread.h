#pragma once

#include "common.h"
#include "qtfb-client.h"

#include <QImage>
#include <QObject>
#include <QRect>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

// Reads the pen (evdev, or qtfb pen messages when evdev is unreadable), draws strokes straight into the
// qtfb shm and sends partial updates only. Strokes are kept as vector data so undo, erase and full-frame
// recomposition (compose) can replay them.
class PenThread : public QObject
{
    Q_OBJECT

public:
    explicit PenThread(qtfb::ClientConnection *qtfb,
                       int screenW, int screenH,
                       QObject *parent = nullptr);
    ~PenThread();

    void start();
    void stop();

    std::mutex &shmMutex()   { return m_shmMutex;   }
    std::mutex &writeMutex() { return m_writeMutex; }

    bool hasStrokes() const { return m_hasStrokes.load(std::memory_order_relaxed); }
    bool penDown()    const { return m_penDown.load(std::memory_order_relaxed); }

    // Renderer view's configured waveform; restored after pen-up.
    void setViewMode(int m) { m_viewMode.store(m, std::memory_order_relaxed); }

    // Full-frame path: copy base into shm then replay strokes on top. Locks shmMutex itself.
    void compose(const QImage &base);

    // Caller must hold shmMutex() (renderer's existing call sites do).
    void clearStrokes();
    // GUI thread. Removes the last stroke, partial update of its area. No-op while the pen is down.
    void undoStroke();

signals:
    void touchReceived(int x, int y, int inputType);
    void terminateReceived();
    void penFirstStroke(); // strokes appeared/vanished: renderer redraws so its Undo/Erase buttons follow

private:
    struct Pt { float x, y, w; };
    struct Stroke { std::vector<Pt> p; QRect box; };
    using Clock = std::chrono::steady_clock;

    void run();
    void feed(int x, int y, int pressure, bool down, bool eraser);
    void beginStroke(int x, int y, int pressure);
    void extendStroke(int x, int y, int pressure);
    void endStroke();
    void eraseAt(int x, int y);
    QRect paintPiece(QPainter &p, const Stroke &s, size_t k);
    void replay(QPainter &p, const QRect &clip);
    void restoreRect(const QRect &r);        // shm := base + strokes inside r (shm lock held)
    void addDirty(const QRect &r);
    void flush(bool force);                  // send pending dirty rect as one partial update
    void sendRect(const QRect &r, int mode); // takes writeMutex
    void refreshStrokesFlag();

    qtfb::ClientConnection *m_qtfb;
    int  m_screenW, m_screenH;

    std::mutex m_shmMutex;
    std::mutex m_writeMutex;

    std::thread       m_thread;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_penDown{false};
    std::atomic<bool> m_hasStrokes{false};
    std::atomic<int>  m_viewMode{REFRESH_MODE_UI};

    // Protected by m_shmMutex.
    QImage m_shmImg;              // QImage view of the shm (RGB888)
    QImage m_base;                // last full-frame canvas, for restoring areas
    std::vector<Stroke> m_strokes;
    bool   m_drawing = false;     // a pen stroke is in progress (last of m_strokes)
    bool   m_erasing = false;
    int    m_lastX = 0, m_lastY = 0;
    bool   m_hadStrokesAtDown = false;

    // Pen thread only (plus flush under shm lock).
    QRect  m_dirty;
    Clock::time_point m_lastSend, m_oldestPending;
    bool   m_logging = false;
    // stats for the stroke in progress
    int    m_stPts = 0, m_stUpd = 0;
    double m_stDrawSum = 0, m_stDrawMax = 0, m_stSendSum = 0, m_stSendMax = 0;
    long long m_stBytes = 0;
};
