#include "stylepreviewwidget.h"
#include "uitheme.h"
#include <QPainter>
#include <QPainterPath>
#include <QFontMetrics>
#include <algorithm>

// The preview renders on a dark, video-like stage (deep slate with a warm
// horizon glow and a vignette) so white / yellow subtitle text reads the way
// it will burned into a film frame, in both the large preview and the small
// gallery thumbnails.

StylePreviewWidget::StylePreviewWidget(QWidget *parent) : QWidget(parent) {
    setMinimumHeight(120);
    setAttribute(Qt::WA_StyledBackground, false);
    m_text  = tr("Preview subtitle text");
    m_trans = tr("Translation preview");
}

void StylePreviewWidget::retranslateUi() {
    m_text  = tr("Preview subtitle text");
    m_trans = tr("Translation preview");
    update();
}

void StylePreviewWidget::setStyle(const SubtitleStyle &s) {
    m_style = s;
    update();
}

void StylePreviewWidget::setSampleText(const QString &t, const QString &r) {
    m_text = t; m_trans = r; update();
}

void StylePreviewWidget::setSelected(bool on) {
    if (m_selected == on) return;
    m_selected = on;
    update();
}

void StylePreviewWidget::paintStage(QPainter &p, const QRectF &r) const {
    // Clip everything to the rounded stage rect.
    QPainterPath clip;
    clip.addRoundedRect(r, 10, 10);
    p.save();
    p.setClipPath(clip);

    // Vertical gradient: overcast slate up top sinking into near-black ground.
    QLinearGradient sky(r.topLeft(), r.bottomLeft());
    sky.setColorAt(0.00, QColor(58, 63, 77));
    sky.setColorAt(0.42, QColor(41, 45, 56));
    sky.setColorAt(0.78, QColor(23, 25, 32));
    sky.setColorAt(1.00, QColor(15, 16, 21));
    p.fillRect(r, sky);

    // Warm horizon glow, low and wide — like a lit scene or city night.
    QRadialGradient glow(QPointF(r.x() + r.width() * 0.5, r.y() + r.height() * 0.72),
                         r.width() * 0.62);
    glow.setColorAt(0.0, QColor(226, 176, 105, 88));
    glow.setColorAt(0.45, QColor(226, 176, 105, 26));
    glow.setColorAt(1.0, QColor(226, 176, 105, 0));
    p.fillRect(r, glow);

    // Cool light leak from upper-left; keeps the stage from feeling flat.
    QRadialGradient cool(QPointF(r.x() + r.width() * 0.18, r.y() + r.height() * 0.10),
                         r.width() * 0.55);
    cool.setColorAt(0.0, QColor(150, 180, 220, 46));
    cool.setColorAt(1.0, QColor(150, 180, 220, 0));
    p.fillRect(r, cool);

    // Vignette: corners sink away.
    QRadialGradient vig(r.center(), r.width() * 0.72);
    vig.setColorAt(0.62, QColor(0, 0, 0, 0));
    vig.setColorAt(1.0, QColor(0, 0, 0, 120));
    p.fillRect(r, vig);

    p.restore();

    // Hairline inner stroke so the stage reads as a distinct surface.
    p.setPen(QPen(QColor(255, 255, 255, 26), 1));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
}

void StylePreviewWidget::drawOutlinedText(QPainter &p, const QString &txt,
                                          QColor fg, QRectF rect, int flags)
{
    const int ow = m_style.outlineWidth;
    if (m_style.shadowWidth > 0 && m_style.shadowOpacity > 0) {
        QColor sc = m_style.shadowColor.isValid() ? m_style.shadowColor : QColor(0, 0, 0);
        sc.setAlpha(qBound(0, m_style.shadowOpacity * 255 / 100, 255));
        p.setPen(sc);
        p.drawText(rect.translated(m_style.shadowWidth, m_style.shadowWidth), flags, txt);
    }
    if (ow > 0) {
        p.setPen(m_style.outlineColor);
        for (int dx = -ow; dx <= ow; ++dx)
            for (int dy = -ow; dy <= ow; ++dy)
                if (dx || dy)
                    p.drawText(rect.translated(dx, dy), flags, txt);
    }
    p.setPen(fg);
    p.drawText(rect, flags, txt);
}

// Draws the subtitle sample centred horizontally, placed vertically per the
// style's position. fitToBox scales fonts to the stage (thumbnails); otherwise
// the style's real sizes are used (main preview).
void StylePreviewWidget::drawSubtitleBlock(QPainter &p, const QRectF &stage, bool fitToBox) {
    const QString main = m_text.isEmpty() ? QStringLiteral("Aa") : m_text;
    const bool bilingual = m_style.bilingualEnabled && !m_trans.isEmpty();

    QFont mainFont(m_style.fontFamily);
    mainFont.setBold(m_style.bold);
    mainFont.setItalic(m_style.italic);
    QFont transFont(m_style.fontFamily);
    transFont.setBold(m_style.bold);

    if (fitToBox) {
        int px = qMax(9, int(stage.height() * (bilingual ? 0.26 : 0.34)));
        for (;;) {
            mainFont.setPixelSize(px);
            transFont.setPixelSize(qMax(7, int(px * 0.62)));
            QFontMetrics fm(mainFont);
            int w = fm.horizontalAdvance(main);
            if (bilingual)
                w = qMax(w, QFontMetrics(transFont).horizontalAdvance(m_trans));
            if (w <= stage.width() - 20 || px <= 9) break;
            --px;
        }
    } else {
        mainFont.setPointSize(m_style.fontSize);
        transFont.setPointSize(m_style.bilingualFontSize);
    }

    const QFontMetrics mainFm(mainFont);
    const QFontMetrics transFm(transFont);
    const int lineH  = mainFm.height() + 4;
    const int blineH = transFm.height() + 2;
    const int blockH = lineH + (bilingual ? blineH : 0);

    const int margin = fitToBox ? qMax(6, int(stage.height() * 0.10)) : m_style.marginV;
    int top;
    if (m_style.posY >= 0.0) {
        top = int(m_style.posY * stage.height()) - blockH / 2;
    } else if (m_style.position == 1) {
        top = int(stage.y()) + margin;
    } else if (m_style.position == 2) {
        top = int(stage.y() + (stage.height() - blockH) / 2);
    } else {
        top = int(stage.y() + stage.height()) - margin - blockH;
    }
    top = qBound(int(stage.y()) + 2, top, int(stage.y() + stage.height()) - blockH - 2);

    int xShift = 0;
    if (m_style.posY >= 0.0)
        xShift = int(m_style.posX * stage.width() - stage.width() / 2);

    const QRectF mainRect(stage.x() + xShift, top, stage.width(), lineH);
    const QRectF transRect(stage.x() + xShift, top + lineH, stage.width(), blineH);

    // Background box behind the whole block, sized to the widest line.
    if (m_style.showBg) {
        int tw = mainFm.horizontalAdvance(main);
        if (bilingual) tw = qMax(tw, transFm.horizontalAdvance(m_trans));
        const int padX = fitToBox ? 8 : 10;
        const QRectF box(stage.x() + (stage.width() - tw) / 2 + xShift - padX,
                         top - 2, tw + padX * 2, blockH + 4);
        const QColor bg = m_style.bgColor.isValid() ? m_style.bgColor : QColor(0, 0, 0, 180);
        p.setPen(Qt::NoPen);
        p.setBrush(bg);
        p.drawRoundedRect(box, 4, 4);
    }

    if (bilingual) {
        p.setFont(transFont);
        drawOutlinedText(p, m_trans, m_style.bilingualColor, transRect,
                         Qt::AlignHCenter | Qt::AlignVCenter);
    }
    p.setFont(mainFont);
    drawOutlinedText(p, main, m_style.textColor.isValid() ? m_style.textColor : QColor(Qt::white),
                     mainRect, Qt::AlignHCenter | Qt::AlignVCenter);
}

void StylePreviewWidget::drawSelectionBadge(QPainter &p, const QRectF &stage) const {
    const qreal r = 11;
    const QPointF c(stage.right() - r - 7, stage.top() + r + 7);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 110));                       // soft shadow for separation
    p.drawEllipse(c + QPointF(0, 1.2), r + 0.5, r + 0.5);
    p.setBrush(UiTheme::accent());
    p.drawEllipse(c, r, r);
    p.setPen(QPen(Qt::white, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    QPainterPath check;
    check.moveTo(c.x() - 4.4, c.y() + 0.2);
    check.lineTo(c.x() - 1.2, c.y() + 3.4);
    check.lineTo(c.x() + 4.6, c.y() - 3.7);
    p.drawPath(check);
}

void StylePreviewWidget::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);

    const QRectF stage = QRectF(rect());
    paintStage(p, stage);

    // Clip text to the rounded stage.
    QPainterPath clipPath;
    clipPath.addRoundedRect(stage, 10, 10);
    p.setClipPath(clipPath);

    if (m_thumbnail) {
        // Clamp outline/shadow so tiny text stays legible.
        const SubtitleStyle saved = m_style;
        m_style.outlineWidth = qMin(m_style.outlineWidth, 2);
        m_style.shadowWidth  = qMin(m_style.shadowWidth, 1);
        drawSubtitleBlock(p, stage, /*fitToBox=*/true);
        m_style = saved;
        if (m_selected)
            drawSelectionBadge(p, stage);
        return;
    }

    drawSubtitleBlock(p, stage, /*fitToBox=*/false);
}
