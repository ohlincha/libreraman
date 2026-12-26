#pragma once
// Everything the window can do, as commands: LibreRamanCLI --remote COMMAND [arguments], POST /window of the local API.
// Every control and menu entry has its command in the property "command": the page and its caption ("data.baseline",
// "file.usage-log"), given once and kept when the caption changes (Connect/Disconnect). A few general commands (state, page,
// open, answer, picture, ...) come on top. tests/golden/window-commands.txt holds the names: scripts rely on them.
//
// Laser: a command starts a measurement only when POST /measure would (setPermission); the questions of the window stay.
// "Allow remote measurements" can only be switched on at the instrument. GUI thread only.
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <functional>

class QAction;
class QTimer;
class QWidget;

namespace lr::gui {

class MainWindow;

class WindowCommands : public QObject {
    Q_OBJECT
public:
    using Reply = std::function<void(const QJsonObject&)>;
    explicit WindowCommands(MainWindow* w);

    void bind();                                        // names the controls that have no command yet
    void run(const QJsonObject& request, const Reply& reply);   // {"command", "args": [...], "cwd"}; replies once, perhaps later
    QStringList names();                                // general commands and those of all controls there are now
    QStringList uncovered();                            // controls without a usable command
    void setPermission(std::function<QString()> f) { m_permission = std::move(f); }   // why nothing may be measured ("": allowed)
    bool running() const { return m_running; }          // a command is at work (or its question is open)

private:
    QList<QObject*> controls();
    QObject* find(const QString& name);
    QJsonObject describe(QObject* o) const;
    QJsonObject state();
    QString refusal(QObject* o) const;                  // why the control cannot be used now
    void show(QWidget* w);                              // its page and tab to the front
    QJsonObject use(QObject* o, QStringList args, std::function<void()>* later);
    QJsonObject answer(const QString& a);               // to the open question; {} : answered
    QJsonObject question() const;
    void begin(std::function<void()> f);
    void watch();
    void finish(QJsonObject o);
    QString path(const QString& p) const;

    MainWindow* m_w;
    std::function<QString()> m_permission;
    QString m_cwd, m_name;
    QStringList m_answers;
    bool m_replace = false, m_running = false, m_messageBad = false;
    QStringList m_messages;
    QPointer<QObject> m_answered;                       // a dialog that is closing
    Reply m_reply;
    QTimer* m_timer;
};

}  // namespace lr::gui
