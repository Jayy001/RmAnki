#pragma once
#include <QImage>
#include <QPainter>
#include <QString>
#include <QRegularExpression>
#include <QHash>
#include <QFontDatabase>
#ifdef HAVE_MICROTEX
#include <latex.h>
#include <platform/qt/graphic_qt.h>
#endif
// Rewrites \(..\) and \[..\] into <img src="math:N">. Without MicroTeX it leaves raw TeX (documented fallback).
struct MathCache {
    QHash<QString, QImage> m;
    QImage get(const QString &k) { return m.value(k); }
#ifndef HAVE_MICROTEX
    QString rewrite(QString s) { return s; }
#else
    QString rewrite(QString s) {
        const char *res = getenv("MICROTEX_RES");
        static bool inited = false; // init loads fonts; once per process
        if (!inited) { tex::LaTeX::init(res ? res : "res"); inited = true; }
        int n = 0; if (getenv("MATH_DUMP")) { fprintf(stderr, "res=%s\n", tex::LaTeX::getResRootPath().c_str()); for (auto& f : QFontDatabase().families()) if (f.contains("cm", Qt::CaseInsensitive)||f.contains("10")) fprintf(stderr, "fam %s\n", qPrintable(f)); }
        auto one = [&](const QString &src, bool display) -> QString {
            auto *r = tex::LaTeX::parse(src.toStdWString(), 1400, display ? 60.f : (getenv("MSZ") ? atof(getenv("MSZ")) : 52.f), 10.f, 0xff000000);
            int w = r->getWidth(), h = r->getHeight(), d = r->getDepth();
            const int M = 16; /* MicroTeX under-reports ascent of scripts */ QImage im(w + 2 * M, h + 2 * M, QImage::Format_ARGB32); im.fill(Qt::transparent);
            { QPainter p(&im); p.setRenderHint(QPainter::Antialiasing); tex::Graphics2D_qt g(&p); r->draw(g, M, M); }
            if (getenv("MATH_DUMP")) { for (auto& f : QFontDatabase().families()) if (f.contains("cm", Qt::CaseInsensitive)) fprintf(stderr, "fam %s\n", qPrintable(f)); fprintf(stderr,"w=%d h=%d d=%d\n",w,h,d);} delete r;
            QString k = QString::number(n++); m[k] = im; if (getenv("MATH_DUMP")) im.save(QString("out/math%1.png").arg(k));
            QString img = QString("<img src=\"math:%1\" style=\"vertical-align:-%2px; margin:-%3px 0\">").arg(k).arg(d + M).arg(M);
            return display ? "<div style=\"text-align:center\">" + img + "</div>" : img;
        };
        QRegularExpression rd("\\\\\\[(.*?)\\\\\\]", QRegularExpression::DotMatchesEverythingOption), ri("\\\\\\((.*?)\\\\\\)", QRegularExpression::DotMatchesEverythingOption);
        for (auto *re : {&rd, &ri}) {
            bool disp = re == &rd; QString out; int last = 0;
            for (auto it = re->globalMatch(s); it.hasNext();) { auto mm = it.next(); out += s.mid(last, mm.capturedStart() - last) + one(mm.captured(1), disp); last = mm.capturedEnd(); }
            s = out + s.mid(last);
        }
        return s;
    }
#endif
};
