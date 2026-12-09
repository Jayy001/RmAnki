#pragma once
#include <QObject>
#include <QPainter>
#include <QString>
#include <memory>
#include "qtcontainer.h"
#include "simplify.h"

// Card HTML view: litehtml + QPainter container, MicroTeX for \(..\) / \[..\].
// Images come from absolute collection.media paths (core rewrites src).
class HtmlView : public QObject
{
    Q_OBJECT
public:
    explicit HtmlView(QObject *parent = nullptr) : QObject(parent) {}
    // html = rendered question/answer; css = notetype css from next_card (prepended as <style>, wins over defaults).
    // The html is wrapped in <div class="card"> so `.card{...}` rules apply; default is centred, card css may override.
    // simplify != nullptr: run the reMarkable card simplifier (ui/simplify.h) on html and css first; the stored card is untouched.
    void setHtml(const QString &html, const QString &css = QString(), const simplify::Ctx *simplify = nullptr);
    // Directory of collection.media: base for relative src and for @font-face url(...) files. Call before setHtml.
    void setMediaDir(const QString &dir) { m_media = dir; }
    int  render(int width);
    void draw(QPainter &p, int offsetX = 0, int offsetY = 0);
    int  documentHeight() const { return m_docHeight; }
signals:
    void imageLoaded(); // kept for renderer compatibility; images load synchronously now
private:
    QString preprocess(const QString &html);
    QString imageOcclusion(QString s, bool &fallback);
    void loadFonts(QString &css);
    QString m_media;
    int m_ioCount = 0;
    QString m_html;
    std::unique_ptr<QtContainer> m_c;
    std::shared_ptr<litehtml::document> m_doc;
    int m_docHeight = 0, m_layoutWidth = 0;
};
