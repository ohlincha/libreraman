// Shared by the GUI tests: does every page of the main window fit a given size without scrolling or clipping?
#pragma once

#include "gui/mainwindow.h"
#include "gui/measurepage.h"
#include "gui/page.h"

#include <QAbstractButton>
#include <QAbstractScrollArea>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabWidget>
#include <QTest>

namespace fit {

// Visible controls of `root` that are squashed below their minimum size or stick out of their parent; empty =
// all fit. Lists and logs scroll inside their own box: widgets inside a scroll area's viewport are skipped.
inline QStringList clipped(QWidget* root) {
    QStringList out;
    const auto name = [](const QWidget* w) {
        QString t;
        if (auto* b = qobject_cast<const QAbstractButton*>(w)) t = b->text();
        else if (auto* l = qobject_cast<const QLabel*>(w)) t = l->text().left(30);
        return QStringLiteral("%1 '%2' %3").arg(QString::fromLatin1(w->metaObject()->className()), t, w->objectName());
    };
    for (QWidget* w : root->findChildren<QWidget*>()) {
        if (!w->isVisible() || w->isWindow())
            continue;
        bool inScroll = false;
        for (QWidget* p = w->parentWidget(); p && p != root; p = p->parentWidget())
            if (auto* sa = qobject_cast<QAbstractScrollArea*>(p); sa && w != sa->viewport() && sa->viewport()->isAncestorOf(w))
                inScroll = true;
        if (inScroll)
            continue;
        QWidget* parent = w->parentWidget();
        if (parent && !parent->rect().contains(w->geometry()) && w->geometry().width() > 0)
            out << QStringLiteral("%1 outside its parent (%2 in %3x%4)")
                       .arg(name(w))
                       .arg(QStringLiteral("%1,%2 %3x%4").arg(w->x()).arg(w->y()).arg(w->width()).arg(w->height()))
                       .arg(parent->width())
                       .arg(parent->height());
        const bool control = qobject_cast<QAbstractButton*>(w) || qobject_cast<QComboBox*>(w) ||
                             qobject_cast<QAbstractSpinBox*>(w) ||
                             (qobject_cast<QLabel*>(w) && !qobject_cast<QLabel*>(w)->wordWrap());
        const QSize min = w->minimumSizeHint();
        if (control && min.isValid() && (w->width() < min.width() - 1 || w->height() < min.height() - 1))
            out << QStringLiteral("%1 squashed (%2x%3 < %4x%5)")
                       .arg(name(w))
                       .arg(w->width())
                       .arg(w->height())
                       .arg(min.width())
                       .arg(min.height());
    }
    return out;
}

// clipped() for every tab of the visible tab widgets in `root` (nested ones too), named by their tab texts.
inline QStringList clippedInTabs(QWidget* root, const QString& prefix = {}) {
    QStringList out;
    for (QTabWidget* tw : root->findChildren<QTabWidget*>()) {
        if (!tw->isVisible() || tw->parentWidget() == nullptr)
            continue;
        bool nested = false;                       // handled by the enclosing tab widget's own pass
        for (QWidget* p = tw->parentWidget(); p && p != root; p = p->parentWidget())
            if (qobject_cast<QTabWidget*>(p)) nested = true;
        if (nested)
            continue;
        const int was = tw->currentIndex();
        for (int i = 0; i < tw->count(); ++i) {
            if (!tw->isTabVisible(i))
                continue;
            tw->setCurrentIndex(i);
            QApplication::processEvents();
            const QString name = prefix + tw->tabText(i).remove(QLatin1Char('&')) + QStringLiteral(" tab: ");
            for (const QString& c : clipped(tw->widget(i)))
                out << name + c;
            out << clippedInTabs(tw->widget(i), name);
        }
        tw->setCurrentIndex(was);
        QApplication::processEvents();
    }
    return out;
}

// Every page at `size`: the window keeps that size (no page needs more), the Measure settings column does not
// scroll, and nothing on the page is clipped. Returns the problems (empty = fits).
inline QStringList check(lr::gui::MainWindow* win, QSize size) {
    QStringList out;
    const int was = win->currentArea();
    for (int i = 0; i < lr::gui::pageAreas().size(); ++i) {
        win->showArea(i);
        win->resize(size);
        QApplication::processEvents();
        QTest::qWait(30);
        QApplication::processEvents();
        const QString area = lr::gui::pageAreas()[i];
        // (the window's own minimum, 1000×640, is set explicitly: its layout's minimum is what the pages need)
        if (win->size() != size || win->minimumSizeHint().width() > size.width() ||
            win->minimumSizeHint().height() > size.height())
            out << QStringLiteral("%1: window %2x%3 (minimum %4x%5)")
                       .arg(area)
                       .arg(win->width())
                       .arg(win->height())
                       .arg(win->minimumSizeHint().width())
                       .arg(win->minimumSizeHint().height());
        if (i == 0) {   // the settings column is a scroll area only as a last resort: it must not scroll
            QScrollArea* sa = win->measurePage()->settingsScrollArea();
            if (const int over = sa->verticalScrollBar()->maximum(); over > 0)
                out << QStringLiteral("Measure: settings column scrolls by %1 px").arg(over);
            if (sa->widget()->width() > sa->viewport()->width())
                out << QStringLiteral("Measure: settings column %1 px wide in %2 px")
                           .arg(sa->widget()->width())
                           .arg(sa->viewport()->width());
            for (const QString& c : clipped(sa->widget()))
                out << QStringLiteral("Measure settings: ") + c;
        }
        // side panels are scroll areas only as a last resort: none may need to scroll (lists and tables are
        // QAbstractScrollAreas but not QScrollAreas: they scroll inside their own box)
        for (QScrollArea* sa : win->page(area)->findChildren<QScrollArea*>())
            if (sa->isVisible() && sa->widgetResizable())
                if (const int over = sa->verticalScrollBar()->maximum(); over > 0)
                {
                    out << QStringLiteral("%1: panel %2 scrolls by %3 px").arg(area, sa->objectName()).arg(over);
                }
        if (QWidget* pg = win->page(area); pg->minimumSizeHint().width() > pg->width() ||
                                           pg->minimumSizeHint().height() > pg->height())
            out << QStringLiteral("%1: page needs %2x%3, has %4x%5")
                       .arg(area)
                       .arg(pg->minimumSizeHint().width())
                       .arg(pg->minimumSizeHint().height())
                       .arg(pg->width())
                       .arg(pg->height());
        for (const QString& c : clipped(win->page(area)))
            out << area + QStringLiteral(": ") + c;
        for (const QString& c : clippedInTabs(win->page(area)))
            out << area + QStringLiteral(": ") + c;
    }
    win->showArea(was);
    return out;
}

}  // namespace fit
