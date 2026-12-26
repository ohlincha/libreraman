#pragma once
// The command of a control (gui/windowcommands.h) where its caption does not say what it sets: PAGE.WHAT
#include <QPlainTextEdit>
#include <QTabBar>
#include <QTabWidget>
#include <QWidget>
#include <initializer_list>
#include <utility>

namespace lr::gui {
inline void setCommand(QObject* o, const QString& name) { if (o) o->setProperty("command", name); }
inline void setCommand(QTabWidget* t, const QString& name) { if (t) t->tabBar()->setProperty("command", name); }
inline void setCommands(const QString& page, std::initializer_list<std::pair<QObject*, const char*>> all) {
    for (const auto& [o, name] : all) {
        auto* t = qobject_cast<QTabWidget*>(o);
        setCommand(t ? static_cast<QObject*>(t->tabBar()) : o, page + '.' + QString::fromLatin1(name));
    }
}
}  // namespace lr::gui
