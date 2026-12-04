#include "qtworkarounds.h"

#if defined(Q_OS_MACOS)

#include <QAbstractItemView>
#include <QAccessible>
#include <QAccessibleWidget>
#include <QHeaderView>
#include <QListView>
#include <QTableView>
#include <QTreeView>
#include <QVersionNumber>

namespace {

// The Qt version the app runs with (not the one it was built with: a build
// against one Qt can run with another).
bool runtimeQtIn(int major, int minorFrom, int minorTo, int patchTo = -1)
{
    const QVersionNumber v = QVersionNumber::fromString(QLatin1String(qVersion()));
    if (v.majorVersion() != major || v.minorVersion() < minorFrom || v.minorVersion() > minorTo)
        return false;
    return patchTo < 0 || v.minorVersion() < minorTo || v.microVersion() <= patchTo;
}

// Qt 6.10 and 6.11 on macOS (qcocoaaccessibilityelement.mm): the cocoa plugin
// represents every item view as a native table with placeholder elements for
// its rows and cells, and the placeholders carry the id of the view's
// accessible interface. When one of them is released, its dealloc deletes
// that interface, together with the cell interfaces it owns. Asking for the
// selected children of a view (as VoiceOver and other assistive clients do)
// creates elements for the selected cells, which replaces placeholders, and
// then goes on with cell interfaces that were just deleted: a crash in
// -[QMacAccessibilityElement accessibilitySelectedChildren] as soon as a row
// with more than one cell is selected (the loot structure table). Qt's dev
// branch no longer deletes interfaces in dealloc (after 6.11).
//
// Workaround: item views get a plain accessible interface with their role
// and name but without the table and selection interfaces, so the plugin
// builds no table representation for them. Assistive clients then see the
// view as one element, without its rows.
QAccessibleInterface *itemViewWithoutTable(const QString&, QObject *object)
{
    QAbstractItemView *view = qobject_cast<QAbstractItemView *>(object);
    if (!view || qobject_cast<QHeaderView *>(view))
        return nullptr;
    QAccessible::Role role = QAccessible::List;
    if (qobject_cast<QTableView *>(view))
        role = QAccessible::Table;
    else if (qobject_cast<QTreeView *>(view))
        role = QAccessible::Tree;
    return new QAccessibleWidget(view, role);
}

} // namespace

#endif

void installQtWorkarounds()
{
#if defined(Q_OS_MACOS)
    // (installed last, so it is asked before Qt's own factory)
    if (runtimeQtIn(6, 10, 11))
        QAccessible::installFactory(itemViewWithoutTable);
#endif
}

Qt::CursorShape busyCursorShape()
{
#if defined(Q_OS_MACOS)
    // Qt 6.11.0 and 6.11.1 (qt_mac_cgImageFormatForImage in qcoregraphics.mm)
    // release the color space of an image before CGImageCreate uses it. The
    // wait cursor is drawn from a picture with a color profile, so the first
    // Qt::WaitCursor crashes in QImage::toCGImage() whenever the freed color
    // space was already reused. The busy cursor is one of macOS's own and
    // needs no picture. Fixed on Qt's 6.11 branch (6.11.2). (Homebrew Qt
    // 6.11.1 on macOS 27, 27.11.2026: a program that only sets the wait
    // cursor crashed in 5 of 5 runs, with the busy cursor in none of 4.)
    if (runtimeQtIn(6, 11, 11, 1))
        return Qt::BusyCursor;
#endif
    return Qt::WaitCursor;
}
