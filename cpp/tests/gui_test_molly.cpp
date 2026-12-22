// Widget test of the main window with Molly (simulated device at high speed, offscreen): choosing the
// instrument (stored, menus), the missing connection file, the simulator bar, measuring with automatic and with
// fixed settings, the status strip (both lasers, TIP), the Calibration area, the connection file entries of the
// Instrument menu, and switching back to the Cora 5000.
#include "gui/acquiredialogs.h"
#include "gui/calibrationpage.h"
#include "gui/controller.h"
#include "gui/helpwindow.h"
#include "gui/instrumentmenu.h"
#include "gui/mainwindow.h"
#include "gui/spectrumbrowser.h"
#include "gui/measurepage.h"
#include "gui/mollyconnect.h"
#include "gui/mollytest.h"
#include "gui/page.h"
#include "gui/statusstrip.h"
#include "gui/theme.h"

#include "core/molly.h"
#include "core/simulator.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTextDocument>

#include "fit_util.h"

using namespace lr::gui;

class GuiTestMolly : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void cleanupTestCase();
    void cleanup();
    void coraByDefault();
    void missingConnectionFile();
    void simulator();
    void measureAutomatic();
    void measureFixed();
    void laserArmedAndTip();
    void noSwitchDuringRepeats();
    void lostWhileMeasuring();
    void fitsWithoutScrolling();
    void connectionFileEntries();
    void networkHelp();
    void backToCora();
    void coraFitsWithoutScrolling();
    void startsWithMolly();
    void connectDialogFindsNamespace();
    void connectDialogFailure();
    void connectDialogFromMenu();
    void mollyConnectionTest();

private:
    QAction* action(const char* name) const { return m_win->findChild<QAction*>(QLatin1String(name)); }
    QString log() const { return m_win->logView()->toPlainText(); }
    QTemporaryDir m_tmp, m_settingsDir, m_cfg;
    Controller* m_ctl = nullptr;
    MainWindow* m_win = nullptr;
};

void GuiTestMolly::initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
    qputenv("XDG_CONFIG_HOME", m_cfg.path().toUtf8());   // connection file and calibrations
    QCoreApplication::setOrganizationName(QStringLiteral("LibreRamanTest"));
    QCoreApplication::setApplicationName(QStringLiteral("gui_test_molly"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    theme::apply(*qApp, theme::Mode::Light);
    setDialogsEnabled(false);
    m_ctl = new Controller;
    m_ctl->setSimulatorSpeed(50);
    m_ctl->setPollInterval(50);
    m_win = new MainWindow(m_ctl);
    m_win->resize(1440, 900);
    m_win->show();
    m_win->measurePage()->setFolder(m_tmp.filePath(QStringLiteral("data")));
}

static InstrumentMenu* menu(MainWindow* w) {
    return static_cast<InstrumentMenu*>(w->findChild<QComboBox*>(QStringLiteral("instrumentMenu")));
}
static QPushButton* connectButton(MainWindow* w) { return w->findChild<QPushButton*>(QStringLiteral("connectBtn")); }

void GuiTestMolly::cleanupTestCase() {
    m_win->close();
    delete m_win;
    delete m_ctl;
}

void GuiTestMolly::cleanup() {
    if (m_ctl->isBusy()) {
        m_ctl->stop();
        QTRY_VERIFY_WITH_TIMEOUT(!m_ctl->isBusy(), 10000);
    }
}

void GuiTestMolly::coraByDefault() {
    QCOMPARE(m_ctl->kind(), Controller::Kind::Cora);
    QVERIFY(menu(m_win)->filesOnly());                  // nothing chosen, nothing connected
    QVERIFY(!action("mollyConnection")->isVisible());
    QVERIFY(!action("mollyAddress")->isVisible());
    QVERIFY(!action("mollyForgetCertificate")->isVisible());
    QVERIFY(m_win->shutDownAction()->isVisible());
    QVERIFY(action("acquireUntilSnr")->isVisible());
    QVERIFY(!m_win->measurePage()->isMolly());
    QCOMPARE(m_win->statusStrip()->compartmentTile()->title(), QStringLiteral("COMPARTMENT"));
}

void GuiTestMolly::missingConnectionFile() {
    QVERIFY(!QFile::exists(lr::molly::defaultConnectionPath()));
    QSignalSpy failed(m_ctl, &Controller::connectFailed);
    menu(m_win)->choose(QStringLiteral("molly"));
    QCOMPARE(m_ctl->kind(), Controller::Kind::Molly);
    QTest::qWait(300);
    QCOMPARE(failed.size(), 0);                         // chosen, not connected
    QCOMPARE(m_win->statusStrip()->instrumentTile()->mainText(), QStringLiteral("○ NOT CONNECTED"));
    connectButton(m_win)->click();
    QCOMPARE(QSettings().value(QStringLiteral("instrument/kind")).toString(), QStringLiteral("molly"));
    QVERIFY(failed.wait(10000));
    const QString msg = failed.at(0).at(0).toString();
    QVERIFY2(msg.contains(QStringLiteral("Instrument > Molly connection…")), qPrintable(msg));
    QVERIFY(log().contains(QStringLiteral("No instrument: No connection file for Molly")));
    // menus follow the choice
    QCOMPARE(menu(m_win)->key(), QStringLiteral("molly"));
    QVERIFY(action("mollyConnection")->isVisible());
    QVERIFY(action("mollyAddress")->isVisible());
    QVERIFY(!m_win->shutDownAction()->isVisible());
    QVERIFY(!action("acquireUntilSnr")->isVisible());
    QVERIFY(m_win->measurePage()->isMolly());
    QCOMPARE(m_win->statusStrip()->compartmentTile()->title(), QStringLiteral("TIP"));
}

void GuiTestMolly::simulator() {
    QSignalSpy connected(m_ctl, &Controller::connected);
    m_win->connectInstrument(true);
    QVERIFY(connected.wait(10000));
    const auto info = connected.at(0).at(0).value<InstrumentInfo>();
    QCOMPARE(info.model, QStringLiteral("Molly"));
    QVERIFY(info.simulated);
    QVERIFY(m_ctl->connectedToMolly());
    QVERIFY(m_ctl->simControls());
    QTRY_VERIFY(m_win->simulatorBar()->isVisible());
    for (QPushButton* b : m_win->simulatorBar()->findChildren<QPushButton*>())
        QVERIFY2(!b->isVisible(), qPrintable(b->text()));       // no ARM or compartment on Molly
    QCOMPARE(m_win->simulatorSample()->count(), int(lr::molly::SimDevice::sampleNames().size()));
    const QString last = lr::molly::SimDevice::sampleNames().last();
    m_win->simulatorSample()->setCurrentText(last);
    QCOMPARE(m_ctl->simControls()->sample(), last);
    m_win->simulatorSample()->setCurrentIndex(0);
    StatusStrip* st = m_win->statusStrip();
    QTRY_COMPARE(st->channelTile()->mainText(), QStringLiteral("785 + 852 nm"));
    QCOMPARE(st->laserTile()->mainText(), QStringLiteral("○ OFF"));     // armed or not: known after a measurement
    QCOMPARE(st->laserTile()->subText(), QStringLiteral("arm the laser on Molly"));
    QCOMPARE(st->compartmentTile()->mainText(), QStringLiteral("—"));   // no measurement yet
    QTRY_VERIFY(m_win->measurePage()->measureButton()->isEnabled());
}

void GuiTestMolly::measureAutomatic() {
    MeasurePage* m = m_win->measurePage();
    m->sampleEdit()->setText(QStringLiteral("molly test"));
    QVERIFY(m->mollyAutoBox()->isVisible());
    QVERIFY(m->mollyAutoBox()->isChecked());
    for (QWidget* w : std::initializer_list<QWidget*>{m->exposureBox(), m->averagesBox(), m->acquisitionBox()})
        QVERIFY(!w->isEnabled());                       // greyed: the instrument chooses
    m->mollyAutoBox()->setChecked(false);
    for (QWidget* w : std::initializer_list<QWidget*>{m->exposureBox(), m->averagesBox(), m->acquisitionBox()})
        QVERIFY(w->isEnabled());
    QCOMPARE(m->exposureBox()->maximum(), lr::molly::kMaxIntegrationS);
    QCOMPARE(m->averagesBox()->maximum(), lr::molly::kMaxScans);
    m->mollyAutoBox()->setChecked(true);
    QVERIFY(!m->exposureBox()->isEnabled());
    QVERIFY(!m->focusButton()->isVisible());
    QVERIFY(!m->fastestBox()->isVisible());
    const MeasureSettings s = m->measureSettings();
    QCOMPARE(s.exposure_s, 0.0);
    QCOMPARE(s.averages, 0);
    QCOMPARE(s.channel, 0);
    QSignalSpy spectra(m_ctl, &Controller::spectrum);
    QSignalSpy errors(m_ctl, &Controller::error);
    QTest::mouseClick(m->measureButton(), Qt::LeftButton);
    QVERIFY(spectra.wait(15000));
    QTRY_VERIFY(!m_ctl->isBusy());
    QVERIFY(errors.isEmpty());
    const auto sp = spectra.at(0).at(0).value<lr::Spectrum>();
    QCOMPARE(int(sp.shift.size()), 1451);
    QCOMPARE(sp.channel, 785);
    QCOMPARE(sp.metaValue(QStringLiteral("settings")), QStringLiteral("automatic"));
    QVERIFY(QFile::exists(sp.metaValue(QStringLiteral("file"))));
    QVERIFY(log().contains(QStringLiteral("measure \"molly test\": automatic")));
    QTRY_COMPARE(m_win->statusStrip()->compartmentTile()->mainText(), QStringLiteral("vial"));
    // Calibration: one sentence instead of the tabs
    auto* cal = qobject_cast<CalibrationPage*>(m_win->page(QStringLiteral("Calibration")));
    QVERIFY(cal);
    m_win->showArea(int(pageAreas().indexOf(QStringLiteral("Calibration"))));
    auto* note = cal->findChild<QLabel*>(QStringLiteral("mollyCalibration"));
    QVERIFY(note && note->isVisible());
    QVERIFY(note->text().contains(QStringLiteral("calibrates itself")));
    QVERIFY(!cal->findChild<QTabWidget*>()->isVisible());
    m_win->showArea(0);
}

// The laser not armed on the device: the measurement is refused at once with the device's generic fault, shown as
// "Not armed: …" (Cora's wording) and as ○ NOT ARMED until the next spectrum; the tip shown is the one of the last
// spectrum (Molly does not report it otherwise), and the browser lists the spectrum with its tip.
void GuiTestMolly::laserArmedAndTip() {
    MeasurePage* m = m_win->measurePage();
    auto* laser = m_win->simulatorBar()->findChild<QCheckBox*>(QStringLiteral("simMollyArmed"));
    auto* tip = m_win->simulatorBar()->findChild<QComboBox*>(QStringLiteral("simMollyTip"));
    QVERIFY(laser && laser->isVisible() && laser->isChecked());
    QVERIFY(tip && tip->isVisible());
    StatusStrip* st = m_win->statusStrip();
    QTRY_COMPARE(st->laserTile()->mainText(), QStringLiteral("▲ ARMED"));    // a spectrum was measured before
    QCOMPARE(st->laserTile()->subText(), QStringLiteral("at the last spectrum"));
    laser->setChecked(false);
    QSignalSpy errors(m_ctl, &Controller::error);
    QTest::mouseClick(m->measureButton(), Qt::LeftButton);
    QVERIFY(errors.wait(10000));
    QCOMPARE(errors.at(0).at(0).toString(), QStringLiteral("Not armed: arm the laser on Molly, then measure again."));
    QTRY_COMPARE(st->laserTile()->mainText(), QStringLiteral("○ NOT ARMED"));
    QCOMPARE(st->laserTile()->subText(), QStringLiteral("arm the laser on Molly"));
    if (qEnvironmentVariableIsSet("LIBRERAMAN_SHOTS"))           // (screenshot for review)
        m_win->grab().save(QDir(qEnvironmentVariable("LIBRERAMAN_SHOTS")).filePath(QStringLiteral("molly-not-armed.png")));
    QTRY_VERIFY(!m_ctl->isBusy());
    laser->setChecked(true);
    QCOMPARE(st->laserTile()->mainText(), QStringLiteral("○ NOT ARMED"));    // until the next spectrum
    QCOMPARE(st->compartmentTile()->mainText(), QStringLiteral("vial"));
    QCOMPARE(st->compartmentTile()->subText(), QStringLiteral("at the last spectrum"));
    tip->setCurrentText(QStringLiteral("bag"));
    QSignalSpy spectra(m_ctl, &Controller::spectrum);
    QTest::mouseClick(m->measureButton(), Qt::LeftButton);
    QVERIFY(spectra.wait(15000));
    QTRY_COMPARE(st->compartmentTile()->mainText(), QStringLiteral("bag"));
    QTRY_COMPARE(st->laserTile()->mainText(), QStringLiteral("▲ ARMED"));
    SpectrumBrowser* b = m_win->spectrumBrowser();
    QVERIFY(b->count() >= 2);
    QCOMPARE(b->set().at(b->count() - 1).data.metaValue(QStringLiteral("tip")), QStringLiteral("bag"));
    QTRY_VERIFY(!m_ctl->isBusy());
    // a new simulated device (reconnect) takes the bar's settings; armed is unknown again
    laser->setChecked(false);
    QSignalSpy again(m_ctl, &Controller::connected);
    m_win->connectInstrument(true);
    QVERIFY(again.wait(10000));
    auto* mi = dynamic_cast<lr::MollyInstrument*>(m_ctl->instrument());
    QVERIFY(mi);
    auto* dev = dynamic_cast<lr::molly::SimDevice*>(mi->client().transport());
    QVERIFY(dev);
    QCOMPARE(dev->tip(), QStringLiteral("bag"));
    QTRY_COMPARE(st->laserTile()->mainText(), QStringLiteral("○ OFF"));
    QSignalSpy refused(m_ctl, &Controller::error);
    QTRY_VERIFY(m->measureButton()->isEnabled());
    QTest::mouseClick(m->measureButton(), Qt::LeftButton);
    QVERIFY(refused.wait(10000));
    QVERIFY(refused.at(0).at(0).toString().startsWith(QStringLiteral("Not armed: ")));
    QTRY_VERIFY(!m_ctl->isBusy());
    laser->setChecked(true);
    tip->setCurrentText(QStringLiteral("vial"));
}

void GuiTestMolly::measureFixed() {
    MeasurePage* m = m_win->measurePage();
    m->mollyAutoBox()->setChecked(false);
    QVERIFY(m->exposureBox()->isEnabled());
    m->exposureBox()->setValue(0.5);
    m->averagesBox()->setValue(2);
    QCOMPARE(m->minInterval(), std::max(0.5, (2.0 + 11.0 * 1.0 + 0.5) / m_ctl->simulatorSpeed()));   // the simulator runs faster
    QSignalSpy spectra(m_ctl, &Controller::spectrum);
    QTest::mouseClick(m->measureButton(), Qt::LeftButton);
    QVERIFY(spectra.wait(15000));
    QTRY_VERIFY(!m_ctl->isBusy());
    const auto sp = spectra.at(0).at(0).value<lr::Spectrum>();
    QCOMPARE(sp.metaValue(QStringLiteral("settings")), QStringLiteral("fixed"));
    QCOMPARE(sp.metaValue(QStringLiteral("integration_ms")), QStringLiteral("500"));
    QCOMPARE(sp.metaValue(QStringLiteral("scans")), QStringLiteral("2"));
    QCOMPARE(sp.averages, 2);
    m->mollyAutoBox()->setChecked(true);
}

void GuiTestMolly::noSwitchDuringRepeats() {
    MeasurePage* m = m_win->measurePage();
    m->openRepeatDialog();
    RepeatDialog* r = m->repeatDialog();
    QVERIFY(r);
    r->countBox()->setValue(2);
    QSignalSpy spectra(m_ctl, &Controller::spectrum);
    r->start();
    QVERIFY(spectra.wait(15000));
    QTRY_VERIFY(r->waitingForVial());                   // between two measurements: not busy, group open
    QVERIFY(!m_ctl->isBusy());
    QVERIFY2(!r->promptLabel()->text().contains(QStringLiteral("ARM")), qPrintable(r->promptLabel()->text()));
    QVERIFY(!r->promptLabel()->text().contains(QStringLiteral("lid")));
    // the connection file can't change in the middle of a group either
    QVERIFY(!m_win->setMollyAddress(QStringLiteral("10.10.0.9")));
    QVERIFY(log().contains(QStringLiteral("Molly address not changed: Finish the repeated measurements first")));
    menu(m_win)->choose(QStringLiteral("cora"));
    QCOMPARE(m_ctl->kind(), Controller::Kind::Molly);
    QVERIFY(menu(m_win)->simulator());                  // refused: the simulator (of Molly) stays
    QVERIFY(log().contains(QStringLiteral("Finish the repeated measurements first")));
    r->finish();
    QVERIFY(!r->running());
    r->close();
}

void GuiTestMolly::lostWhileMeasuring() {
    // the answer of a measurement is lost and the cancel fails: CONNECTION LOST, and LASER ON stays until a
    // cancel goes through
    m_ctl->setSimulatorSpeed(5);                        // ~2 s per measurement
    QSignalSpy connected(m_ctl, &Controller::connected);
    m_win->connectInstrument(true);
    QVERIFY(connected.wait(10000));
    auto* molly = dynamic_cast<lr::MollyInstrument*>(m_ctl->instrument());
    QVERIFY(molly);
    molly->setKeepaliveInterval(0);
    auto* dev = static_cast<lr::molly::SimDevice*>(molly->client().transport());
    dev->dropNext();
    StatusStrip* st = m_win->statusStrip();
    QTest::mouseClick(m_win->measurePage()->measureButton(), Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(st->laserTile()->mainText(), QStringLiteral("✹ LASER ON"), 3000);
    dev->setUnreachable(true);                          // the answer and then the cancel fail
    QTRY_VERIFY_WITH_TIMEOUT(!m_ctl->isBusy(), 10000);
    QVERIFY(molly->stateUnknown());
    QTRY_COMPARE_WITH_TIMEOUT(m_ctl->connection(), Controller::Connection::Lost, 3000);
    QTest::qWait(200);
    QCOMPARE(st->instrumentTile()->mainText(), QStringLiteral("✖ CONNECTION LOST"));
    QCOMPARE(st->laserTile()->mainText(), QStringLiteral("✹ LASER ON"));
    QVERIFY(m_win->windowTitle().contains(QStringLiteral("LASER"), Qt::CaseInsensitive));
    // the network is back: the keepalive's cancel goes through, the alarm ends (the connection stays lost)
    dev->setUnreachable(false);
    QTRY_VERIFY_WITH_TIMEOUT(!molly->stateUnknown(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(st->laserTile()->mainText(), QStringLiteral("—"), 3000);
    QCOMPARE(m_ctl->connection(), Controller::Connection::Lost);
    // a plain StatusView: the strip keeps the alarm only for Molly
    StatusView v;
    v.connection = QStringLiteral("lost");
    v.laserOn = true;
    v.molly = false;
    st->update(v);
    QCOMPARE(st->laserTile()->mainText(), QStringLiteral("—"));
    m_ctl->setSimulatorSpeed(50);
    m_win->connectInstrument(true);
    QVERIFY(connected.wait(10000));
}

// Every page fits 1536×864 at 125 % (1229×691 logical) and a large screen, with and without the simulator bar,
// without scrolling or clipped controls (for one instrument).
static void checkFit(MainWindow* win, const char* kind) {
    const QSize old = win->size();
    QWidget* bar = win->simulatorBar();
    QVERIFY(bar->isVisible());                      // (connected to the simulator)
    QStringList problems;
    for (const QSize sz : {QSize(1229, 691), QSize(1920, 1050)})
        for (const bool withBar : {true, false}) {
            bar->setMaximumHeight(withBar ? QWIDGETSIZE_MAX : 0);   // (the status poll keeps it shown)
            for (const QString& p : fit::check(win, sz))
                problems << QStringLiteral("%1 %2x%3%4: %5")
                                .arg(QLatin1String(kind))
                                .arg(sz.width())
                                .arg(sz.height())
                                .arg(withBar ? QStringLiteral(" +sim") : QString(), p);
        }
    bar->setMaximumHeight(QWIDGETSIZE_MAX);
    QVERIFY(bar->isVisible());
    win->resize(old);
    QApplication::processEvents();
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
}

void GuiTestMolly::fitsWithoutScrolling() { checkFit(m_win, "Molly"); }

void GuiTestMolly::coraFitsWithoutScrolling() { checkFit(m_win, "Cora"); }

void GuiTestMolly::connectionFileEntries() {
    const QString dst = lr::molly::defaultConnectionPath();
    // an incomplete file is refused
    const QString bad = m_tmp.filePath(QStringLiteral("bad.conf"));
    {
        QFile f(bad);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("[molly]\nhost=10.10.0.1\n");
    }
    QVERIFY(!m_win->importMollyConnection(bad));
    QVERIFY(!QFile::exists(dst));
    const QString good = m_tmp.filePath(QStringLiteral("molly.conf"));
    {
        QFile f(good);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("[molly]\nnamespace=urn:example:molly\nuser=lab\npassword=secret\n");
    }
    QVERIFY(m_win->importMollyConnection(good));
    QVERIFY(QFile::exists(dst));
    lr::molly::updateConnectionFile(dst, [](lr::molly::Connection& c) { c.certSha256 = "ee55"; });   // paired
    QVERIFY(m_win->importMollyConnection(good));        // the owner's file again: the certificate stays
    QCOMPARE(lr::molly::readConnectionFile(dst).certSha256, QByteArray("ee55"));
    m_win->forgetMollyCertificate();
#if !defined(Q_OS_WIN)   // (Windows: owner-only access list, no POSIX group/other bits)
    const auto perm = QFile::permissions(dst);
    QVERIFY(!(perm & (QFileDevice::ReadGroup | QFileDevice::ReadOther)));
#endif
    QCOMPARE(lr::molly::readConnectionFile(dst).user, QStringLiteral("lab"));
    QVERIFY(m_ctl->simulated());                       // the simulator stays connected
    // address
    QVERIFY(m_win->setMollyAddress(QStringLiteral("192.168.1.50")));
    QCOMPARE(lr::molly::readConnectionFile(dst).host, QStringLiteral("192.168.1.50"));
    for (const char* h : {" ", "10.10.0.1\nport=1", "a\tb", "https://10.10.0.1", "10.10.0.1:8443", "10.10.0.1/x"}) {
        QVERIFY2(!m_win->setMollyAddress(QString::fromLatin1(h)), h);
        QCOMPARE(lr::molly::readConnectionFile(dst).host, QStringLiteral("192.168.1.50"));
    }
    QVERIFY(m_win->setMollyAddress(QStringLiteral(" molly.lab ")));   // (blanks around are dropped)
    QCOMPARE(lr::molly::readConnectionFile(dst).host, QStringLiteral("molly.lab"));
    QVERIFY(m_win->setMollyAddress(QStringLiteral("192.168.1.50")));
    // a password with , \ @ survives the entries' read-modify-write
    lr::molly::updateConnectionFile(dst, [](lr::molly::Connection& c) { c.password = QStringLiteral("a,b\\c@d"); });
    QVERIFY(m_win->setMollyAddress(QStringLiteral("192.168.1.51")));
    QCOMPARE(lr::molly::readConnectionFile(dst).password, QStringLiteral("a,b\\c@d"));
    QVERIFY(m_win->setMollyAddress(QStringLiteral("192.168.1.50")));
    // not while measuring: the entries are disabled and refuse
    {
        QSignalSpy spectra(m_ctl, &Controller::spectrum);
        QTest::mouseClick(m_win->measurePage()->measureButton(), Qt::LeftButton);
        QVERIFY(m_ctl->isBusy());
        QMenu* menu = action("mollyAddress")->associatedObjects().isEmpty()
                          ? nullptr
                          : qobject_cast<QMenu*>(action("mollyAddress")->associatedObjects().first());
        QVERIFY(menu);
        emit menu->aboutToShow();
        QVERIFY(!action("mollyAddress")->isEnabled());
        QVERIFY(!action("mollyConnection")->isEnabled());
        QVERIFY(!m_win->setMollyAddress(QStringLiteral("10.10.0.9")));
        QCOMPARE(lr::molly::readConnectionFile(dst).host, QStringLiteral("192.168.1.50"));
        QVERIFY(spectra.wait(15000));
        QTRY_VERIFY(!m_ctl->isBusy());
        emit menu->aboutToShow();
        QVERIFY(action("mollyAddress")->isEnabled());
        QVERIFY(action("mollyConnection")->isEnabled());
    }
    // certificate
    lr::molly::Connection c = lr::molly::readConnectionFile(dst);
    c.certSha256 = "ab12";
    lr::molly::writeConnectionFile(c, dst);
    QCOMPARE(lr::molly::readConnectionFile(dst).certSha256, QByteArray("ab12"));
    m_win->forgetMollyCertificate();
    QVERIFY(lr::molly::readConnectionFile(dst).certSha256.isEmpty());
    QVERIFY(log().contains(QStringLiteral("Molly's certificate forgotten")));
}

void GuiTestMolly::networkHelp() {
    action("networkHelp")->trigger();
    HelpWindow* h = m_win->helpWindow();
    QVERIFY(h && h->isVisible());
    QCOMPARE(h->browser()->source(), HelpWindow::docUrl(HelpWindow::Doc::Manual));
    QVERIFY(h->browser()->verticalScrollBar()->value() > 0);       // at the section, not the top
    QVERIFY(h->browser()->textCursor().block().text().contains(QStringLiteral("Network set-up")));
    const QString md = h->browser()->document()->toPlainText();
    for (const char* t : {"10.10.0.2", "255.255.255.0", "Windows 10 and 11", "macOS", "nmcli", "Molly address"})
        QVERIFY2(md.contains(QLatin1String(t)), t);
    h->close();
}

void GuiTestMolly::backToCora() {
    QSignalSpy connected(m_ctl, &Controller::connected);
    auto* kind = m_win->findChild<QComboBox*>(QStringLiteral("simKind"));   // the simulator plays the Cora
    kind->setCurrentIndex(kind->findData(QStringLiteral("cora")));
    emit kind->activated(kind->currentIndex());
    QVERIFY(connected.wait(10000));
    QCOMPARE(connected.at(0).at(0).value<InstrumentInfo>().model, QStringLiteral("Cora 5000"));
    QVERIFY(!m_ctl->connectedToMolly());
    QVERIFY(m_ctl->simulated());
    QCOMPARE(QSettings().value(QStringLiteral("instrument/kind")).toString(), QStringLiteral("cora"));
    QVERIFY(!m_win->measurePage()->isMolly());
    QVERIFY(m_win->measurePage()->focusButton()->isVisible());
    QVERIFY(!action("mollyConnection")->isVisible());
    QVERIFY(m_win->shutDownAction()->isVisible());
    QTRY_COMPARE(m_win->statusStrip()->channelTile()->mainText(), QStringLiteral("532 nm"));
    QCOMPARE(m_win->statusStrip()->compartmentTile()->title(), QStringLiteral("COMPARTMENT"));
    QVERIFY(m_win->simulatorSample()->findText(QStringLiteral("ethanol")) >= 0);
}

void GuiTestMolly::startsWithMolly() {
    // Molly chosen last time: a new window shows Molly's tiles and settings from the start
    QSettings().setValue(QStringLiteral("instrument/kind"), QStringLiteral("molly"));
    QSettings().setValue(QStringLiteral("gui/instrument_menu"), QStringLiteral("molly"));
    Controller ctl;
    QCOMPARE(ctl.kind(), Controller::Kind::Molly);
    MainWindow win(&ctl);
    QCOMPARE(win.statusStrip()->compartmentTile()->title(), QStringLiteral("TIP"));
    QVERIFY(win.measurePage()->isMolly());
    QCOMPARE(menu(&win)->key(), QStringLiteral("molly"));   // selected again, not connected
    QVERIFY(!ctl.instrument());
    QSignalSpy connected(&ctl, &Controller::connected);
    win.connectInstrument(true);
    QVERIFY(connected.wait(10000));
    QVERIFY(ctl.connectedToMolly());
    // Calibration: qualification while connected, gone when the connection ends
    auto* cal = qobject_cast<CalibrationPage*>(win.page(QStringLiteral("Calibration")));
    QVERIFY(cal);
    cal->activated();
    auto* note = cal->findChild<QLabel*>(QStringLiteral("mollyCalibration"));
    QVERIFY(note->text().contains(QStringLiteral("Qualification: OQ passed 2026-")));
    QCOMPARE(note->textFormat(), Qt::PlainText);
    ctl.disconnectInstrument();
    QTRY_VERIFY(!note->text().contains(QStringLiteral("Qualification")));
    win.close();
}

// ---- first connection without a connection file (MollyConnectDialog)

namespace {

const QByteArray kSha(64, 'a');

// A dialog whose transport is a simulated device (strict namespace; WSDL as given); the certificate "seen" is kSha.
void simulated(MollyConnectDialog& d, lr::molly::SimDevice::Wsdl wsdl, bool strict = true,
               QStringList* calls = nullptr) {
    d.setTransportFactory([wsdl, strict, calls](const lr::molly::Connection&, std::function<void(const QByteArray&)> onNew) {
        onNew(kSha);
        struct Recording : lr::molly::SimDevice {
            using SimDevice::SimDevice;
            QStringList* out = nullptr;
            ~Recording() override {
                if (out) *out = calls();
            }
        };
        auto dev = std::make_unique<Recording>(QStringLiteral("urn:example:molly"), 50.0);
        dev->out = calls;
        dev->setWsdl(wsdl);
        dev->setStrictNamespace(strict);
        return dev;
    });
}

// The dialog fits 1229x691 (1536x864 at 125 %) without clipping.
void checkDialogFits(QDialog& d) {
    d.show();
    QVERIFY(QTest::qWaitForWindowExposed(&d));
    QVERIFY2(d.width() <= 1229 && d.height() <= 691, qPrintable(QStringLiteral("%1x%2").arg(d.width()).arg(d.height())));
    const QStringList bad = fit::clipped(&d);
    QVERIFY2(bad.isEmpty(), qPrintable(bad.join(QStringLiteral("; "))));
}

}  // namespace

void GuiTestMolly::connectDialogFindsNamespace() {
    const QString path = m_tmp.filePath(QStringLiteral("first/molly.conf"));
    MollyConnectDialog d(nullptr, path);
    QCOMPARE(d.windowTitle(), QStringLiteral("Connect to Molly"));
    QCOMPARE(d.address()->text(), QStringLiteral("10.10.0.1"));
    QCOMPARE(d.password()->echoMode(), QLineEdit::Password);
    checkDialogFits(d);
    QStringList calls;
    simulated(d, lr::molly::SimDevice::Wsdl::Serve, true, &calls);
    QSignalSpy stored(&d, &MollyConnectDialog::stored);
    d.user()->setText(QStringLiteral("Operator"));
    QTest::mouseClick(d.connectButton(), Qt::LeftButton);         // no password: still tried (the device decides)
    QTRY_VERIFY_WITH_TIMEOUT(!d.running(), 10000);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(d.result(), int(QDialog::Accepted));
    QCOMPARE(calls, (QStringList{"Info/GetDeviceStatus", "GET /soap/Info?wsdl", "Info/GetDeviceStatus"}));
    const lr::molly::Connection c = lr::molly::readConnectionFile(path);
    QCOMPARE(c.ns, QStringLiteral("urn:example:molly"));
    QCOMPARE(c.user, QStringLiteral("Operator"));
    QCOMPARE(c.host, QStringLiteral("10.10.0.1"));
    QCOMPARE(c.certSha256, kSha);                                  // pinned on that first connection
#if !defined(Q_OS_WIN)
    QVERIFY(!(QFile::permissions(path) & (QFileDevice::ReadGroup | QFileDevice::ReadOther)));
#endif

    // a device that ignores the namespace: the placeholder is stored; the dialog shows the earlier user name
    MollyConnectDialog e(nullptr, path);
    QCOMPARE(e.user()->text(), QStringLiteral("Operator"));
    simulated(e, lr::molly::SimDevice::Wsdl::NotFound, false, &calls);
    e.address()->setText(QStringLiteral(" 192.168.1.50 "));
    e.password()->setText(QStringLiteral("se,cr@t"));
    e.show();
    QTest::mouseClick(e.connectButton(), Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(!e.running(), 10000);
    QCOMPARE(calls, QStringList{QStringLiteral("Info/GetDeviceStatus")});
    const lr::molly::Connection p = lr::molly::readConnectionFile(path);
    QCOMPARE(p.ns, lr::molly::kPlaceholderNs);
    QCOMPARE(p.host, QStringLiteral("192.168.1.50"));
    QCOMPARE(p.password, QStringLiteral("se,cr@t"));
    QVERIFY(!e.isVisible());
}

void GuiTestMolly::connectDialogFailure() {
    const QString path = m_tmp.filePath(QStringLiteral("strict/molly.conf"));
    MollyConnectDialog d(nullptr, path);
    simulated(d, lr::molly::SimDevice::Wsdl::NotFound);
    d.show();
    // checked before anything is sent
    d.address()->setText(QStringLiteral("https://10.10.0.1"));
    d.user()->setText(QStringLiteral("Operator"));
    QTest::mouseClick(d.connectButton(), Qt::LeftButton);
    QVERIFY(!d.running());
    QVERIFY(d.message()->text().contains(QStringLiteral("is not an address")));
    d.address()->setText(QStringLiteral("10.10.0.1"));
    d.password()->setText(QStringLiteral(" pw"));
    QTest::mouseClick(d.connectButton(), Qt::LeftButton);
    QVERIFY(!d.running());
    QVERIFY(d.message()->text().contains(QStringLiteral("blank")));
    // a strict device without a WSDL: one plain sentence, the dialog stays open, nothing stored
    d.password()->setText(QStringLiteral("pw"));
    QTest::mouseClick(d.connectButton(), Qt::LeftButton);
    QVERIFY(d.running());
    QVERIFY(!d.connectButton()->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(!d.running(), 10000);
    QCOMPARE(d.message()->text(), QStringLiteral("Molly did not reveal its service namespace. Load a connection file "
                                                 "instead (see the manual)."));
    QVERIFY(d.isVisible());
    QVERIFY(d.connectButton()->isEnabled());
    QVERIFY(!QFile::exists(path));
    checkDialogFits(d);
    // the alternative
    QTest::mouseClick(d.loadButton(), Qt::LeftButton);
    QCOMPARE(d.result(), MollyConnectDialog::kLoadFile);
    QVERIFY(!d.isVisible());
}

void GuiTestMolly::connectDialogFromMenu() {
    QCOMPARE(action("mollyConnection")->text(), QStringLiteral("Molly connection…"));
    MollyConnectDialog* d = m_win->openMollyConnect();
    QVERIFY(d && d->isVisible());
    QCOMPARE(m_win->openMollyConnect(), d);                       // one at a time
    QVERIFY(!d->address()->text().isEmpty());
    QPointer<MollyConnectDialog> gone(d);
    d->reject();
    QTRY_VERIFY(gone.isNull());                                   // deleted on close
}

// Help > Molly connection test (temporary: removed in 0.5.2 with gui/mollytest.*)
void GuiTestMolly::mollyConnectionTest() {
    QAction* entry = action("mollyConnectionTest");
    QVERIFY(entry);
    entry->trigger();
    auto* opened = m_win->findChild<MollyTestDialog*>();
    QVERIFY(opened && opened->isVisible());
    opened->reject();

    MollyTestDialog d;
    d.setTransportFactory([](const lr::molly::Connection&) {
        auto dev = std::make_unique<lr::molly::SimDevice>(QStringLiteral("urn:example:molly"), 50.0);
        dev->setWsdl(lr::molly::SimDevice::Wsdl::Serve);
        return dev;
    });
    checkDialogFits(d);
    QVERIFY(!d.saveButton()->isEnabled());
    QCOMPARE(d.password()->echoMode(), QLineEdit::Password);
    d.address()->setText(QStringLiteral("10.10.0.1"));
    d.user()->setText(QStringLiteral("Operator"));
    d.password()->setText(QStringLiteral("pa55word"));
    QTest::mouseClick(d.runButton(), Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(!d.running(), 10000);
    const QString text = d.output()->toPlainText();
    QVERIFY2(text.contains(QStringLiteral("WSDL: namespace urn:example:molly")), qPrintable(text));
    QVERIFY(text.contains(QStringLiteral("==== 1. GET /soap/Info?wsdl")));
    QVERIFY(!text.contains(QStringLiteral("pa55word")));
    QVERIFY(d.output()->isReadOnly());
    QVERIFY(d.saveButton()->isEnabled());
    const QString file = m_tmp.filePath(QStringLiteral("report.txt"));
    QVERIFY(d.saveReport(file));
    QFile f(file);
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QByteArray saved = f.readAll();
    QCOMPARE(QString::fromUtf8(saved), text);
    QVERIFY(!saved.contains("pa55word"));
    QVERIFY(!saved.contains("Authorization"));
    checkDialogFits(d);                                            // with the report the window keeps its size
}

QTEST_MAIN(GuiTestMolly)
#include "gui_test_molly.moc"
