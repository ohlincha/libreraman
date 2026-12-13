#pragma once
// The sign-in page (as in LibreIR and LibreUVVis, without an administrator): "Who is measuring?", the last user, time and notes,
// a search box over the user list, Start and New user… (with "Is this you?" for names that look alike). No password.
#include "core/users.h"

#include <QWidget>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

namespace lr::gui {

class LoginPage : public QWidget {
    Q_OBJECT
public:
    explicit LoginPage(QWidget* parent = nullptr);
    void reload(const QString& dataRoot, const QString& instrument);   // the list, the last user and their notes
    bool eventFilter(QObject* o, QEvent* e) override;
    void start();                                      // sign in the selected user (Start, or Enter)

signals:
    void signIn(const lr::User& user);

private:
    void filter();
    void newUser();
    QString m_root;
    lr::UserStore m_store{QString()};
    QLabel *m_last = nullptr, *m_notes = nullptr;
    QLineEdit* m_search = nullptr;
    QListWidget* m_list = nullptr;
    QPushButton* m_start = nullptr;
};

}  // namespace lr::gui
