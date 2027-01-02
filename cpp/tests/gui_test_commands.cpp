// Every control of the window has its command (gui/windowcommands.h), the names stay, and what starts the laser stays guarded.
#include <QtTest>
#include <QMessageBox>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

#include "gui/apiserver.h"
#include "gui/controller.h"
#include "gui/mainwindow.h"
#include "gui/page.h"
#include "gui/spectrumbrowser.h"
#include "gui/windowcommands.h"

using namespace lr::gui;

class GuiTestCommands : public QObject {
    Q_OBJECT
    std::unique_ptr<Controller> m_ctl;
    std::unique_ptr<MainWindow> m_win;
    QTemporaryDir m_dir;
    QJsonObject run(const QString& c, const QStringList& a = {}) {
        QJsonObject out;
        bool done = false;
        m_win->commands()->run({{"command", c}, {"args", QJsonArray::fromStringList(a)}, {"cwd", m_dir.path()}}, [&](const QJsonObject& o) { out = o; done = true; });
        if (!QTest::qWaitFor([&] { return done; }, 20000)) qWarning() << "no answer:" << c << a;
        return out;
    }
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("LibreRamanTest"), QCoreApplication::setApplicationName("gui_test_commands");
        QSettings().clear();
        QSettings().setValue("gui/instrument_menu", "files");   // as an older version left it
        m_ctl = std::make_unique<Controller>();
        m_win = std::make_unique<MainWindow>(m_ctl.get());
        m_win->show();
    }
    void everyControl() {
        QStringList u;
        for (int i = 0; i < pageAreas().size(); ++i) { m_win->showArea(i); for (const QString& l : m_win->commands()->uncovered()) if (!u.contains(l)) u << l; }
        for (const QString& l : u) fprintf(stderr, "NAME %s\n", qPrintable(l));

        const QString file = QStringLiteral(GOLDEN_DIR "/window-commands.txt");
        const QByteArray now = m_win->commands()->names().join('\n').toUtf8() + '\n';
        QFile f(file);
        if (qEnvironmentVariableIsSet("WRITE_GOLDEN")) { QVERIFY(f.open(QIODevice::WriteOnly)); f.write(now); return; }
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(u.isEmpty());
        QStringList expected = QString::fromUtf8(f.readAll()).remove('\r').split('\n');
#if !defined(Q_OS_UNIX) || defined(Q_OS_MACOS)
        expected.removeAll("file.put-an-icon-on-the-desktop");   // only where a desktop file is written
#endif
        QStringList have = QString::fromUtf8(now).split('\n');
#if defined(Q_OS_WIN)
        QCOMPARE(have.removeAll("instrument.repair-usb-drivers"), 1);   // only on Windows
#endif
        for (const QString& l : have) if (!expected.contains(l)) fprintf(stderr, "NOT EXPECTED %s\n", qPrintable(l));
        for (const QString& l : expected) if (!have.contains(l)) fprintf(stderr, "MISSING %s\n", qPrintable(l));
        QCOMPARE(have, expected);
    }
    void notConnected() { QCOMPARE(run("state")["instrument"].toString(), QString("Not connected (Cora 5000)")); }
    void filesAndQuestions() {
        QFile f(m_dir.filePath("line.csv"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("shift,intensity\n");
        for (int i = 0; i < 400; ++i) f.write(QString("%1,%2\n").arg(200 + 5 * i).arg(100 + 900 * std::exp(-std::pow((i - 200) / 4.0, 2))).toUtf8());
        f.close();
        QVERIFY(!run("open", {"none.csv"})["ok"].toBool());
        QTRY_VERIFY(!QApplication::activeModalWidget());
        const QJsonObject o = run("open", {"line.csv"});
        QVERIFY2(o["ok"].toBool(), QJsonDocument(o).toJson());
        QVERIFY(run("picture", {"p.png"})["ok"].toBool());
        QVERIFY(!run("picture", {"p.png"})["ok"].toBool());
        QVERIFY(run("picture", {"p.png", "--replace"})["ok"].toBool());
        QVERIFY(!run("page", {"nowhere"})["choices"].toArray().isEmpty());
    }
    // open --laser-nm belongs to that one call: refused while a question is open, it leaves nothing for a later
    // File > Open (review 01-02)
    void openLaserOneCall() {
        auto* b = m_win->findChild<SpectrumBrowser*>();
        QVERIFY(b);
        {
            QMessageBox box(QMessageBox::Question, "Busy", "Go on?", QMessageBox::Yes | QMessageBox::No, m_win.get());
            box.setWindowModality(Qt::ApplicationModal);
            box.show();
            QTRY_VERIFY(QApplication::activeModalWidget() == &box);
            QVERIFY(!run("open", {"a.spc", "--laser-nm", "785"})["ok"].toBool());
            QCOMPARE(b->laserForNextOpen(), 0.0);
            box.close();
        }
        QTRY_VERIFY(!QApplication::activeModalWidget());
        QCOMPARE(b->laserForNextOpen(), 0.0);
        QVERIFY(run("open", {"line.csv", "--laser-nm", "785"})["ok"].toBool());
        QCOMPARE(b->laserForNextOpen(), 0.0);
        QVERIFY(!run("open", {"none.csv", "--laser-nm", "785"})["ok"].toBool());
        QTRY_VERIFY(!QApplication::activeModalWidget());
        QCOMPARE(b->laserForNextOpen(), 0.0);
    }
    // the same through LibreRamanCLI --remote: its answers (JSON) and exit codes
    void commandLine() {
        const QString api = m_dir.filePath("api.json");
        QString error;
        QVERIFY2(m_win->apiServer()->start(0, api, &error), qPrintable(error));
        const auto cli = [&](const QStringList& args, int code) {
            QProcess p;
            QProcessEnvironment e = QProcessEnvironment::systemEnvironment();
            e.insert("LIBRERAMAN_API_FILE", api);
            p.setProcessEnvironment(e);
            p.setWorkingDirectory(m_dir.path());
            QEventLoop loop;                            // (the window answers meanwhile, also with a question open)
            connect(&p, &QProcess::finished, &loop, &QEventLoop::quit);
            QTimer::singleShot(20000, &loop, &QEventLoop::quit);
            p.start(CLI_PATH, QStringList{"--remote"} + args);
            loop.exec();
            const QByteArray out = p.readAllStandardOutput();
            if (p.state() != QProcess::NotRunning || p.exitCode() != code) QTest::qFail(qPrintable(args.join(' ').left(80) + QString(": exit %1, ").arg(p.exitCode()) + out.left(300) + p.readAllStandardError().left(300)), __FILE__, __LINE__);
            return QJsonDocument::fromJson(out).object();
        };
        QCOMPARE(cli({"state"}, 0)["pages"].toArray().size(), pageAreas().size());
        QCOMPARE(cli({"page", "Library"}, 0)["page"].toString(), QString("Library"));
        QCOMPARE(cli({"library.results-shown", "7"}, 0)["value"].toDouble(), 7.0);
        QCOMPARE(cli({"library.results-shown", "70000"}, 1)["ok"].toBool(true), false);
        QVERIFY(!cli({"library.match-method", "nonsense"}, 1)["choices"].toArray().isEmpty());
        // a question, answered by a second call: the first call returns while the dialog is open
        QJsonObject asked, answered;
        QProcess first, second;                         // (from inside the dialog's event loop: no waiting in between)
        for (QProcess* p : {&first, &second}) p->setWorkingDirectory(m_dir.path());
        connect(&first, &QProcess::finished, this, [&](int code) {
            asked = QJsonDocument::fromJson(first.readAllStandardOutput()).object(), asked["exit"] = code;
            second.start(CLI_PATH, {"--remote", "--api-file", api, "answer", "mine.sqlite"});
        });
        connect(&second, &QProcess::finished, this, [&](int code) { answered = QJsonDocument::fromJson(second.readAllStandardOutput()).object(), answered["exit"] = code; });
        first.start(CLI_PATH, {"--remote", "--api-file", api, "library.new-library"});
        QTRY_VERIFY_WITH_TIMEOUT(answered.contains("exit"), 30000);
        QCOMPARE(asked["exit"].toInt(), 1);
        QCOMPARE(answered["exit"].toInt(), 0);
        QCOMPARE(asked["question"].toObject()["title"].toString(), QString("New library"));
        QVERIFY(QFileInfo::exists(m_dir.filePath("mine.sqlite")));
        cli({"picture", "cli.png"}, 0);
        QVERIFY(QFileInfo::exists(m_dir.filePath("cli.png")));
        cli({"picture", "cli.png"}, 1);
        QVERIFY(cli({"x." + QString(30000, 'y')}, 1)["error"].toString().size() < 100);   // (Windows takes 32767 characters)
        cli({}, 2);
        cli({"--nonsense"}, 2);
    }
    // every command that opens a dialog or a menu: all in it has a name of its own, too (the simulator, one spectrum open)
    void everyDialog() {
        QVERIFY(!run("simulator", {"maybe"})["ok"].toBool());
        QVERIFY(run("simulator", {"on"})["ok"].toBool());
        QTRY_COMPARE_WITH_TIMEOUT(run("state")["simulator"].toBool(), true, 30000);
        QTRY_VERIFY_WITH_TIMEOUT(!m_ctl->isBusy(), 30000);
        QStringList found, bad;
        // the answers come from inside the dialog's own event loop, as those of the API do
        const auto walk = [&](const QString& c, const QStringList& args) {
            bool done = false;
            int left = 8;
            std::function<void(const QJsonObject&)> next = [&](const QJsonObject& o) {
                if (!o.contains("question") || !--left) { done = true; return; }
                const QJsonObject q = o["question"].toObject();
                QStringList l;
                for (const auto& v : q["choices"].toArray()) l << v.toString();
                found << c + " > " + q["title"].toString() + ": " + l.join(" | ");
                bad += m_win->commands()->uncovered();
                QString a = l.value(l.size() - 1);
                for (const QString& t : QStringList{"No", "Cancel", "Close", "close"}) if (l.contains(t)) a = t;
                QTimer::singleShot(0, this, [&, a] { m_win->commands()->run({{"command", "answer"}, {"args", QJsonArray{a}}, {"cwd", m_dir.path()}}, next); });
            };
            m_win->commands()->run({{"command", c}, {"args", QJsonArray::fromStringList(args)}, {"cwd", m_dir.path()}}, next);
            QVERIFY2(QTest::qWaitFor([&] { return done; }, 15000), qPrintable(c));
            QVERIFY2(!QApplication::activeModalWidget() && !QApplication::activePopupWidget(), qPrintable(c));
        };
        const QStringList skip{"file.quit", "instrument.repair-usb-drivers", "instrument.shut-down-instrument", "window.connect", "window.test-user.sign-out", "file.put-an-icon-on-the-desktop", "library.open-folder", "calibration.open-folder", "window.test-user.my-folder"};
        for (const QString& c : m_win->commands()->names()) {
            if (skip.contains(c) || !c.contains('.')) continue;
            const QJsonArray all = run("commands", QStringList{c})["commands"].toArray();
            QJsonObject d;
            for (const auto& v : all) if (v.toObject()["command"].toString() == c) d = v.toObject();
            if (d["kind"] == "press") {
                if (!d["available"].toBool()) continue;
                walk(c, {});
            } else if (d["kind"] == "table" && d["rows"].toInt() > 0) walk(c, {"menu", "1"});
            else if (d["kind"] == "plot") walk(c, QStringList{"menu", QString::number((d["x_from"].toDouble() + d["x_to"].toDouble()) / 2)});
            for (QWidget* w : QApplication::topLevelWidgets()) if (w != m_win.get() && w->isVisible()) { found << c + " > window " + w->windowTitle(); bad += m_win->commands()->uncovered(); w->close(); }
        }
        bad.removeDuplicates();
        if (qEnvironmentVariableIsSet("LIST_DIALOGS")) for (const QString& l : found) fprintf(stderr, "DIALOG %s\n", qPrintable(l));
        for (const QString& l : bad) fprintf(stderr, "NAME %s\n", qPrintable(l));
        QVERIFY(bad.isEmpty());
        QVERIFY(found.size() > 20);
        QVERIFY(run("wait")["ok"].toBool());
        QVERIFY(run("simulator", {"off"})["ok"].toBool());
    }
    void laserGuarded() {
        QVERIFY(!run("instrument.allow-remote-measurements", {"on"})["ok"].toBool());
        QVERIFY(!m_win->apiServer()->remoteControl());
        QVERIFY(!run("window.connect")["ok"].toBool());
        const QJsonObject on = run("simulator", {"on"});
        QVERIFY2(on["ok"].toBool(), QJsonDocument(on).toJson(QJsonDocument::Compact));
        QTRY_COMPARE_WITH_TIMEOUT(run("state")["simulator"].toBool(), true, 30000);
        QCOMPARE(run("state")["instrument"].toString().left(10), QStringLiteral("Simulator:"));
        MeasureSettings s;
        QVERIFY(!run("measure.acquire")["ok"].toBool());
        QVERIFY(!m_ctl->isMeasuring());
        QVERIFY(run("wait")["ok"].toBool());
        // started at the window: the instrument cannot change while it measures
        QTRY_VERIFY_WITH_TIMEOUT(!m_ctl->isBusy(), 30000);
        m_ctl->simPressArm();
        s.folder = m_dir.filePath("data");
        s.exposure_s = 100;
        QVERIFY(m_ctl->measureOnce(s));
        const QJsonObject busy = run("simulator", {"off"});
        QVERIFY2(!busy["ok"].toBool() && !busy["error"].toString().isEmpty(), QJsonDocument(busy).toJson(QJsonDocument::Compact));
        QVERIFY(run("state")["simulator"].toBool());
        m_ctl->stop();
        QVERIFY(run("wait")["ok"].toBool());
        QVERIFY(run("simulator", {"off"})["ok"].toBool());
        QTRY_VERIFY(!run("state")["simulator"].toBool());
    }
    void quitLast() {                                   // the answer comes before the window closes
        QVERIFY(run("quit")["ok"].toBool());
        QTRY_VERIFY(!m_win->isVisible());
    }
};
QTEST_MAIN(GuiTestCommands)
#include "gui_test_commands.moc"
