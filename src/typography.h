#pragma once

// Typography helpers for the "Apple-like" type ramp.
//
// QSS cannot express letter-spacing, so tracking is applied here in C++;
// sizes/weights/colors stay in theme.qss (resolved above widget fonts) so
// every label remains themeable in one place.
//
// Tracking follows Apple's rule: larger text is set tighter, small text a
// touch looser. Sizes live in QSS; only the tracking signs live here.

#include <QFont>
#include <QWidget>

namespace Typography {

// Kern display/title faces tighter; captions slightly looser.
inline void setTracking(QWidget *w, qreal absolutePt) {
    if (!w) return;
    QFont f = w->font();
    f.setLetterSpacing(QFont::AbsoluteSpacing, absolutePt);
    w->setFont(f);
}

// Monospace with tabular figures — timecodes, counters, technical readouts.
inline QFont mono(qreal pointSize = 9.0) {
    QFont f(QStringLiteral("Cascadia Mono"), pointSize);
    f.setStyleHint(QFont::Monospace);
    f.setStyleStrategy(QFont::PreferAntialias);
    return f;
}

} // namespace Typography
