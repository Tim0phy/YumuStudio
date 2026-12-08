#pragma once

// Minimal line-glyph icon set, drawn with QPainter in a single accent-neutral
// color so it adapts to both themes. Qt Widgets cannot recolor SVG assets via
// stylesheets, so glyphs are rendered on demand into a QPixmap instead.
// All glyphs live on a 24x24 grid, stroke style inspired by SF Symbols:
// 1.7px stroke, round caps and joins, optical balance over literal symmetry.

#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

namespace UiIcon {

enum class Glyph {
    House,       // Workspace
    Cpu,         // Models
    Gear,        // Settings
    Folder,      // Open media
    Waveform,    // Transcribe
    Globe,       // Translate
    TrayUp,      // Export
    TranslateDoc,// Correct (freed for future use)
    Stop,        // Filled rounded stop square
    PlayFill,    // Filled rounded play triangle (preview player)
    PauseFill,   // Filled rounded pause bars
    VolumeMuted, // Speaker body + diagonal off-slash
    VolumeLow,   // Speaker body + one wave
    VolumeHigh,  // Speaker body + two waves
};

inline void paintGlyph(QPainter &p, Glyph glyph) {
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setBrush(Qt::NoBrush);
    QPen pen(p.pen().color(), 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);

    switch (glyph) {
    case Glyph::House: {
        QPainterPath path;
        path.moveTo(4.2, 11.6); path.lineTo(12.0, 4.6); path.lineTo(19.8, 11.6);   // roof
        path.moveTo(6.6, 9.8);  path.lineTo(6.6, 19.2); path.lineTo(17.4, 19.2); path.lineTo(17.4, 9.8); // walls
        path.moveTo(10.2, 19.2); path.lineTo(10.2, 14.6); path.lineTo(13.8, 14.6); path.lineTo(13.8, 19.2); // door
        p.drawPath(path);
        break;
    }
    case Glyph::Cpu: {
        p.drawRoundedRect(QRectF(7.0, 7.0, 10.0, 10.0), 1.8, 1.8);
        p.drawRoundedRect(QRectF(10.3, 10.3, 3.4, 3.4), 0.8, 0.8);
        for (double c : {9.2, 12.0, 14.8}) {
            p.drawLine(QPointF(c, 7.0), QPointF(c, 4.4));   // top pins
            p.drawLine(QPointF(c, 17.0), QPointF(c, 19.6)); // bottom pins
            p.drawLine(QPointF(7.0, c), QPointF(4.4, c));   // left pins
            p.drawLine(QPointF(17.0, c), QPointF(19.6, c)); // right pins
        }
        break;
    }
    case Glyph::Gear: {
        p.drawEllipse(QPointF(12.0, 12.0), 3.1, 3.1);
        for (int i = 0; i < 8; ++i) {
            const double a = i * 3.14159265 / 4.0;
            const double c = qCos(a), s = qSin(a);
            p.drawLine(QPointF(12.0 + 5.3 * c, 12.0 + 5.3 * s),
                       QPointF(12.0 + 8.0 * c, 12.0 + 8.0 * s));
        }
        break;
    }
    case Glyph::Folder: {
        // Simple folder: back tab + body, drawn as one continuous outline.
        QPainterPath path;
        path.moveTo(4.2, 8.0);
        path.lineTo(4.2, 17.6);
        path.quadTo(4.2, 19.0, 5.6, 19.0);
        path.lineTo(18.4, 19.0);
        path.quadTo(19.8, 19.0, 19.8, 17.6);
        path.lineTo(19.8, 9.6);
        path.quadTo(19.8, 8.2, 18.4, 8.2);
        path.lineTo(11.4, 8.2);
        path.lineTo(9.6, 5.3);   // tab slope
        path.lineTo(5.5, 5.3);
        path.quadTo(4.2, 5.3, 4.2, 6.7);
        path.closeSubpath();
        p.drawPath(path);
        break;
    }
    case Glyph::Waveform: {
        const double xs[] = {4.5, 8.5, 12.5, 16.5, 19.8};
        const double half[] = {3.0, 6.0, 9.0, 6.0, 3.2};
        for (int i = 0; i < 5; ++i)
            p.drawLine(QPointF(xs[i], 12.0 - half[i]), QPointF(xs[i], 12.0 + half[i]));
        break;
    }
    case Glyph::Globe: {
        p.drawEllipse(QPointF(12.0, 12.0), 8.0, 8.0);
        p.drawEllipse(QPointF(12.0, 12.0), 3.6, 8.0);
        p.drawLine(QPointF(4.1, 12.0), QPointF(19.9, 12.0));
        const double dy = 4.2, r = 8.0;
        const double half = qSqrt(qMax(0.0, r * r - dy * dy));
        p.drawLine(QPointF(12.0 - half, 12.0 - dy), QPointF(12.0 + half, 12.0 - dy));
        p.drawLine(QPointF(12.0 - half, 12.0 + dy), QPointF(12.0 + half, 12.0 + dy));
        break;
    }
    case Glyph::TrayUp: {
        QPainterPath tray;
        tray.moveTo(4.2, 13.4);
        tray.lineTo(4.2, 17.2);
        tray.quadTo(4.2, 19.4, 6.4, 19.4);
        tray.lineTo(17.6, 19.4);
        tray.quadTo(19.8, 19.4, 19.8, 17.2);
        tray.lineTo(19.8, 13.4);                                 // open tray
        tray.moveTo(12.0, 14.6); tray.lineTo(12.0, 3.8);          // arrow shaft
        tray.moveTo(8.3, 7.6);   tray.lineTo(12.0, 3.8); tray.lineTo(15.7, 7.6); // arrow head
        p.drawPath(tray);
        break;
    }
    case Glyph::Stop:
        p.setBrush(p.pen().color());
        p.drawRoundedRect(QRectF(6.5, 6.5, 11.0, 11.0), 2.2, 2.2);
        break;
    case Glyph::PlayFill: {
        // Solid triangle; the 1.7 round-join stroke softens the corners
        // enough to read as SF Symbols' "fill" variants.
        QPainterPath tri;
        tri.moveTo(7.4, 5.0);
        tri.lineTo(7.4, 19.0);
        tri.lineTo(19.4, 12.0);
        tri.closeSubpath();
        p.setBrush(p.pen().color());
        p.drawPath(tri);
        break;
    }
    case Glyph::PauseFill: {
        p.setPen(Qt::NoPen);
        p.setBrush(p.pen().color());
        p.drawRoundedRect(QRectF(7.0, 5.2, 3.6, 13.6), 1.8, 1.8);
        p.drawRoundedRect(QRectF(13.4, 5.2, 3.6, 13.6), 1.8, 1.8);
        break;
    }
    case Glyph::VolumeMuted:
    case Glyph::VolumeLow:
    case Glyph::VolumeHigh: {
        // Speaker body (filled): small back plate + opening cone.
        QPainterPath sp;
        sp.moveTo(4.4, 10.0);
        sp.lineTo(8.2, 10.0);
        sp.lineTo(12.6, 5.5);
        sp.quadTo(13.4, 4.9, 13.4, 6.2);
        sp.lineTo(13.4, 17.8);
        sp.quadTo(13.4, 19.1, 12.6, 18.5);
        sp.lineTo(8.2, 14.0);
        sp.lineTo(4.4, 14.0);
        sp.quadTo(3.8, 14.0, 3.8, 13.4);
        sp.lineTo(3.8, 10.6);
        sp.quadTo(3.8, 10.0, 4.4, 10.0);
        sp.closeSubpath();
        QPen stroke = p.pen();
        p.setBrush(stroke.color());
        p.drawPath(sp);
        p.setBrush(Qt::NoBrush);
        p.setPen(stroke);
        if (glyph == Glyph::VolumeMuted) {
            p.drawLine(QPointF(16.0, 8.6), QPointF(20.4, 15.6));   // off-slash
        } else if (glyph == Glyph::VolumeLow) {
            p.drawArc(QRectF(14.4, 8.8, 6.0, 6.4), 40 * 16, -80 * 16);
        } else {
            p.drawArc(QRectF(14.4, 8.8, 6.0, 6.4), 40 * 16, -80 * 16);
            p.drawArc(QRectF(16.8, 6.9, 9.0, 10.2), 40 * 16, -80 * 16);
        }
        break;
    }
    case Glyph::TranslateDoc: {
        QPainterPath doc;
        doc.moveTo(6.0, 3.6); doc.lineTo(13.4, 3.6); doc.lineTo(18.0, 8.2); doc.lineTo(18.0, 20.4);
        doc.lineTo(6.0, 20.4); doc.closeSubpath();
        doc.moveTo(13.4, 3.6); doc.lineTo(13.4, 8.2); doc.lineTo(18.0, 8.2);
        p.drawPath(doc);
        break;
    }
    }
}

inline QIcon glyph(Glyph g, const QColor &color) {
    QIcon icon;
    const int sizes[] = {16, 20, 24, 32, 48};
    for (int px : sizes) {
        const int d = px;
        QPixmap pm(d, d);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.scale(d / 24.0, d / 24.0);
        p.setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        paintGlyph(p, g);
        p.end();
        icon.addPixmap(pm, QIcon::Normal, QIcon::Off);
        icon.addPixmap(pm, QIcon::Active, QIcon::Off);
    }
    return icon;
}

} // namespace UiIcon
