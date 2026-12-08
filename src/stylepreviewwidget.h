#pragma once
#include <QWidget>
#include "subtitlemodel.h"

class StylePreviewWidget : public QWidget {
    Q_OBJECT
public:
    explicit StylePreviewWidget(QWidget *parent = nullptr);
    void setStyle(const SubtitleStyle &s);
    void setSampleText(const QString &t, const QString &trans = {});
    void retranslateUi();
    // Thumbnail mode: compact single-glance gallery tile on a dark stage.
    // fitToBox font scaling, compact margins, selection badge support.
    void setThumbnailMode(bool on) { m_thumbnail = on; update(); }
    // Thumbnail-only: show the accent check badge (set from the owning card
    // button whenever the card's checked state changes).
    void setSelected(bool on);
    QSize sizeHint() const override { return {420, 220}; }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    void paintStage(QPainter &p, const QRectF &stage) const;
    void drawSubtitleBlock(QPainter &p, const QRectF &stage, bool fitToBox);
    void drawSelectionBadge(QPainter &p, const QRectF &stage) const;
    void drawOutlinedText(QPainter &p, const QString &txt,
                          QColor fg, QRectF rect, int flags);

    SubtitleStyle m_style;
    QString       m_text;
    QString       m_trans;
    bool          m_thumbnail = false;
    bool          m_selected  = false;
};
