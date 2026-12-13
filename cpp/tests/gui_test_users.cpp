// Users and the usage log (guideline 6e, as in LibreUVVis): the window starts on "Who is measuring?", signing in
// gives a folder per user and a usage row with a session log, saved spectra are counted, Sign out and the automatic
// sign-out go back to the sign-in page, and switching sign-in off leaves the program open without a user.
#include "core/spectrum.h"
#include "core/usage.h"
#include "core/users.h"
#include "gui/controller.h"
#include "gui/loginpage.h"
#include "gui/mainwindow.h"
#include "gui/measurepage.h"
#include "gui/page.h"
#include "gui/usagerecorder.h"

#include <QAction>
#include <QMenuBar>
#include <QSettings>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTest>

using namespace lr::gui;

class GuiTestUsers : public QObject {
    Q_OBJECT
    QTemporaryDir m_home;
    QString root() const { return m_home.path() + QStringLiteral("/data"); }
    static bool menuVisible(MainWindow& w, const QString& text) {
        for (QAction* a : w.menuBar()->actions())
            if (a->text() == text) return a->isVisible();
        return false;
    }
    static QAction* action(MainWindow& w, const QString& name) {
        return w.findChild<QAction*>(name);
    }
private slots:
    void initTestCase() {
        qunsetenv("LIBRERAMAN_USER");
        qputenv("HOME", m_home.path().toUtf8());
        qputenv("XDG_CONFIG_HOME", (m_home.path() + QStringLiteral("/cfg")).toUtf8());
        qputenv("LIBRERAMAN_DATA_ROOT", root().toUtf8());
        QCoreApplication::setOrganizationName(QStringLiteral("LibreRamanTest"));
        QCoreApplication::setApplicationName(QStringLiteral("gui_test_users"));
        setDialogsEnabled(false);
    }

    void signInAndOut() {
        lr::UserStore s(root());
        QVERIFY(s.load());
        lr::User u;
        QString e;
        QVERIFY2(s.add(QStringLiteral("Björn Lind"), QStringLiteral("Ohlin"), &u, &e), qPrintable(e));
        Controller ctl;
        MainWindow w(&ctl);
        auto* top = qobject_cast<QStackedWidget*>(w.centralWidget());
        QVERIFY(top);
        QCOMPARE(top->currentWidget(), static_cast<QWidget*>(w.loginPage()));
        QVERIFY(!w.signedIn());
        QVERIFY(!menuVisible(w, QStringLiteral("&Measure")));
        QVERIFY(menuVisible(w, QStringLiteral("&Help")));

        QVERIFY(w.signInBySlug(QStringLiteral("bjorn-lind")));
        QVERIFY(w.signedIn());
        QVERIFY(top->currentWidget() != w.loginPage());
        QVERIFY(menuVisible(w, QStringLiteral("&Measure")));
        QVERIFY2(w.measurePage()->folder().startsWith(root() + QStringLiteral("/bjorn-lind/")),
                 qPrintable(w.measurePage()->folder()));
        QVector<lr::UsageRow> rows = lr::usage::read(root());
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows[0].user, QStringLiteral("Björn Lind"));
        QCOMPARE(rows[0].group, QStringLiteral("Ohlin"));
        QVERIFY(rows[0].ended.isEmpty());

        // a saved spectrum and an error are counted; an unsaved one is not
        lr::Spectrum sp;
        sp.setMeta(QStringLiteral("sample"), QStringLiteral("toluene"));
        emit ctl.spectrum(sp);
        sp.setMeta(QStringLiteral("file"), root() + QStringLiteral("/bjorn-lind/x.csv"));
        emit ctl.spectrum(sp);
        emit ctl.error(QStringLiteral("No instrument connected."));
        w.usageRecorder()->problem(QStringLiteral("laser tile stays orange"));

        QAction* out = action(w, QStringLiteral("signOut"));
        QVERIFY(out);
        out->trigger();
        QVERIFY(!w.signedIn());
        QCOMPARE(top->currentWidget(), static_cast<QWidget*>(w.loginPage()));
        QVERIFY(!w.measurePage()->folder().contains(QStringLiteral("bjorn-lind")));
        rows = lr::usage::read(root());
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows[0].spectra, 1);
        QCOMPARE(rows[0].errors, 1);
        QCOMPARE(rows[0].problems, QStringList{QStringLiteral("laser tile stays orange")});
        QCOMPARE(rows[0].ended, QStringLiteral("signed out"));
        QCOMPARE(rows[0].level(), 2);
        const QVector<QJsonObject> ev = lr::usage::readSession(root(), rows[0]);
        QStringList kinds;
        for (const QJsonObject& o : ev) kinds << o[QStringLiteral("kind")].toString();
        QCOMPARE(kinds, (QStringList{QStringLiteral("sign_in"), QStringLiteral("measurement"), QStringLiteral("error"),
                                     QStringLiteral("problem"), QStringLiteral("sign_out")}));
        QVERIFY(lr::usage::describe(ev[1]).contains(QStringLiteral("toluene")));
    }

    // signing out closes Focus, S/N and repeat windows (the next user starts without them); signing in again
    // within a second keeps both sessions
    void toolsClosedAndQuickSignIn() {
        Controller ctl;
        MainWindow w(&ctl);
        QVERIFY(w.signInBySlug(QStringLiteral("bjorn-lind")));
        w.measurePage()->openSnrDialog();
        QVERIFY(w.measurePage()->snrDialog());
        const int before = int(lr::usage::read(root()).size());
        w.findChild<QAction*>(QStringLiteral("signOut"))->trigger();
        QVERIFY(!w.measurePage()->snrDialog());
        QVERIFY(w.signInBySlug(QStringLiteral("bjorn-lind")));
        w.findChild<QAction*>(QStringLiteral("signOut"))->trigger();
        QVERIFY(w.signInBySlug(QStringLiteral("bjorn-lind")));
        w.findChild<QAction*>(QStringLiteral("signOut"))->trigger();
        const QVector<lr::UsageRow> rows = lr::usage::read(root());
        QCOMPARE(int(rows.size()), before + 2);
        QVERIFY(rows[rows.size() - 1].log != rows[rows.size() - 2].log);
    }

    // the per-day folder follows the date when nothing was chosen
    void folderFollowsDay() {
        Controller ctl;
        MainWindow w(&ctl);
        QVERIFY(w.signInBySlug(QStringLiteral("bjorn-lind")));
        QCOMPARE(w.measurePage()->folder(), MeasurePage::defaultFolder());
        w.findChild<QAction*>(QStringLiteral("signOut"))->trigger();
    }

    void autoSignOut() {
        qputenv("LIBRERAMAN_AUTO_SIGNOUT_S", "1");
        Controller ctl;
        MainWindow w(&ctl);
        QVERIFY(w.signInBySlug(QStringLiteral("bjorn-lind")));
        QTRY_VERIFY_WITH_TIMEOUT(!w.signedIn(), 5000);
        qunsetenv("LIBRERAMAN_AUTO_SIGNOUT_S");
        const QVector<lr::UsageRow> rows = lr::usage::read(root());
        QCOMPARE(rows.last().ended, QStringLiteral("auto sign-out"));
    }

    void signInOff() {
        Controller ctl;
        MainWindow w(&ctl);
        QVERIFY(w.signInBySlug(QStringLiteral("bjorn-lind")));
        QAction* setting = action(w, QStringLiteral("signInSetting"));
        QVERIFY(setting && setting->isChecked());
        setting->setChecked(false);
        QVERIFY(!w.signedIn());
        auto* top = qobject_cast<QStackedWidget*>(w.centralWidget());
        QVERIFY(top->currentWidget() != w.loginPage());
        QVERIFY(menuVisible(w, QStringLiteral("&Measure")));
        QVERIFY(!action(w, QStringLiteral("usageLog"))->isVisible());
        QVERIFY(!w.measurePage()->folder().contains(QStringLiteral("bjorn-lind")));
        setting->setChecked(true);                    // back on: the sign-in page
        QCOMPARE(top->currentWidget(), static_cast<QWidget*>(w.loginPage()));
        QSettings().remove(QStringLiteral("users"));
    }
};

QTEST_MAIN(GuiTestUsers)
#include "gui_test_users.moc"
