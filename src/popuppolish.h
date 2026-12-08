#pragma once

class QApplication;

// Popup polish for the whole application:
//  1. QComboBox popups are forced into classic list behaviour on Fusion —
//     Fusion (like macOS) treats non-editable combos as menu popups, which
//     ignores QComboBox::maxVisibleItems, renders *every* row clamped only to
//     the screen height, and paints an opaque square panel behind the view.
//  2. Popup windows (combo containers + QMenu) are made translucent so the
//     rounded corners already drawn via QSS are actually transparent corners,
//     not opaque square frames behind a rounded facade.
//
// Call once, before the theme stylesheet is applied, right where the Fusion
// style is installed.
namespace PopupPolish {
void install(QApplication &app);
}
