#pragma once
// Follows the Controller while a user is signed in and writes the usage row and the session log (core/usage.h):
// connections, every spectrum saved (single spectra with their file, series spectra by series and number), errors
// and problem notes.
#include "core/usage.h"

#include <QObject>

class QTimer;

namespace lr::gui {

class Controller;

class UsageRecorder : public QObject {
    Q_OBJECT
public:
    UsageRecorder(Controller* ctl, QObject* parent = nullptr);
    ~UsageRecorder() override;
    bool signIn(const QString& dataRoot, const QString& name, const QString& slug, const QString& group,
                QString* error = nullptr);
    void signOut(const QString& how);   // "signed out", "auto sign-out", "program closed"
    void problem(const QString& note);
    void activity() { if (active()) m_row.end = QDateTime::currentDateTime(); }   // input in the window
    bool active() const { return !m_row.log.isEmpty(); }
    UsageRow row() const { return m_row; }
    QString root() const { return m_root; }

private:
    void onEvent(const QJsonObject& e);
    void write(QJsonObject e);
    void noteInstrument();

    Controller* m_ctl;
    UsageRow m_row;
    QString m_root;
    QTimer* m_flush = nullptr;                  // the usage table is rewritten at most every 5 s while measuring
};

}  // namespace lr::gui
