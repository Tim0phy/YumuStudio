#pragma once
// Prevents accidental value changes on menus/controls while the user is
// scrolling the page. In Qt, QComboBox (and QAbstractSpinBox) change their
// value on every wheel tick under the cursor — scrolling a page whose
// cursor happens to rest on a combo silently rewrites the setting.
//
// Policy: a wheel event over a guarded control never edits it. Instead the
// event is forwarded to the nearest enclosing QAbstractScrollArea (the page
// scrolls naturally); when there is none, the wheel is swallowed.
// Keyboard and typed input are unaffected. Combo popups list views are not
// combo boxes, so wheel-scrolling an open popup keeps working.
void installWheelGuard();
