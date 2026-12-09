#include "coreclient.h"
#include "common.h"
#include "penthread.h"
#include "qtfb-client.h"
#include "renderer.h"
#include "timing.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QDir>
#include <QSocketNotifier>
#include <csignal>
#include <unistd.h>
#include <cstring>

int main(int argc, char *argv[])
{
    tClock(); TLOG("main start");
    qputenv("QT_QPA_PLATFORM", "offscreen");

    {
        QByteArray binDir = QByteArray(argv[0]);
        int slash = binDir.lastIndexOf('/');
        binDir = (slash >= 0) ? binDir.left(slash) : QByteArray(".");
        qputenv("QT_QPA_PLATFORM_PLUGIN_PATH", binDir + "/platforms");
    }

    QGuiApplication app(argc, argv);

    // MicroTeX opens fonts as relative "res/..." paths: run from the dir that holds res/.
    {
        QString res = qEnvironmentVariable("RMANKI_RES_DIR", QCoreApplication::applicationDirPath());
        if (QDir(res + "/res").exists() && chdir(res.toLocal8Bit().constData()) != 0)
            qWarning("chdir to RMANKI_RES_DIR failed");
    }
    // SIGTERM/SIGINT -> clean quit so the collection is closed
    static int sigPipe[2];
    if (pipe(sigPipe) == 0) {
        auto h = [](int) { char c = 1; if (write(sigPipe[1], &c, 1)) {} };
        std::signal(SIGTERM, h); std::signal(SIGINT, h);
        auto *sn = new QSocketNotifier(sigPipe[0], QSocketNotifier::Read, &app);
        QObject::connect(sn, &QSocketNotifier::activated, &app, [] { QCoreApplication::quit(); });
    }

    qtfb::ClientConnection qtfb(qtfb::getIDFromAppload(), FBFMT_RMPP_RGB888);
    qtfb.setRefreshMode(REFRESH_MODE_ANIMATE);

    const int screenW = static_cast<int>(qtfb.width());
    const int screenH = static_cast<int>(qtfb.height());

    PenThread penThread(&qtfb, screenW, screenH);

    CoreClient anki;
    Renderer   renderer(&anki, &penThread, screenW, screenH);

    QObject::connect(&penThread, &PenThread::touchReceived,
                     &renderer,  &Renderer::handleTouch);


    QObject::connect(&penThread, &PenThread::terminateReceived,
                     []() { QCoreApplication::quit(); });

    QObject::connect(&renderer, &Renderer::frameReady, [&]() {
        static bool first = true; if (first) { first = false; TLOG("first frame sent"); }
        const QImage &canvas = renderer.canvas();
        const QImage base = (canvas.format() == QImage::Format_RGB888)
                            ? canvas
                            : canvas.convertToFormat(QImage::Format_RGB888);

        if (!qtfb.shm) return;
        const size_t frameBytes = static_cast<size_t>(screenW) *
                                  static_cast<size_t>(screenH) * 3u;
        if (qtfb.shmSize < frameBytes) return;

        // Full-frame path: canvas + strokes replayed on top (strokes are never wiped by a re-render).
        penThread.compose(base);
        penThread.setViewMode(renderer.refreshMode());

        {
            std::lock_guard<std::mutex> writeLock(penThread.writeMutex());
            if (!penThread.penDown()) qtfb.setRefreshMode(renderer.refreshMode()); // keep UFAST mid-stroke
            qtfb.sendCompleteUpdate();
            // Full-colour refresh asked for (Settings, long press, every N cards, Refresh test): after the update, ask the server to redraw everything.
            if (renderer.takeFullRefresh() && !penThread.penDown()) qtfb.requestFullRefresh();
        }
    });

    penThread.start();

    int rc = app.exec();
    anki.closeSync();
    _exit(rc); // shortcut: PenThread has a running thread that is not joinable cleanly; collection is already closed
}
