// Widget test of the main window with the simulator at high speed (offscreen): window and pages, connect,
// ARM, measure once (spectrum shown and saved), a series of 3 spectra, pause/resume, Stop (laser off at
// once), closing without dialogs.
#include "gui/acquiredialogs.h"
#include "gui/calibrationpage.h"
#include "gui/controller.h"
#include "core/fileio.h"
#include "gui/datapage.h"
#include "gui/datapagehost.h"
#include "gui/instrumentmenu.h"
#include "gui/mainwindow.h"
#include "gui/measurepage.h"
#include "gui/page.h"
#include "gui/plotwidget.h"
#include "gui/spectrumbrowser.h"
#include "gui/statusstrip.h"
#include "gui/theme.h"

#include "core/simulator.h"

#include <QApplication>
#include <functional>
#include <QDialog>
#include <QMenuBar>
#include <QTableWidget>
#include <QTabWidget>
#include <QComboBox>
#include <QLabel>
#include <QAbstractSpinBox>
#include <QAbstractButton>
#include <QSlider>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QLineEdit>
#include <QMenu>
#include <QScrollArea>
#include <QScrollBar>
#include <QLabel>
#include <QAction>
#include <QToolButton>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTest>

#include <cmath>
#include <random>

#include "fit_util.h"

using namespace lr::gui;

namespace {

// Stands in for a page of another developer: records the spectra passed by the window (add_to_data hook).
class RecordingPage : public Page {
public:
    explicit RecordingPage(const PageContext& c) : ctx(c) {}
    void addSpectrum(const lr::Spectrum& sp) override { names << spectrumDisplayName(sp); }
    void activated() override { ++activations; }
    bool addToLibrary(const lr::Spectrum& sp) override {
        libraryAdds << spectrumDisplayName(sp);
        return true;
    }
    bool matchSpectrum(const lr::Spectrum& sp) override {
        matches << spectrumDisplayName(sp);
        return true;
    }
    QStringList matches;
    PageContext ctx;
    QStringList names;
    QStringList libraryAdds;
    int activations = 0;
};

RecordingPage* g_recorder = nullptr;

}  // namespace

class GuiTestMainWindow : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void cleanupTestCase();
    void cleanup();
    void windowAndPages();
    void connectSimulator();
    void measureOnce();
    void busyRefusesSecondJob();
    void instrumentMenu();
    void simulatorNotKept();
    void lidAccessoryKept();
    void failedSimulatorKeepsKind();
    void damageNote();
    void acquireUntilSnr();
    void repeatedMeasurements();
    void series();
    void pauseAndResume();
    void stopSwitchesLaserOff();
    void addToLibraryAndClear();
    void dataMatchGoesToLibrary();
    void carbonMenu();
    void peaksOnlyInUsefulRange();
    void settingsFitWithoutScrolling();
    void simulatorReactionsListed();
    void measureCurveToggles();
    void closePolicySetting();
    void shutDownInstrument();
    void closeWhileSeriesRunning();

private:
    QTemporaryDir m_tmp;
    QTemporaryDir m_settingsDir;
    Controller* m_ctl = nullptr;
    MainWindow* m_win = nullptr;
    QString log() const { return m_win->logView()->toPlainText(); }
};

void GuiTestMainWindow::initTestCase() {
    QVERIFY(m_tmp.isValid());
    QCoreApplication::setOrganizationName(QStringLiteral("LibreRamanTest"));
    QCoreApplication::setApplicationName(QStringLiteral("gui_test_mainwindow"));
    QSettings::setDefaultFormat(QSettings::IniFormat);              // keep the user's settings untouched
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    theme::apply(*qApp, theme::Mode::Light);
    setDialogsEnabled(false);
    registerPage(QStringLiteral("Library"), [](const PageContext& c) -> Page* {
        g_recorder = new RecordingPage(c);
        return g_recorder;
    });
    m_ctl = new Controller;
    m_ctl->setSimulatorSpeed(50);
    m_ctl->setPollInterval(50);
    m_win = new MainWindow(m_ctl);
    m_win->resize(1440, 900);
    m_win->show();
}

void GuiTestMainWindow::cleanupTestCase() {
    delete m_win;
    delete m_ctl;
}

void GuiTestMainWindow::cleanup() {             // a failed test must not leave a job running
    if (m_ctl->isBusy()) {
        m_ctl->stop();
        QTRY_VERIFY_WITH_TIMEOUT(!m_ctl->isBusy(), 10000);
    }
}

void GuiTestMainWindow::windowAndPages() {
    QVERIFY(m_win->measurePage());
    QCOMPARE(m_win->page(QStringLiteral("Measure")), static_cast<Page*>(m_win->measurePage()));
    QVERIFY(dynamic_cast<DataPageHost*>(m_win->page(QStringLiteral("Data"))));      // the real Data area
    QVERIFY(qobject_cast<CalibrationPage*>(m_win->page(QStringLiteral("Calibration"))));   // the real area
    QVERIFY(g_recorder);
    QCOMPARE(m_win->page(QStringLiteral("Library")), static_cast<Page*>(g_recorder));
    QCOMPARE(g_recorder->ctx.controller, m_ctl);
    QCOMPARE(g_recorder->controller(), m_ctl);
    QVERIFY(g_recorder->ctx.processing);
    QCOMPARE(g_recorder->ctx.processing().baseline, QStringLiteral("arpls"));   // Measure page default
    m_win->showArea(2);
    QCOMPARE(m_win->currentArea(), 2);
    QCOMPARE(g_recorder->activations, 1);
    m_win->showArea(0);
    QVERIFY(m_win->windowTitle().startsWith(QStringLiteral("LibreRaman")));
    QVERIFY(!m_win->measurePage()->measureButton()->isEnabled());   // nothing connected yet
    QVERIFY(m_win->measurePage()->folder().contains(QStringLiteral("LibreRaman")));
    // linked exposure / scans / acquisition time
    MeasurePage* m = m_win->measurePage();
    m->exposureBox()->setValue(2.0);
    m->averagesBox()->setValue(4);
    QCOMPARE(m->acquisitionBox()->value(), 8.0);
    m->acquisitionBox()->setValue(20.0);
    QCOMPARE(m->averagesBox()->value(), 10);
}

void GuiTestMainWindow::connectSimulator() {
    QSignalSpy connected(m_ctl, &Controller::connected);
    QSignalSpy progress(m_ctl, &Controller::initProgress);
    auto* menu = static_cast<InstrumentMenu*>(m_win->findChild<QComboBox*>(QStringLiteral("instrumentMenu")));
    auto* connectBtn = m_win->findChild<QPushButton*>(QStringLiteral("connectBtn"));
    QCOMPARE(menu->key(), QStringLiteral("cora"));       // the start: nothing looked for
    QCOMPARE(menu->count(), 3);                          // the instruments, then the simulator
    QCOMPARE(menu->itemText(2), QStringLiteral("Simulator"));
    QCOMPARE(m_win->statusStrip()->instrumentTile()->mainText(), QStringLiteral("○ NOT CONNECTED"));
    menu->choose(QStringLiteral("cora"));                // chosen, not connected
    QVERIFY(connectBtn->isVisible());
    QVERIFY(!m_ctl->isBusy() && !m_ctl->instrument());
    QCOMPARE(m_win->statusStrip()->instrumentTile()->mainText(), QStringLiteral("○ NOT CONNECTED"));
    menu->choose(InstrumentMenu::simulatorKey());        // ready by itself
    QVERIFY(menu->simulator());
    QCOMPARE(menu->currentText(), QStringLiteral("Simulator"));
    QVERIFY(!connectBtn->isVisible());
    QVERIFY(connected.wait(10000));
    const auto info = connected.at(0).at(0).value<InstrumentInfo>();
    QVERIFY(info.simulated);
    QCOMPARE(info.serial, QStringLiteral("SIMULATOR"));
    QCOMPARE(info.calibration, QStringLiteral("factory"));
    QVERIFY(!progress.isEmpty());
    QCOMPARE(progress.last().at(0).toDouble(), 1.0);
    QCOMPARE(m_ctl->connection(), Controller::Connection::Connected);
    QVERIFY(m_ctl->simControls());
    QVERIFY(!m_ctl->watchdogRunning());                              // no watchdog for the simulator
    QTRY_VERIFY(m_win->simulatorBar()->isVisible());
    QTRY_COMPARE(m_win->statusStrip()->instrumentTile()->mainText(), QStringLiteral("● SIMULATOR"));
    QCOMPARE(m_win->statusStrip()->channelTile()->mainText(), QStringLiteral("532 nm"));
    QTRY_VERIFY(m_win->measurePage()->measureButton()->isEnabled());
    QVERIFY(log().contains(QStringLiteral("Instrument ready: Cora 5000 S/N SIMULATOR")));
    // the simulator bar's sample is applied to the simulator
    m_win->simulatorSample()->setCurrentText(QStringLiteral("carbon tetrachloride"));
    QCOMPARE(m_ctl->simControls()->sample(), QStringLiteral("carbon tetrachloride"));
}

void GuiTestMainWindow::measureOnce() {
    MeasurePage* m = m_win->measurePage();
    m->setFolder(m_tmp.filePath(QStringLiteral("day")));
    m->sampleEdit()->setText(QStringLiteral("CCl4 test"));
    m->exposureBox()->setValue(0.1);
    m->averagesBox()->setValue(1);

    // not armed: refused with a user-readable message, no spectrum
    QSignalSpy errors(m_ctl, &Controller::error);
    QSignalSpy spectra(m_ctl, &Controller::spectrum);
    QSignalSpy busy(m_ctl, &Controller::busyChanged);
    QTest::mouseClick(m->measureButton(), Qt::LeftButton);
    QTRY_COMPARE(errors.size(), 1);
    QVERIFY(errors.at(0).at(0).toString().contains(QStringLiteral("Not armed")));
    QTRY_VERIFY(!m_ctl->isBusy());
    QVERIFY(spectra.isEmpty());
    QVERIFY(log().contains(QStringLiteral("ERROR: Not armed")));

    m_ctl->simControls()->pressArm();
    QTRY_COMPARE(m_win->statusStrip()->laserTile()->mainText(), QStringLiteral("▲ ARMED"));
    QTest::mouseClick(m->measureButton(), Qt::LeftButton);
    QVERIFY(m_ctl->isBusy());
    QVERIFY(!m->measureButton()->isEnabled());
    QVERIFY(spectra.wait(10000));
    QTRY_VERIFY(!m_ctl->isBusy());
    QCOMPARE(errors.size(), 1);
    QVERIFY(m->measureButton()->isEnabled());
    const auto sp = spectra.at(0).at(0).value<lr::Spectrum>();
    const QString file = sp.metaValue(QStringLiteral("file"));
    QVERIFY(QFileInfo::exists(file));
    QCOMPARE(QFileInfo(file).absolutePath(), QDir(m_tmp.filePath(QStringLiteral("day"))).absolutePath());
    QVERIFY(QFileInfo(file).fileName().startsWith(QStringLiteral("CCl4_test_")));
    QVERIFY(QFileInfo(file).fileName().endsWith(QStringLiteral(".csv")));
    QCOMPARE(sp.metaValue(QStringLiteral("sample")), QStringLiteral("CCl4 test"));
    QVERIFY(log().contains(QStringLiteral("Saved ")));
    {   // #7: the name is remembered for the next start of the program
        QCOMPARE(QSettings().value(QStringLiteral("measure/sample")).toString(), QStringLiteral("CCl4 test"));
        MeasurePage fresh(nullptr);
        QCOMPARE(fresh.sampleEdit()->text(), QStringLiteral("CCl4 test"));
    }
    // shown: spectrum, peaks (CCl4: 459 cm-1 is the tallest band, followed by the trend)
    QCOMPARE(int(m->history().size()), 1);
    QVERIFY(!m->lastPeaks().empty());
    QTRY_VERIFY(std::abs(m->bandBox()->value() - 459) <= 3);
    QCOMPARE(int(m->trend().size()), 1);
    // ... and passed to the other pages (Data page hook)
    QCOMPARE(g_recorder->names.size(), 1);
    QVERIFY(g_recorder->names.at(0).startsWith(QStringLiteral("CCl4 test ")));
    // a second spectrum in the same second must not overwrite the first file
    QCOMPARE(Controller::savePath(QFileInfo(file).absolutePath(), QStringLiteral("CCl4 test"), sp.t),
             QFileInfo(file).absolutePath() + QStringLiteral("/") + QFileInfo(file).completeBaseName() +
                 QStringLiteral("_2.csv"));
}

void GuiTestMainWindow::busyRefusesSecondJob() {
    MeasurePage* m = m_win->measurePage();
    QSignalSpy errors(m_ctl, &Controller::error);
    QSignalSpy spectra(m_ctl, &Controller::spectrum);
    QVERIFY(m_ctl->measureOnce(m->measureSettings()));
    QVERIFY(!m_ctl->measureOnce(m->measureSettings()));
    QCOMPARE(errors.size(), 1);
    QVERIFY(errors.at(0).at(0).toString().startsWith(QStringLiteral("Busy")));
    QTRY_VERIFY_WITH_TIMEOUT(spectra.size() >= 1, 30000);   // under load (parallel ctest) it can take longer
    QTRY_VERIFY(!m_ctl->isBusy());
    QCOMPARE(spectra.size(), 1);
}

QAction* menuAction(QMainWindow* w, const QString& name) {
    for (QAction* a : w->menuBar()->findChildren<QAction*>())
        if (a->objectName() == name) return a;
    return nullptr;
}

// #9: the damage check runs on every multi-scan spectrum; the note appears only when it fires.
void GuiTestMainWindow::instrumentMenu() {       // locked while measuring; leaving the simulator ends the connection
    auto* menu = static_cast<InstrumentMenu*>(m_win->findChild<QComboBox*>(QStringLiteral("instrumentMenu")));
    QSignalSpy spectra(m_ctl, &Controller::spectrum);
    QTest::mouseClick(m_win->measurePage()->measureButton(), Qt::LeftButton);
    QVERIFY(m_ctl->isBusy());
    QVERIFY(!menu->isEnabled());
    menu->choose(QStringLiteral("cora"));                // refused while it measures
    QVERIFY(menu->simulator());
    QCOMPARE(menu->currentText(), QStringLiteral("Simulator"));
    QVERIFY(m_ctl->instrument());
    QVERIFY(!m_win->changeRefusal().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!m_ctl->isBusy(), 15000);
    QTRY_VERIFY(menu->isEnabled());
    QTRY_VERIFY(!m_win->statusStrip()->status().laserOn);
    menu->choose(menu->kept());                          // back to the instrument chosen last
    QVERIFY(!menu->simulator());
    QCOMPARE(menu->key(), QStringLiteral("cora"));
    QVERIFY(!m_ctl->instrument());
    QVERIFY(!m_win->measurePage()->measureButton()->isEnabled());
    QCOMPARE(m_win->statusStrip()->instrumentTile()->mainText(), QStringLiteral("○ NOT CONNECTED"));
    QSignalSpy connected(m_ctl, &Controller::connected);
    menu->choose(InstrumentMenu::simulatorKey());
    QVERIFY(connected.wait(10000));
    m_ctl->simPressArm();                                // (a new simulated instrument: not armed)
    m_ctl->simCloseCompartment();
}

// The simulator is chosen by hand only: never kept, never restored at the next start; an instrument found goes before
// the one kept, and the kept one comes back when it is gone.
void GuiTestMainWindow::simulatorNotKept() {
    auto* menu = static_cast<InstrumentMenu*>(m_win->findChild<QComboBox*>(QStringLiteral("instrumentMenu")));
    QVERIFY(menu->simulator());
    QVERIFY(QSettings().value(QStringLiteral("gui/instrument_menu")).toString() != QLatin1String("simulator"));
    const QVariant before = QSettings().value(QStringLiteral("gui/instrument_menu"));
    const QVariant kindBefore = QSettings().value(QStringLiteral("instrument/kind"));
    RecordingPage* const recorder = g_recorder;       // (the second window makes its own page)
    const QString slug = MeasurePage::currentUserSlug();
    struct Restore {                                  // also when a check below fails
        std::function<void()> f;
        ~Restore() { f(); }
    } restore{[&] {
        g_recorder = recorder;
        MeasurePage::setUserSlug(slug);
        if (before.isValid()) QSettings().setValue(QStringLiteral("gui/instrument_menu"), before);
        else QSettings().remove(QStringLiteral("gui/instrument_menu"));
        if (kindBefore.isValid()) QSettings().setValue(QStringLiteral("instrument/kind"), kindBefore);
        else QSettings().remove(QStringLiteral("instrument/kind"));
    }};
    for (const char* kept : {"simulator", "molly"}) {   // the simulator kept by mistake (older version); Molly kept
        QSettings().setValue(QStringLiteral("gui/instrument_menu"), QString::fromLatin1(kept));
        Controller ctl;
        MainWindow w(&ctl);
        auto* m = static_cast<InstrumentMenu*>(w.findChild<QComboBox*>(QStringLiteral("instrumentMenu")));
        QVERIFY(!m->simulator());
        QCOMPARE(m->key(), QString::fromLatin1(kept) == QLatin1String("molly") ? QStringLiteral("molly") : QStringLiteral("cora"));
        QVERIFY(m->following());
        bool cora = true;
        w.setCoraDetector([&cora] { return cora; });
        w.detectInstrument();                         // a Cora on USB: selected, and the controller on it
        QCOMPARE(m->key(), QStringLiteral("cora"));
        QCOMPARE(ctl.kind(), Controller::Kind::Cora);
        QVERIFY(!m->simulator());
        cora = false;
        w.detectInstrument();                         // gone: the one kept again (never the simulator)
        QCOMPARE(m->key(), QString::fromLatin1(kept) == QLatin1String("molly") ? QStringLiteral("molly") : QStringLiteral("cora"));
        QVERIFY(!m->simulator());
        QVERIFY(!ctl.instrument());
    }
}

// The simulator bar's lid-open accessory applies to every new simulated Cora, as the bar shows it.
void GuiTestMainWindow::lidAccessoryKept() {
    auto* menu = static_cast<InstrumentMenu*>(m_win->findChild<QComboBox*>(QStringLiteral("instrumentMenu")));
    auto* acc = m_win->findChild<QCheckBox*>(QStringLiteral("simLidAccessory"));
    QVERIFY(acc && menu->simulator());
    QTRY_VERIFY(!m_ctl->isBusy());
    acc->setChecked(true);
    menu->choose(menu->kept());
    QVERIFY(!m_ctl->instrument());
    QSignalSpy connected(m_ctl, &Controller::connected);
    menu->choose(InstrumentMenu::simulatorKey());
    QVERIFY(connected.wait(10000));
    QVERIFY(acc->isChecked());
    m_ctl->simCloseCompartment();
    m_ctl->simPressArm();
    QTRY_VERIFY(m_ctl->lastStatus().armed);
    m_ctl->simOpenCompartment();                      // with the accessory the lid reads closed: still armed
    QTest::qWait(200);
    QVERIFY(m_ctl->lastStatus().armed);
    acc->setChecked(false);
    m_ctl->simCloseCompartment();
    m_ctl->simPressArm();
}

// A failed simulator connection goes back to the instrument kept, also in the controller (not only the menu), and
// without a "Busy" error while its connection job ends.
void GuiTestMainWindow::failedSimulatorKeepsKind() {
    auto* menu = static_cast<InstrumentMenu*>(m_win->findChild<QComboBox*>(QStringLiteral("instrumentMenu")));
    QVERIFY(menu->simulator());
    QCOMPARE(menu->kept(), QStringLiteral("cora"));
    QTRY_VERIFY(!m_ctl->isBusy());
    m_ctl->setKind(Controller::Kind::Molly);          // the bar: the simulator plays Molly
    QSignalSpy errors(m_ctl, &Controller::error);
    m_win->connectInstrument(true);
    QVERIFY(m_ctl->isBusy());
    emit m_ctl->connectFailed(QStringLiteral("test: no simulator"));   // (while its connection job runs)
    QVERIFY(!menu->simulator());
    QCOMPARE(menu->key(), QStringLiteral("cora"));
    QVERIFY(errors.isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!m_ctl->isBusy(), 15000);
    // (the job itself succeeded here: the simulator again, as Molly; leaving it gives Cora in both)
    if (menu->simulator()) menu->choose(menu->kept());
    QTRY_VERIFY(!m_ctl->isBusy());
    QCOMPARE(menu->key(), QStringLiteral("cora"));
    QCOMPARE(m_ctl->kind(), Controller::Kind::Cora);
    QVERIFY(errors.isEmpty());
    QSignalSpy connected(m_ctl, &Controller::connected);
    menu->choose(InstrumentMenu::simulatorKey());
    QVERIFY(connected.wait(10000));
    QCOMPARE(m_ctl->kind(), Controller::Kind::Cora);
    m_ctl->simPressArm();
    m_ctl->simCloseCompartment();
}

void GuiTestMainWindow::damageNote() {
    MeasurePage* m = m_win->measurePage();
    QVERIFY(!m->damageNoteVisible());
    m->exposureBox()->setValue(1.0);
    m->averagesBox()->setValue(12);
    QSignalSpy spectra(m_ctl, &Controller::spectrum);
    m_win->simulatorSample()->setCurrentText(lr::simulatorDamageName());
    QVERIFY(m_ctl->measureOnce(m->measureSettings()));
    QVERIFY(spectra.wait(20000));
    QTRY_VERIFY(!m_ctl->isBusy());
    auto sp = spectra.last().at(0).value<lr::Spectrum>();
    QCOMPARE(sp.metaValue(QStringLiteral("laser_damage")), QStringLiteral("suspected"));
    QVERIFY(!sp.metaValue(QStringLiteral("snr")).isEmpty());
    QVERIFY(m->damageNoteVisible());
    QVERIFY(m->damageLabel()->text().contains(QStringLiteral("Shorten the exposure")));
    QVERIFY(log().contains(QStringLiteral("Laser-damage check")));
    QFile f(sp.metaValue(QStringLiteral("file")));
    QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
    QVERIFY(QString::fromUtf8(f.readAll()).contains(QStringLiteral("# laser_damage: suspected")));
    // a stable sample: no note
    m_win->simulatorSample()->setCurrentText(QStringLiteral("carbon tetrachloride"));
    QVERIFY(m_ctl->measureOnce(m->measureSettings()));
    QVERIFY(spectra.wait(20000));
    QTRY_VERIFY(!m_ctl->isBusy());
    sp = spectra.last().at(0).value<lr::Spectrum>();
    QCOMPARE(sp.metaValue(QStringLiteral("laser_damage")), QStringLiteral("none detected"));
    QVERIFY(!m->damageNoteVisible());
    m->averagesBox()->setValue(1);
}

// #10: Measure > Acquire until S/N… : stops at the target, or early when the sample changes.
void GuiTestMainWindow::acquireUntilSnr() {
    MeasurePage* m = m_win->measurePage();
    QAction* a = menuAction(m_win, QStringLiteral("acquireUntilSnr"));
    QVERIFY(a);
    QVERIFY(!m->snrDialog());
    a->trigger();
    SnrDialog* d = m->snrDialog();
    QVERIFY(d && d->isVisible());
    d->targetBox()->setValue(60);
    d->exposureBox()->setValue(0.1);
    d->minutesBox()->setValue(2);
    QSignalSpy spectra(m_ctl, &Controller::spectrum);
    QSignalSpy progress(m_ctl, &Controller::snrProgress);
    d->startButton()->click();
    QVERIFY(d->running());
    QVERIFY(spectra.wait(30000));
    QTRY_VERIFY(!m_ctl->isBusy());
    auto sp = spectra.last().at(0).value<lr::Spectrum>();
    QCOMPARE(sp.metaValue(QStringLiteral("mode")), QStringLiteral("until S/N"));
    QCOMPARE(sp.metaValue(QStringLiteral("stop_reason")), QStringLiteral("target S/N reached"));
    QVERIFY(sp.averages >= 3);
    QVERIFY(QFileInfo::exists(sp.metaValue(QStringLiteral("file"))));
    QVERIFY(!progress.isEmpty());
    QVERIFY(progress.last().at(0).value<lr::acq::SnrProgress>().finished);
    QVERIFY(d->resultLabel()->text().contains(QStringLiteral("target S/N reached")));
    QCOMPARE(m->history().back().metaValue(QStringLiteral("mode")), QStringLiteral("until S/N"));   // shown
    // a sample changing under the laser: stopped early by the damage check
    m_win->simulatorSample()->setCurrentText(lr::simulatorDamageName());
    d->targetBox()->setValue(100000);
    d->exposureBox()->setValue(1.0);
    d->startButton()->click();
    QVERIFY(spectra.wait(30000));
    QTRY_VERIFY(!m_ctl->isBusy());
    sp = spectra.last().at(0).value<lr::Spectrum>();
    QCOMPARE(sp.metaValue(QStringLiteral("stop_reason")), QStringLiteral("sample changing under the laser"));
    QCOMPARE(sp.metaValue(QStringLiteral("laser_damage")), QStringLiteral("suspected"));
    QVERIFY(m->damageNoteVisible());
    QVERIFY(d->resultLabel()->text().contains(QStringLiteral("Shorten the exposure")));
    d->close();
    m_win->simulatorSample()->setCurrentText(QStringLiteral("carbon tetrachloride"));
}

// #11: Measure > Repeated measurements… : prompt between measurements, mean ± sd, exclusion re-saves.
void GuiTestMainWindow::repeatedMeasurements() {
    MeasurePage* m = m_win->measurePage();
    m->exposureBox()->setValue(0.2);
    m->averagesBox()->setValue(2);
    m->commentEdit()->setText(QStringLiteral("repeat comment"));
    QAction* a = menuAction(m_win, QStringLiteral("repeatedMeasurements"));
    QVERIFY(a);
    a->trigger();
    RepeatDialog* d = m->repeatDialog();
    QVERIFY(d && d->isVisible());
    d->countBox()->setValue(3);
    d->startButton()->click();
    QVERIFY(d->running());
    for (int k = 1; k < 3; ++k) {
        QTRY_VERIFY_WITH_TIMEOUT(d->waitingForVial(), 20000);
        QVERIFY(m_win->quitQuestion().contains(QStringLiteral("repeated measurements are not finished")));   // quit asks
        QCOMPARE(int(d->spectra().size()), k);
        QVERIFY(d->continueButton()->isVisible());
        QVERIFY(!m_ctl->isBusy());
        d->continueButton()->click();
    }
    QTRY_VERIFY_WITH_TIMEOUT(!d->running(), 20000);
    QTRY_VERIFY(m_win->quitQuestion().isEmpty());
    QCOMPARE(int(d->spectra().size()), 3);
    QCOMPARE(d->spectra()[1].metaValue(QStringLiteral("repeat")), QStringLiteral("2/3"));
    QCOMPARE(d->spectra()[1].metaValue(QStringLiteral("comment")), QStringLiteral("repeat comment"));   // kept
    m->commentEdit()->clear();
    QCOMPARE(d->result().nIncluded, 3);
    QVERIFY(!d->result().bands.empty());
    QVERIFY(std::abs(d->result().bands[size_t(d->result().reference)].position.mean - 459) < 3);   // CCl4
    QVERIFY(d->bandsTable()->rowCount() > 0);
    QVERIFY(d->bandsTable()->item(0, 0)->text().contains(QStringLiteral("±")));
    QVERIFY(QFileInfo::exists(d->meanPath()));
    QVERIFY(QFileInfo::exists(d->summaryPath()));
    QVERIFY(QFileInfo(d->meanPath()).fileName().startsWith(QStringLiteral("CCl4_test_mean_")));
    // exclude the first spectrum: re-analysed and saved again
    d->spectraTable()->item(0, RepeatDialog::kUse)->setCheckState(Qt::Unchecked);
    QCOMPARE(d->result().nIncluded, 2);
    QFile f(d->meanPath());
    QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
    QVERIFY(QString::fromUtf8(f.readAll()).contains(QStringLiteral("# repeats: 2 of 3 (excluded: 1)")));
    d->close();
    m->averagesBox()->setValue(1);
}

void GuiTestMainWindow::series() {
    MeasurePage* m = m_win->measurePage();
    m->setFolder(m_tmp.filePath(QStringLiteral("series")));
    m->sampleEdit()->setText(QStringLiteral("ser"));
    m->intervalUnitBox()->setCurrentText(QStringLiteral("s"));
    m->intervalBox()->setValue(0.3);                 // shorter than possible: adjusted (no dialog in tests)
    m->countBox()->setValue(3);
    QSignalSpy spectra(m_ctl, &Controller::spectrum);
    QSignalSpy progress(m_ctl, &Controller::seriesProgress);
    QTest::mouseClick(m->seriesButton(), Qt::LeftButton);
    QVERIFY(m_ctl->isSeriesRunning());
    QVERIFY(m->pauseButton()->isEnabled());
    QVERIFY(m->intervalBox()->value() >= m->minInterval());
    QTRY_VERIFY_WITH_TIMEOUT(!m_ctl->isBusy(), 20000);
    QCOMPARE(spectra.size(), 3);
    QVERIFY(!progress.isEmpty());
    const auto last = progress.last().at(0).value<lr::SeriesProgress>();
    QVERIFY(last.done);
    QCOMPARE(last.n, 3);
    QVERIFY(m->seriesText().startsWith(QStringLiteral("3 / 3")));
    QVERIFY(m->seriesText().contains(QStringLiteral("done")));
    QCOMPARE(int(m->history().size()), 3);
    QCOMPARE(int(m->trend().size()), 3);
    QVERIFY(!m->pauseButton()->isEnabled());
    // files: <folder>/ser_series_<date>_<time>/{0001_..csv, 0002, 0003, series.csv}
    const QStringList dirs = QDir(m_tmp.filePath(QStringLiteral("series"))).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    QCOMPARE(dirs.size(), 1);
    QVERIFY(dirs.at(0).startsWith(QStringLiteral("ser_series_")));
    const QDir sd(m_tmp.filePath(QStringLiteral("series/")) + dirs.at(0));
    QVERIFY(sd.exists(QStringLiteral("series.csv")));
    QCOMPARE(sd.entryList({QStringLiteral("000*.csv")}, QDir::Files).size(), 3);
    QVERIFY(log().contains(QStringLiteral("Series finished: 3 spectra")));
    // its own files open again (File ▸ Open… uses the spectrum browser's open): the series table and one spectrum
    QVERIFY(m_win->findChild<QAction*>(QStringLiteral("openFiles")));
    SpectrumBrowser* b = m_win->spectrumBrowser();
    const int before = b->count();
    QVERIFY(b->openFiles({sd.filePath(QStringLiteral("series.csv"))}).isEmpty());
    QCOMPARE(b->count(), before + 3);
    QVERIFY(b->openFiles({sd.filePath(sd.entryList({QStringLiteral("0001*.csv")}, QDir::Files).at(0))}).isEmpty());
    QCOMPARE(b->count(), before + 4);
    // waterfall view draws one curve per spectrum
    QCOMPARE(int(m->trendPlot()->items().size()), 1);
    m->trendModeBox()->setCurrentText(QStringLiteral("waterfall"));
    QCOMPARE(int(m->trendPlot()->items().size()), 3);
    m->trendModeBox()->setCurrentText(QStringLiteral("trend"));
}

void GuiTestMainWindow::pauseAndResume() {
    MeasurePage* m = m_win->measurePage();
    m->countBox()->setValue(3);
    m->intervalBox()->setValue(std::ceil(m->minInterval() * 10) / 10 + 0.5);
    QSignalSpy spectra(m_ctl, &Controller::spectrum);
    m->startSeries();
    QVERIFY(m_ctl->isSeriesRunning());
    QVERIFY(spectra.wait(5000));                    // first spectrum, then pause while waiting for the next
    m->pauseButton()->click();
    QVERIFY(m_ctl->isPaused());
    QCOMPARE(m->pauseButton()->text(), QStringLiteral("▶  Resume"));
    QTRY_VERIFY_WITH_TIMEOUT(m->seriesText().contains(QStringLiteral("(paused)")), 5000);
    QTest::qWait(int(m->intervalBox()->value() * 1000));
    QCOMPARE(spectra.size(), 1);
    m->pauseButton()->click();                      // resume
    QVERIFY(!m_ctl->isPaused());
    QTRY_VERIFY_WITH_TIMEOUT(!m_ctl->isBusy(), 20000);
    QCOMPARE(spectra.size(), 3);
    QVERIFY(log().contains(QStringLiteral("Continuing")));
    QCOMPARE(m->pauseButton()->text(), QStringLiteral("❚❚  Pause"));
}

void GuiTestMainWindow::stopSwitchesLaserOff() {
    MeasurePage* m = m_win->measurePage();
    m_ctl->setSimulatorSpeed(1);                    // a real-time measurement of 5 s
    m->exposureBox()->setValue(5.0);
    m->averagesBox()->setValue(1);
    QSignalSpy spectra(m_ctl, &Controller::spectrum);
    QSignalSpy errors(m_ctl, &Controller::error);
    QTest::mouseClick(m->measureButton(), Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(m_ctl->instrument()->laserOn(), 5000);
    QTRY_VERIFY(m_win->windowTitle().startsWith(QStringLiteral("● LASER ON")));
    QTRY_COMPARE(m_win->statusStrip()->laserTile()->mainText(), QStringLiteral("✹ LASER ON"));
    QTest::mouseClick(m_win->statusStrip()->stopButton(), Qt::LeftButton);
    QVERIFY(!m_ctl->instrument()->laserOn());       // at once, not after the frame
    QVERIFY(!m_ctl->instrument()->status().laser_on);
    QTRY_VERIFY_WITH_TIMEOUT(!m_ctl->isBusy(), 3000);
    QCOMPARE(spectra.size(), 0);
    QCOMPARE(errors.size(), 0);
    QVERIFY(log().contains(QStringLiteral("Stopped")));
    QTRY_VERIFY(!m_win->windowTitle().contains(QStringLiteral("LASER ON")));
    m_ctl->setSimulatorSpeed(50);
    m->exposureBox()->setValue(0.1);
}

namespace {
QAction* menuAction(QMenu* menu, const QString& text) {
    emit menu->aboutToShow();                       // (filled when opened)
    for (QAction* a : menu->actions())
        if (a->text() == text)
            return a;
    return nullptr;
}
}  // namespace

void GuiTestMainWindow::addToLibraryAndClear() {
    MeasurePage* m = m_win->measurePage();
    QVERIFY(!m->history().empty());
    auto countFiles = [this] {
        int n = 0;
        for (QDirIterator it(m_tmp.path(), QDir::Files, QDirIterator::Subdirectories); it.hasNext(); it.next())
            ++n;
        return n;
    };
    const int files = countFiles();
    QVERIFY(files > 0);
    const int passed = int(g_recorder->names.size());
    // "Add to library…" in the Last spectrum ⋯ menu -> MainWindow -> Library area (Page::addToLibrary)
    QAction* add = menuAction(m->moreMenu(), QStringLiteral("Add to library…"));
    QVERIFY(add);
    QVERIFY(add->isEnabled());
    add->trigger();
    QCOMPARE(g_recorder->libraryAdds.size(), 1);
    QCOMPARE(g_recorder->libraryAdds.at(0), spectrumDisplayName(m->history().back()));
    QVERIFY(m_win->addToLibrary(m->history().back()));
    QCOMPARE(g_recorder->libraryAdds.size(), 2);
    // Clear: plot, earlier traces, trend and panels; files and the other pages are not touched
    m->flushRedraw();
    QAction* clr = menuAction(m->moreMenu(), QStringLiteral("Clear"));
    QVERIFY(clr && clr->isEnabled());
    m->spectrumPlot()->setXRange(1000, 1200);
    clr->trigger();
    QVERIFY(m->history().empty());
    QVERIFY(m->trend().empty());
    QVERIFY(m->lastPeaks().empty());
    for (lr::gui::PlotItem* it : m->spectrumPlot()->items())
        if (auto* c = dynamic_cast<Curve*>(it))
            QCOMPARE(int(c->size()), 0);
    QCOMPARE(m->seriesText(), QStringLiteral("—"));
    QCOMPARE(m->signalLabel()->text(), QStringLiteral("—"));
    QCOMPARE(countFiles(), files);                  // saved spectra are kept
    QCOMPARE(int(g_recorder->names.size()), passed);
    QVERIFY(!menuAction(m->moreMenu(), QStringLiteral("Add to library…"))->isEnabled());
    // the next spectrum opens the default view (150-3500 cm-1) with automatic intensity
    QSignalSpy spectra(m_ctl, &Controller::spectrum);
    QVERIFY(m_ctl->measureOnce(m->measureSettings()));
    QVERIFY(spectra.wait(10000));
    QTRY_VERIFY(!m_ctl->isBusy());
    m->flushRedraw();
    QCOMPARE(m->spectrumPlot()->xRange().lo, 150.0);
    QCOMPARE(m->spectrumPlot()->xRange().hi, 3500.0);
    QVERIFY(m->spectrumPlot()->autoY());
    QVERIFY(m->signalLabel()->text().endsWith(QStringLiteral(" %")));
}

// "Match" on the Data page: the ticked spectrum goes to the Library area's matching, which is shown.
void GuiTestMainWindow::dataMatchGoesToLibrary() {
    auto* host = dynamic_cast<DataPageHost*>(m_win->page(QStringLiteral("Data")));
    QVERIFY(host);
    DataPage* d = host->dataPage();
    lr::Spectrum sp;
    for (int i = 0; i < 500; ++i) {
        sp.shift.push_back(200 + 4 * i);
        sp.intensity.push_back(100 * std::exp(-std::pow((200 + 4 * i - 801) / 6.0, 2)));
    }
    sp.setMeta(QStringLiteral("sample"), QStringLiteral("match me"));
    host->addSpectrum(sp);
    host->batcher()->flush();
    QTRY_VERIFY(d->count() > 0);
    QVERIFY(d->matchButton()->isEnabled());
    m_win->showArea(0);
    const int before = int(g_recorder->matches.size());
    d->setCurrentRow(d->count() - 1);
    d->matchButton()->click();
    QCOMPARE(int(g_recorder->matches.size()), before + 1);
    QVERIFY(g_recorder->matches.back().contains(QStringLiteral("match me")));
    QCOMPARE(m_win->page(QStringLiteral("Library"))->isVisible(), true);
    m_win->showArea(0);                         // the later tests work on the Measure area
}

// Tools > Carbon D/G analysis…: shows the Data area and its carbon window (no button on the Data page).
void GuiTestMainWindow::carbonMenu() {
    auto* host = dynamic_cast<DataPageHost*>(m_win->page(QStringLiteral("Data")));
    QVERIFY(host);
    auto* act = m_win->findChild<QAction*>(QStringLiteral("carbonAction"));
    QVERIFY(act);
    QCOMPARE(act->text(), QStringLiteral("Carbon D/G analysis…"));
    act->trigger();
    QVERIFY(host->isVisible());
    QVERIFY(host->dataPage()->carbonWindow() && host->dataPage()->carbonWindow()->isVisible());
    host->dataPage()->carbonWindow()->close();
    m_win->showArea(0);
}

// Junk far beyond the detector range (6000-9000 cm-1, taller than the real bands) and below 100 cm-1
// (laser line) must not become peaks or the automatic trend band.
void GuiTestMainWindow::peaksOnlyInUsefulRange() {
    MeasurePage* m = m_win->measurePage();
    m->clearAll();
    lr::Spectrum sp;
    sp.setMeta(QStringLiteral("sample"), QStringLiteral("junk test"));
    std::mt19937 rng(7);
    std::normal_distribution<double> noise(0, 3);
    auto band = [](double s, double pos, double h, double w) { return h / (1 + std::pow((s - pos) / w, 2)); };
    for (double s = -50; s <= 12000; s += 3) {
        sp.shift.push_back(s);
        sp.intensity.push_back(200 + band(s, 20, 60000, 15) + band(s, 890, 5000, 6) + band(s, 1450, 2000, 8) +
                               band(s, 6000, 40000, 10) + band(s, 9000, 30000, 12) + noise(rng));
    }
    m->addSpectrum(sp);
    m->flushRedraw();
    QVERIFY(!m->lastPeaks().empty());
    bool has890 = false;
    for (double p : m->lastPeaks()) {
        QVERIFY2(p >= MeasurePage::kPeakMin && p <= MeasurePage::kUsefulMax, qPrintable(QString::number(p)));
        has890 = has890 || std::abs(p - 890) < 3;
    }
    QVERIFY(has890);
    QVERIFY2(std::abs(m->bandBox()->value() - 890) <= 3, qPrintable(QString::number(m->bandBox()->value())));
    // also directly on the raw spectrum (junk peaks are taller than everything in the useful range)
    QVERIFY(!MeasurePage::pickPeaks(sp.shift, sp.intensity).empty());
    for (double p : MeasurePage::pickPeaks(sp.shift, sp.intensity))
        QVERIFY(p >= MeasurePage::kPeakMin && p <= MeasurePage::kUsefulMax);
    // a band-rich real spectrum (polystyrene on the Cora): the list holds the strongest bands, not the first 12
    const auto ps = lr::fileio::read(QStringLiteral(GOLDEN_DIR "/cora/polystyrene.csv"));
    QVERIFY(!ps.empty());
    const lr::Vec pk = MeasurePage::pickPeaks(ps[0].x, ps[0].y);
    QVERIFY(pk.size() <= 12 && std::is_sorted(pk.begin(), pk.end()));
    for (double want : {1001.4, 1602.3, 3054.3}) {
        bool found = false;
        for (double p : pk) found = found || std::abs(p - want) < 4;
        QVERIFY2(found, qPrintable(QString("%1 missing").arg(want)));
    }
    m->clearAll();
}

// The reaction samples (spectra change with time) are offered in the simulator bar, not only the recorded ones.
void GuiTestMainWindow::simulatorReactionsListed() {
    QStringList items;
    for (int i = 0; i < m_win->simulatorSample()->count(); ++i) items << m_win->simulatorSample()->itemText(i);
    for (const QString& r : lr::simulatorReactionNames()) QVERIFY2(items.contains(r), qPrintable(r));
    QVERIFY(items.contains(QStringLiteral("zinc sulfide")));
}

// Measure page: baseline and earlier spectra can be hidden (strip above the plot); the choice is remembered.
void GuiTestMainWindow::measureCurveToggles() {
    MeasurePage* m = m_win->measurePage();
    QVERIFY(m->showBaselineBox()->isVisible());
    QVERIFY(m->showEarlierBox()->isVisible());
    QVERIFY(m->addToLibraryButton()->isVisible());     // a plain button in the Last spectrum box, not only in ⋯
    // laptop size (1440x900): no page (Measure strip, Data control rows, Analysis panel) makes the window
    // wider than the screen, and the baseline slider keeps its width
    const QSize old = m_win->size();
    m_win->resize(1440, 900);
    QApplication::processEvents();
    // Windows' offscreen platform uses an unrepresentative font (about a third wider than Segoe UI 9 pt), so
    // the width is only checked elsewhere; real Windows is checked with a --screenshot at 1440x900.
#ifdef Q_OS_WIN
    const bool checkWidth = QGuiApplication::platformName() != QLatin1String("offscreen");
#else
    const bool checkWidth = true;
#endif
    if (checkWidth && m_win->minimumSizeHint().width() > 1440) {   // say which page and which widget is too wide
        QString why = QString::number(m_win->minimumSizeHint().width()) + QStringLiteral(" px:");
        for (const QString& a : pageAreas()) {
            QWidget* pg = m_win->page(a);
            if (!pg) continue;
            why += QStringLiteral(" %1=%2").arg(a).arg(pg->minimumSizeHint().width());
            QWidget* widest = nullptr;
            for (QWidget* c : pg->findChildren<QWidget*>())
                if (!c->findChild<QWidget*>() && (!widest || c->minimumSizeHint().width() > widest->minimumSizeHint().width()))
                    widest = c;
            if (widest)
                why += QStringLiteral(" (%1 %2 %3)").arg(QString::fromLatin1(widest->metaObject()->className()),
                                                          widest->objectName()).arg(widest->minimumSizeHint().width());
        }
        QFAIL(qPrintable(why));
    }
    QVERIFY2(m->strengthSlider()->width() >= 60, qPrintable(QString::number(m->strengthSlider()->width())));
    m_win->resize(old);
    QApplication::processEvents();
    const bool was = m->showEarlierBox()->isChecked();
    m->showEarlierBox()->setChecked(!was);
    QCOMPARE(QSettings().value(QStringLiteral("measure/showEarlier")).toBool(), !was);
    m->showEarlierBox()->setChecked(was);
}

void GuiTestMainWindow::settingsFitWithoutScrolling() {
    MeasurePage* m = m_win->measurePage();
    QVERIFY(!m->processingToggle()->isChecked());   // Processing collapsed by default
    QVERIFY(!m->processingBody()->isVisible());
    QVERIFY(m->baselineBox()->isVisible());         // the baseline choice is not hidden in Processing
    m->processingToggle()->click();
    QVERIFY(m->processingBody()->isVisible());
    m->processingToggle()->click();
    QVERIFY(!m->processingBody()->isVisible());
    const QSize old = m_win->size();
    m_win->resize(1920, 1050);                      // 1080p at 100 % (minus the task bar)
    QTRY_COMPARE(m_win->size(), QSize(1920, 1050));
    QApplication::processEvents();
    QVERIFY(!m->settingsScrollArea()->verticalScrollBar()->isVisible());
    // 1536×864 at 125 % (1229×691 logical), with and without the simulator bar: no page scrolls or clips
    // (all real pages, both instruments: gui_test_molly)
    QVERIFY(m_win->simulatorBar()->isVisible());
    for (const bool withBar : {true, false}) {
        m_win->simulatorBar()->setMaximumHeight(withBar ? QWIDGETSIZE_MAX : 0);   // (the status poll shows it)
        const QStringList problems = fit::check(m_win, QSize(1229, 691));
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
    }
    m_win->simulatorBar()->setMaximumHeight(QWIDGETSIZE_MAX);
    m_win->resize(old);
}

void GuiTestMainWindow::shutDownInstrument() {
    QVERIFY(m_win->shutDownAction());
    QTRY_VERIFY(m_win->shutDownAction()->isEnabled());   // connected (simulator)
    QVERIFY(m_win->statusStrip()->instrumentTile()->actions().contains(m_win->shutDownAction()));
    MeasurePage* m = m_win->measurePage();
    // a running series is stopped first
    m->countBox()->setValue(100);
    m->intervalBox()->setValue(10);
    m->startSeries();
    QVERIFY(m_ctl->isSeriesRunning());
    m_win->shutDownAction()->trigger();             // no question (dialogs off)
    QTRY_VERIFY_WITH_TIMEOUT(log().contains(QStringLiteral("Instrument shut down")), 10000);
    QVERIFY(!m_ctl->isBusy());
    QVERIFY(!m_ctl->instrument());
    QCOMPARE(m_ctl->connection(), Controller::Connection::NotFound);
    QTRY_VERIFY(!m_win->statusStrip()->instrumentTile()->mainText().contains(QStringLiteral("SIMULATOR")));
    QVERIFY(!m->measureButton()->isEnabled());
    QVERIFY(!m_win->shutDownAction()->isEnabled());
    // reconnect for the following test
    QSignalSpy connected(m_ctl, &Controller::connected);
    m_win->connectInstrument(true);
    QVERIFY(connected.wait(10000));
    m_ctl->simControls()->pressArm();
    QTRY_VERIFY(m_win->shutDownAction()->isEnabled());
}

void GuiTestMainWindow::closePolicySetting() {
    QCOMPARE(MainWindow::onClosePolicy(), MainWindow::OnClose::Ask);
    MainWindow::setOnClosePolicy(MainWindow::OnClose::LeaveOn);
    QCOMPARE(MainWindow::onClosePolicy(), MainWindow::OnClose::LeaveOn);
    QCOMPARE(QSettings().value(QStringLiteral("instrument/onClose")).toString(), QStringLiteral("leave"));
    MainWindow::setOnClosePolicy(MainWindow::OnClose::Ask);
    QCOMPARE(MainWindow::onClosePolicy(), MainWindow::OnClose::Ask);
}

void GuiTestMainWindow::closeWhileSeriesRunning() {
    MeasurePage* m = m_win->measurePage();
    m_ctl->setSimulatorSpeed(1);
    m->exposureBox()->setValue(2.0);
    m->countBox()->setValue(100);
    m->intervalBox()->setValue(10);
    m->startSeries();
    QVERIFY(m_ctl->isSeriesRunning());
    QTRY_VERIFY_WITH_TIMEOUT(m_ctl->instrument()->laserOn(), 5000);
    QVERIFY(m_win->close());                        // no question (dialogs off): stops and quits
    QVERIFY(!m_win->isVisible());
    QVERIFY(!m_ctl->isBusy());
    QVERIFY(!m_ctl->instrument()->laserOn());
}

QTEST_MAIN(GuiTestMainWindow)
#include "gui_test_mainwindow.moc"
