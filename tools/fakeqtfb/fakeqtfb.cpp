// Fake qtfb server: shows the client's shm framebuffer in a window, mouse -> touch events.
// Script steps also: pen:x1,y1,x2,y2,steps[,amp] and erase:... (synthetic pen events).
// Usage: fakeqtfb [--scale 0.4] [--png out.png] [--click x,y]   (--png: dump each update, use QT_QPA_PLATFORM=offscreen)
#include "common.h"
#include <QGuiApplication>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QRasterWindow>
#include <QSocketNotifier>
#include <QTimer>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstring>

static QString g_png;
static double g_scale = 0.4;
static QString g_script; // --script "wait:ms;click:x,y;shot:file.png;quit": steps run in order, 1.5s apart
static int g_cx = -1, g_cy = -1; // --click x,y: inject one tap 2s after start (testing)

class Win : public QRasterWindow {
public:
    QImage img; int cfd = -1;
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); QRect r(0, 0, width(), height()); p.fillRect(r, Qt::lightGray);
        if (!img.isNull()) p.drawImage(r, img);
    }
    void send(int type, QMouseEvent *e) {
        if (cfd < 0 || img.isNull()) return;
        qtfb::ServerMessage m; memset(&m, 0, sizeof m);
        m.type = MESSAGE_USERINPUT;
        m.userInput = {type, 0, int(e->position().x() * img.width() / width()),
                       int(e->position().y() * img.height() / height()), 0};
        ::send(cfd, &m, sizeof m, MSG_NOSIGNAL);
    }
    void mousePressEvent(QMouseEvent *e) override { send(INPUT_TOUCH_PRESS, e); }
    void mouseReleaseEvent(QMouseEvent *e) override { send(INPUT_TOUCH_RELEASE, e); }
    void mouseMoveEvent(QMouseEvent *e) override { if (e->buttons()) send(INPUT_TOUCH_UPDATE, e); }
};

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--png") && i + 1 < argc) g_png = argv[++i];
        else if (!strcmp(argv[i], "--click") && i + 1 < argc) sscanf(argv[++i], "%d,%d", &g_cx, &g_cy);
        else if (!strcmp(argv[i], "--script") && i + 1 < argc) g_script = argv[++i];
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) g_scale = atof(argv[++i]);
    }
    Win win; win.setTitle("fakeqtfb (RMPP 1620x2160)");
    win.resize(int(RMPP_WIDTH * g_scale), int(RMPP_HEIGHT * g_scale));
    if (g_png.isEmpty() && g_script.isEmpty()) win.show();

    unlink(SOCKET_PATH);
    int lfd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    sockaddr_un a{}; a.sun_family = AF_UNIX; strncpy(a.sun_path, SOCKET_PATH, sizeof a.sun_path - 1);
    if (bind(lfd, (sockaddr *)&a, sizeof a) || listen(lfd, 1)) { perror("bind/listen"); return 1; }

    unsigned char *shm = nullptr; char shmName[20] = {};
    QSocketNotifier *cn = nullptr;
    QSocketNotifier ln(lfd, QSocketNotifier::Read);
    QObject::connect(&ln, &QSocketNotifier::activated, [&] {
        int fd = accept(lfd, nullptr, nullptr); if (fd < 0) return;
        if (cn) { delete cn; close(win.cfd); }
        win.cfd = fd;
        cn = new QSocketNotifier(fd, QSocketNotifier::Read);
        QObject::connect(cn, &QSocketNotifier::activated, [&, fd] {
            qtfb::ClientMessage m; ssize_t n = recv(fd, &m, sizeof m, 0);
            if (n < 1 || m.type == MESSAGE_TERMINATE) { cn->setEnabled(false); win.cfd = -1; return; }
            if (m.type == MESSAGE_INITIALIZE || m.type == MESSAGE_CUSTOM_INITIALIZE) {
                int w = RMPP_WIDTH, h = RMPP_HEIGHT, bpp, fmt = m.init.framebufferType;
                QImage::Format qf;
                if (m.type == MESSAGE_CUSTOM_INITIALIZE) { w = m.customInit.width; h = m.customInit.height; }
                if (fmt == FBFMT_RMPP_RGB888) { bpp = 3; qf = QImage::Format_RGB888; }
                else if (fmt == FBFMT_RMPP_RGBA8888) { bpp = 4; qf = QImage::Format_RGBA8888; }
                else if (fmt == FBFMT_RMPP_RGB565) { bpp = 2; qf = QImage::Format_RGB16; }
                else { fprintf(stderr, "unsupported format %d\n", fmt); return; }
                size_t sz = size_t(w) * h * bpp; int key = 1234;
                snprintf(shmName, sizeof shmName, "/qtfb_%d", key);
                shm_unlink(shmName);
                int sfd = shm_open(shmName, O_RDWR | O_CREAT, 0600);
                if (sfd < 0 || ftruncate(sfd, sz)) { perror("shm"); return; }
                shm = (unsigned char *)mmap(nullptr, sz, PROT_READ | PROT_WRITE, MAP_SHARED, sfd, 0);
                win.img = QImage(shm, w, h, qf);
                qtfb::ServerMessage r; memset(&r, 0, sizeof r);
                r.type = MESSAGE_INITIALIZE; r.init = {key, sz};
                send(fd, &r, sizeof r, 0);
                fprintf(stderr, "client connected: fmt %d %dx%d\n", fmt, w, h);
            } else if (m.type == MESSAGE_UPDATE) {
                win.update();
                if (!g_png.isEmpty() && !win.img.isNull()) win.img.save(g_png);
            }
        });
    });
    if (g_cx >= 0) QTimer::singleShot(2000, [&] {
        for (int t : {INPUT_TOUCH_PRESS, INPUT_TOUCH_RELEASE}) {
            qtfb::ServerMessage m; memset(&m, 0, sizeof m);
            m.type = MESSAGE_USERINPUT; m.userInput = {t, 0, g_cx, g_cy, 0};
            send(win.cfd, &m, sizeof m, MSG_NOSIGNAL);
        }
    });
    if (!g_script.isEmpty()) {
        auto steps = new QStringList(g_script.split(';', Qt::SkipEmptyParts));
        auto *t = new QTimer; t->setSingleShot(true);
        QObject::connect(t, &QTimer::timeout, [&, steps, t] {
            if (steps->isEmpty()) return;
            QString st = steps->takeFirst(); int ms = 1500;
            if (st.startsWith("wait:")) ms = st.mid(5).toInt();
            else if (st.startsWith("click:")) {
                int x, y; sscanf(st.toUtf8().constData() + 6, "%d,%d", &x, &y);
                for (int ty : {INPUT_TOUCH_PRESS, INPUT_TOUCH_RELEASE}) {
                    qtfb::ServerMessage m; memset(&m, 0, sizeof m);
                    m.type = MESSAGE_USERINPUT; m.userInput = {ty, 0, x, y, 0};
                    send(win.cfd, &m, sizeof m, MSG_NOSIGNAL);
                }
            } else if (st.startsWith("drag:")) { // drag:x,y1,y2 finger swipe (touch press, 10 updates, release)
                int x, y1, y2; sscanf(st.toUtf8().constData() + 5, "%d,%d,%d", &x, &y1, &y2);
                for (int i = 0; i <= 11; i++) {
                    int ty = i == 0 ? INPUT_TOUCH_PRESS : (i == 11 ? INPUT_TOUCH_RELEASE : INPUT_TOUCH_UPDATE);
                    qtfb::ServerMessage m; memset(&m, 0, sizeof m);
                    m.type = MESSAGE_USERINPUT; m.userInput = {ty, 0, x, y1 + (y2 - y1) * std::min(i, 10) / 10, 0};
                    send(win.cfd, &m, sizeof m, MSG_NOSIGNAL);
                }
            } else if (st.startsWith("btn:")) { // btn:N hardware button press+release (N: 0 left, 1 home, 2 right = INPUT_BTN_X_*), button id in x
                int b; sscanf(st.toUtf8().constData() + 4, "%d", &b);
                for (int ty : {INPUT_BTN_PRESS, INPUT_BTN_RELEASE}) {
                    qtfb::ServerMessage m; memset(&m, 0, sizeof m);
                    m.type = MESSAGE_USERINPUT; m.userInput = {ty, 0, b, 0, 0};
                    send(win.cfd, &m, sizeof m, MSG_NOSIGNAL);
                }
            } else if (st.startsWith("swipe:")) { // swipe:x1,y1,x2,y2 finger swipe in any direction (press, 10 updates, release)
                int x1, y1, x2, y2; sscanf(st.toUtf8().constData() + 6, "%d,%d,%d,%d", &x1, &y1, &x2, &y2);
                for (int i = 0; i <= 11; i++) {
                    int ty = i == 0 ? INPUT_TOUCH_PRESS : (i == 11 ? INPUT_TOUCH_RELEASE : INPUT_TOUCH_UPDATE), k = std::min(i, 10);
                    qtfb::ServerMessage m; memset(&m, 0, sizeof m);
                    m.type = MESSAGE_USERINPUT; m.userInput = {ty, 0, x1 + (x2 - x1) * k / 10, y1 + (y2 - y1) * k / 10, 0};
                    send(win.cfd, &m, sizeof m, MSG_NOSIGNAL);
                }
            } else if (st.startsWith("pen:") || st.startsWith("erase:")) {
                // pen:x1,y1,x2,y2,steps[,amp] paced at 4 ms/sample; amp = sine wobble (px) so the path is a curve.
                // erase: same, sent as the eraser tool (devId 1). d = pressure ramp 800..3600.
                bool er = st.startsWith("erase:");
                int x1, y1, x2, y2, n = 20; double amp = 0;
                sscanf(st.toUtf8().constData() + (er ? 6 : 4), "%d,%d,%d,%d,%d,%lf", &x1, &y1, &x2, &y2, &n, &amp);
                for (int i = 0; i <= n + 1; i++) {
                    QTimer::singleShot(i * 4, [&, i, n, x1, y1, x2, y2, amp, er] {
                        double t = std::min(i, n) / double(n);
                        int ty = i == 0 ? INPUT_PEN_PRESS : (i == n + 1 ? INPUT_PEN_RELEASE : INPUT_PEN_UPDATE);
                        qtfb::ServerMessage m; memset(&m, 0, sizeof m);
                        m.type = MESSAGE_USERINPUT;
                        m.userInput = {ty, er ? 1 : 0, int(x1 + (x2 - x1) * t), int(y1 + (y2 - y1) * t + amp * sin(t * 6.2832)),
                                       int(800 + 2800 * t)};
                        send(win.cfd, &m, sizeof m, MSG_NOSIGNAL);
                    });
                }
                ms = n * 4 + 600;
            } else if (st.startsWith("shot:")) { if (!win.img.isNull()) win.img.save(st.mid(5)); }
            else if (st == "quit") { QCoreApplication::quit(); return; }
            t->start(ms);
        });
        t->start(3000); // let the client connect and draw
    }
    int rc = app.exec();
    if (shmName[0]) shm_unlink(shmName);
    unlink(SOCKET_PATH);
    return rc;
}
