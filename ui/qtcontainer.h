// litehtml document_container over QPainter (shared by ui/ and tools/render-eval).
#pragma once
#include <QPainter>
#include <QImage>
#include <QFont>
#include <QFontMetricsF>
#include <QStringList>
#include <QHash>
#include <QFileInfo>
#include <cmath>
#include <memory>
#include <vector>
#include <litehtml.h>
#include "mathimg.h"
using namespace litehtml;

static const char *DEFAULT_CSS = // prototype stylesheet
    "body{font-size:52px;font-family:sans-serif;margin:0;padding:0;}"
    "p{margin:0 0 16px 0;line-height:1.4;}img{max-width:100%;}"
    "table{border-collapse:collapse;width:100%;}td,th{padding:8px 12px;border:1px solid #888;}"
    "th{font-weight:bold;background:#eee;}ul,ol{margin:8px 0 8px 80px;padding:0;}li{margin-bottom:8px;line-height:1.4;}"
    "h1{font-size:72px;font-weight:bold;margin:0 0 12px 0;}h2{font-size:64px;font-weight:bold;margin:0 0 10px 0;}"
    "h3{font-size:56px;font-weight:bold;margin:0 0 8px 0;}.cloze{text-decoration:underline;font-weight:bold;}";


struct Img { QImage im; };
static inline double V(pixel_t x){return x.value();}
static inline pixel_t P(double x){return pixel_t((float)x);}
class QtContainer : public document_container {
public:
    QPainter *p = nullptr; QString base; int W = 0, H = 0; MathCache math;
    QHash<QString, QImage> mem;      // "mem:<key>" images (image occlusion composites)
    QHash<QString, QString> fontAlias; // css @font-face family (lowercase) -> registered Qt family
    std::vector<std::unique_ptr<Img>> imgs; // owned here; litehtml only holds the raw handle
    struct F { QFont f; QFontMetricsF m; F(const QFont &f) : f(f), m(f) {} };
    uint_ptr create_font(const font_description &d, const document *, font_metrics *fm) override {
        QFont f; QStringList fam;
        for (auto s : QString::fromStdString(d.family).split(',')) { s = s.trimmed(); s.remove('"'); s.remove('\''); if (!s.isEmpty()) fam << fontAlias.value(s.toLower(), s); }
        f.setFamilies(fam); f.setPixelSize(qMax(1, (int)std::lround(V(d.size))));
        f.setWeight(QFont::Weight(qBound(1, d.weight, 1000))); f.setItalic(d.style == font_style_italic);
        f.setUnderline(d.decoration_line & text_decoration_line_underline);
        f.setStrikeOut(d.decoration_line & text_decoration_line_line_through);
        auto *o = new F(f);
        fm->font_size = d.size; fm->ascent = P(o->m.ascent()); fm->descent = P(o->m.descent());
        fm->height = P(o->m.height()); fm->x_height = P(o->m.xHeight()); fm->ch_width = P(o->m.horizontalAdvance('0'));
        return (uint_ptr)o;
    }
    void delete_font(uint_ptr h) override { delete (F *)h; }
    pixel_t text_width(const char *t, uint_ptr h) override { return P(((F *)h)->m.horizontalAdvance(QString::fromUtf8(t))); }
    void draw_text(uint_ptr, const char *t, uint_ptr h, web_color c, const position &pos, const clipping *clip) override {
        p->save(); apply(clip); p->setFont(((F *)h)->f); p->setPen(QColor(c.red, c.green, c.blue, c.alpha));
        p->drawText(QPointF(V(pos.x), V(pos.y) + ((F *)h)->m.ascent()), QString::fromUtf8(t)); p->restore();
    }
    pixel_t pt_to_px(float pt) const override { return P(pt * 96.f / 72.f); }
    pixel_t get_default_font_size() const override { return 52; }
    const char *get_default_font_name() const override { return "sans-serif"; }
    void draw_list_marker(uint_ptr, const list_marker &m, const clipping *clip) override {
        p->save(); apply(clip); p->setPen(Qt::NoPen); p->setBrush(QColor(m.color.red, m.color.green, m.color.blue));
        QRectF r(V(m.pos.x), V(m.pos.y), V(m.pos.width), V(m.pos.height));
        if (m.marker_type == list_style_type_square) p->drawRect(r);
        else if (m.marker_type == list_style_type_circle) { p->setBrush(Qt::NoBrush); p->setPen(QColor(m.color.red, m.color.green, m.color.blue)); p->drawEllipse(r); }
        else if (m.marker_type == list_style_type_disc) p->drawEllipse(r);
        else { // numbered markers: litehtml gives index; draw "n." right aligned
            p->setPen(QColor(m.color.red, m.color.green, m.color.blue)); p->setFont(((F *)m.font)->f);
            p->drawText(r.adjusted(-60, -2, 0, 8), Qt::AlignRight | Qt::AlignVCenter, QString::number(m.index) + ".");
        }
        p->restore();
    }
    uint_ptr load_image(const std::string &src, const std::string &, bool) override {
        QString s = QString::fromStdString(src); QImage im;
        if (s.startsWith("math:")) im = math.get(s.mid(5));
        else if (s.startsWith("mem:")) im = mem.value(s.mid(4));
        else im.load(s.startsWith("/") ? s : base + "/" + s);
        if (im.isNull()) { // missing/undecodable file: outlined box with a cross and the file name
            im = QImage(360, 140, QImage::Format_ARGB32); im.fill(Qt::white); QPainter q(&im);
            q.setPen(QPen(Qt::black, 4)); q.drawRect(2, 2, 356, 136); q.setPen(QPen(Qt::black, 2, Qt::DashLine)); q.drawLine(2, 2, 358, 138); q.drawLine(358, 2, 2, 138);
            QFont f; f.setPixelSize(26); q.setFont(f); q.fillRect(20, 52, 320, 36, Qt::white);
            q.setPen(Qt::black); q.drawText(QRect(20, 52, 320, 36), Qt::AlignCenter, QFontMetricsF(f).elidedText(QFileInfo(s).fileName(), Qt::ElideMiddle, 310));
        }
        imgs.emplace_back(new Img{im}); return (uint_ptr)imgs.back().get();
    }
    void get_image_size(uint_ptr id, size &sz) override { auto *i = (Img *)id; if (!i) { sz.width = sz.height = 0; return; } sz.width = P(i->im.width()); sz.height = P(i->im.height()); }
    void draw_image(uint_ptr, const background_layer &l, uint_ptr id, const clipping *clip) override {
        if (!id) return; // missing image: load_image returned 0
        p->save(); apply(clip); p->setClipRect(QRectF(V(l.clip_box.x), V(l.clip_box.y), V(l.clip_box.width), V(l.clip_box.height)), Qt::IntersectClip);
        p->setRenderHint(QPainter::SmoothPixmapTransform);
        p->drawImage(QRectF(V(l.origin_box.x), V(l.origin_box.y), V(l.origin_box.width), V(l.origin_box.height)), ((Img *)id)->im); p->restore();
    }
    void draw_solid_fill(uint_ptr, const background_layer &l, const web_color &c, const clipping *clip) override {
        p->save(); apply(clip); p->setPen(Qt::NoPen); p->setBrush(QColor(c.red, c.green, c.blue, c.alpha));
        auto &b = l.border_box; auto &r = l.border_radius;
        QRectF rc(V(b.x), V(b.y), V(b.width), V(b.height));
        if (V(r.top_left_x) > 0) p->drawRoundedRect(rc, V(r.top_left_x), V(r.top_left_y)); else p->drawRect(rc);
        p->restore();
    }
    void draw_linear_gradient(uint_ptr, const background_layer &, const background_layer::linear_gradient &, const clipping *) override {}
    void draw_radial_gradient(uint_ptr, const background_layer &, const background_layer::radial_gradient &, const clipping *) override {}
    void draw_conic_gradient(uint_ptr, const background_layer &, const background_layer::conic_gradient &, const clipping *) override {}
    void draw_borders(uint_ptr, const borders &b, const position &d, bool, const clipping *clip) override {
        p->save(); apply(clip); p->setPen(Qt::NoPen);
        double x = V(d.x), y = V(d.y), w = V(d.width), h = V(d.height);
        auto side = [&](const border &s, QRectF r) { if (V(s.width) > 0 && s.style > border_style_hidden) p->fillRect(r, QColor(s.color.red, s.color.green, s.color.blue, s.color.alpha)); };
        if (V(b.radius.top_left_x) > 0 && V(b.top.width) > 0) { // uniform rounded border approximation
            p->setBrush(Qt::NoBrush); p->setPen(QPen(QColor(b.top.color.red, b.top.color.green, b.top.color.blue), V(b.top.width)));
            double q = V(b.top.width) / 2.0; p->drawRoundedRect(QRectF(x + q, y + q, w - 2 * q, h - 2 * q), V(b.radius.top_left_x), V(b.radius.top_left_y));
        } else {
            side(b.left, {x, y, V(b.left.width), h});
            side(b.right, {x + w - V(b.right.width), y, V(b.right.width), h});
            side(b.top, {x, y, w, V(b.top.width)});
            side(b.bottom, {x, y + h - V(b.bottom.width), w, V(b.bottom.width)});
        }
        p->restore();
    }
    void draw_combobox_marker(uint_ptr, const position &, const web_color &, const clipping *) override {}
    void draw_checkbox_marker(uint_ptr, const position &, const web_color &, const clipping *) override {}
    void set_caption(const char *) override {}
    void set_base_url(const char *) override {}
    void link(const std::shared_ptr<document> &, const element::ptr &) override {}
    void on_anchor_click(const char *, const element::ptr &) override {}
    void on_mouse_event(const element::ptr &, mouse_event) override {}
    void set_cursor(const char *) override {}
    void transform_text(std::string &t, text_transform tt) override {
        QString s = QString::fromStdString(t);
        if (tt == text_transform_uppercase) s = s.toUpper(); else if (tt == text_transform_lowercase) s = s.toLower();
        else if (tt == text_transform_capitalize && !s.isEmpty()) s[0] = s[0].toUpper();
        t = s.toStdString();
    }
    void import_css(std::string &, const std::string &, std::string &) override {}
    void get_viewport(position &v) const override { v = position(P(0), P(0), P(W), P(H)); }
    element::ptr create_element(const char *, const string_map &, const std::shared_ptr<document> &) override { return nullptr; }
    void get_media_features(media_features &m) const override {
        m.type = media_type_screen; m.width = P(W); m.height = P(H); m.device_width = P(W); m.device_height = P(H); m.color = 8; m.monochrome = 0; m.color_index = 256; m.resolution = P(96);
    }
    void get_language(std::string &l, std::string &c) const override { l = "en"; c = "en-US"; }
private:
    void apply(const clipping *c) { if (c) p->setClipRect(QRectF(V(c->pos().x), V(c->pos().y), V(c->pos().width), V(c->pos().height)), Qt::IntersectClip); }
};
