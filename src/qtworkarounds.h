#ifndef QTWORKAROUNDS_H
#define QTWORKAROUNDS_H

// Workarounds for crashes in particular Qt versions (see qtworkarounds.cpp).
// Each one is limited to the versions it was found in, so that a fixed Qt
// gets its own behaviour back.

#include <Qt>

// To be called once after the QApplication exists, before windows are built.
void installQtWorkarounds();

// The cursor shape for "the app is busy for a moment" (instead of
// Qt::WaitCursor, which crashes Qt 6.11.0 and 6.11.1 on macOS).
Qt::CursorShape busyCursorShape();

#endif // QTWORKAROUNDS_H
