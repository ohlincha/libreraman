// Widget test of the spectrum browser (left of the Measure area) with the Cora simulator: recorded spectra are listed
// with their details and the comment entered before measuring; processing one spectrum marks it (pencil, "*"); Save
// asks before overwriting the recorded raw file (save as new / overwrite / cancel); unloading and closing warn about
// unsaved changes; "All loaded" draws the shown spectra with their colour and width; Copy plot / Save plot.
#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QImage>
#include <QLineEdit>
#include <QListWidget>
#include <QComboBox>
#include <QMenu>
#include <QDoubleSpinBox>
#include <QPushButton>
#include <QSpinBox>
#include <QToolButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidget>

#include "core/fileio.h"
#include "gui/controller.h"
#include "gui/mainwindow.h"
#include "gui/measurepage.h"
#include "gui/page.h"
#include "gui/plotwidget.h"
#include "gui/spectrumbrowser.h"
#include "gui/theme.h"

using namespace lr::gui;

namespace {
QByteArray readAll(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}
QStringList detailTexts(QTreeWidget* t) {
    QStringList out;
    for (int i = 0; i < t->topLevelItemCount(); ++i)
        out << t->topLevelItem(i)->text(0) + QLatin1Char('=') + t->topLevelItem(i)->text(1);
    return out;
}
}  // namespace

class GuiTestBrowser : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void cleanupTestCase();
    void emptyState();
    void recordWithComment();
    void processMarksModified();
    void saveAsksBeforeOverwritingRaw();
    void allLoadedPlot();
    void plotImage();
    void unloadAndClose();
    void openFile();
    void onlyOnMeasureArea();
    void saveGuards();
    void selectionAndUnload();
    void allLoadedLimits();

private:
    lr::Spectrum measure(const QString& sample);
    QTemporaryDir m_tmp, m_settingsDir, m_cfg;
    Controller* m_ctl = nullptr;
    MainWindow* m_win = nullptr;
    SpectrumBrowser* m_b = nullptr;
};

void GuiTestBrowser::initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
    qputenv("XDG_CONFIG_HOME", m_cfg.path().toUtf8());
    QCoreApplication::setOrganizationName(QStringLiteral("LibreRamanTest"));
    QCoreApplication::setApplicationName(QStringLiteral("gui_test_browser"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    theme::apply(*qApp, theme::Mode::Light);
    setDialogsEnabled(false);
    m_ctl = new Controller;
    m_ctl->setSimulatorSpeed(50);
    m_ctl->setPollInterval(50);
    m_win = new MainWindow(m_ctl);
    m_win->resize(1229, 691);
    m_win->show();
    m_win->measurePage()->setFolder(m_tmp.filePath(QStringLiteral("data")));
    m_b = m_win->spectrumBrowser();
    QVERIFY(m_b);
    QSignalSpy connected(m_ctl, &Controller::connected);
    m_win->connectInstrument(true);
    QVERIFY(connected.wait(15000));
    m_ctl->simPressArm();
    QTRY_VERIFY(m_win->measurePage()->measureButton()->isEnabled());
}

void GuiTestBrowser::cleanupTestCase() {
    m_b->setDiscardQuestion([](const QString&) { return true; });
    m_win->close();
    delete m_win;
    delete m_ctl;
}

lr::Spectrum GuiTestBrowser::measure(const QString& sample) {
    MeasurePage* m = m_win->measurePage();
    m->sampleEdit()->setText(sample);
    m->exposureBox()->setValue(0.1);
    m->averagesBox()->setValue(1);
    QSignalSpy spectra(m_ctl, &Controller::spectrum);
    m->measureOnce();
    if (!spectra.wait(15000)) return {};
    for (int k = 0; k < 500 && m_ctl->isBusy(); ++k) QTest::qWait(20);
    return spectra.at(0).at(0).value<lr::Spectrum>();
}

void GuiTestBrowser::emptyState() {
    QCOMPARE(m_b->count(), 0);
    QVERIFY(m_b->isVisible());
    QVERIFY(m_b->openButton()->isVisible());
    QVERIFY(!m_b->list()->isVisible());              // the one-line empty state instead
    QCOMPARE(detailTexts(m_b->detailsView()), QStringList{QStringLiteral("No spectrum selected.=")});
    QCOMPARE(m_win->measurePage()->plotTabs()->tabText(0), QStringLiteral("Latest"));
    QCOMPARE(m_win->measurePage()->plotTabs()->tabText(1), QStringLiteral("All loaded"));
}

void GuiTestBrowser::recordWithComment() {
    m_win->measurePage()->commentEdit()->setText(QStringLiteral("second vial, 20 °C"));
    const lr::Spectrum sp = measure(QStringLiteral("ethanol"));
    QCOMPARE(sp.metaValue(QStringLiteral("comment")), QStringLiteral("second vial, 20 °C"));
    const QString file = sp.metaValue(QStringLiteral("file"));
    QVERIFY(readAll(file).contains("# comment: second vial, 20 °C"));
    QCOMPARE(m_b->count(), 1);
    QVERIFY(m_b->list()->isVisible());
    QCOMPARE(m_b->currentRow(), 0);
    QVERIFY(!m_b->hasModifiedMark(0));
    QVERIFY(!m_b->itemText(0).endsWith(QStringLiteral(" *")));
    const QStringList d = detailTexts(m_b->detailsView());
    QVERIFY2(d.contains(QStringLiteral("Processing=none (recorded data)")), qPrintable(d.join('\n')));
    QVERIFY(d.contains(QStringLiteral("Comment=second vial, 20 °C")));
    QVERIFY(d.contains(QStringLiteral("Instrument=Cora 5000")));
    QVERIFY(d.contains(QStringLiteral("Exposure=0.1 s")));
    m_win->measurePage()->commentEdit()->clear();
}

void GuiTestBrowser::processMarksModified() {
    QCOMPARE(m_b->count(), 1);
    QMenu menu;
    m_b->fillMenu(menu, 0);
    QStringList top;
    for (QAction* a : menu.actions()) top << a->text();
    for (const char* t : {"Colour…", "Line width", "Hide in plot", "Process", "Save", "Save as…", "Unload", "Unload all"})
        QVERIFY2(top.contains(QString::fromUtf8(t)), t);
    const lr::Vec before = m_b->set().at(0).data.y;
    QVERIFY(m_b->apply(0, lr::loaded::normaliseOp(QStringLiteral("max"))));
    QVERIFY(m_b->hasModifiedMark(0));
    QVERIFY(m_b->itemText(0).endsWith(QStringLiteral(" *")));
    QVERIFY(m_b->set().at(0).data.y != before);
    const QStringList d = detailTexts(m_b->detailsView());
    QVERIFY2(d.contains(QStringLiteral("Processing=1. normalised to maximum 1 (not saved)")), qPrintable(d.join('\n')));
    // the Process menu offers the baseline set above the plot
    QMenu m2;
    m_b->fillMenu(m2, 0);
    QMenu* proc = nullptr;
    for (QAction* a : m2.actions())
        if (a->menu() && a->text() == QLatin1String("Process")) proc = a->menu();
    QVERIFY(proc);
    QVERIFY(proc->actions().first()->text().startsWith(QStringLiteral("Subtract baseline")));
}

void GuiTestBrowser::saveAsksBeforeOverwritingRaw() {
    const QString raw = m_b->set().at(0).path;
    QVERIFY(QFile::exists(raw));
    const QByteArray rawBytes = readAll(raw);
    QStringList asked;
    // Cancel: nothing written
    m_b->setOverwriteQuestion([&](const QString& f) { asked << f; return SpectrumBrowser::SaveChoice::Cancel; });
    QVERIFY(!m_b->save(0));
    QCOMPARE(asked, QStringList{raw});
    QCOMPARE(readAll(raw), rawBytes);
    QVERIFY(m_b->set().at(0).dirty);
    // Save as new: the suggested name next to the raw file; the raw file is untouched
    QString chosen;
    m_b->setFileChooser([&](const QString& suggested) { chosen = suggested; return suggested; });
    m_b->setOverwriteQuestion([&](const QString& f) { asked << f; return SpectrumBrowser::SaveChoice::NewName; });
    QVERIFY(m_b->save(0));
    QVERIFY(chosen.endsWith(QStringLiteral("_processed.csv")));
    QVERIFY(QFile::exists(chosen));
    QCOMPARE(readAll(raw), rawBytes);
    QVERIFY(!m_b->set().at(0).dirty);
    QVERIFY(!m_b->itemText(0).endsWith(QStringLiteral(" *")));
    QVERIFY(m_b->hasModifiedMark(0));                 // still processed data
    QVERIFY(readAll(chosen).contains("# processing_steps: normalised to maximum 1"));
    // a further step on the processed file: saved there without a question
    asked.clear();
    QVERIFY(m_b->apply(0, lr::loaded::smoothOp(9)));
    QVERIFY(m_b->save(0));
    QVERIFY(asked.isEmpty());
    QVERIFY(readAll(chosen).contains("# processing_steps: normalised to maximum 1 | smoothed"));

    // a second recording, overwritten on purpose
    const lr::Spectrum sp = measure(QStringLiteral("chloroform"));
    const int row = m_b->count() - 1;
    const QString raw2 = sp.metaValue(QStringLiteral("file"));
    QVERIFY(m_b->apply(row, lr::loaded::despikeOp()));
    m_b->setOverwriteQuestion([&](const QString& f) { asked << f; return SpectrumBrowser::SaveChoice::Overwrite; });
    QVERIFY(m_b->save(row));
    QCOMPARE(asked, QStringList{raw2});
    QVERIFY(readAll(raw2).contains("# processing_steps: spikes removed"));
    // choosing the raw file itself under "Save as…" still asks
    measure(QStringLiteral("water"));
    const int r3 = m_b->count() - 1;
    const QString raw3 = m_b->set().at(r3).path;
    QVERIFY(m_b->apply(r3, lr::loaded::normaliseOp(QStringLiteral("area"))));
    asked.clear();
    m_b->setFileChooser([&](const QString&) { return raw3; });
    m_b->setOverwriteQuestion([&](const QString& f) { asked << f; return SpectrumBrowser::SaveChoice::Cancel; });
    QVERIFY(!m_b->saveAs(r3));
    QCOMPARE(asked, QStringList{raw3});
    m_b->revert(r3);
    QVERIFY(!m_b->hasModifiedMark(r3));
    m_b->setFileChooser({});
    m_b->setOverwriteQuestion({});
}

void GuiTestBrowser::allLoadedPlot() {
    MeasurePage* m = m_win->measurePage();
    QVERIFY(m_b->count() >= 3);
    m->plotTabs()->setCurrentIndex(1);
    m->redrawAll();
    QCOMPARE(int(m->allPlot()->items().size()), m_b->count());
    m_b->setShown(1, false);
    m->redrawAll();
    QCOMPARE(int(m->allPlot()->items().size()), m_b->count() - 1);
    m_b->setShown(1, true);
    m_b->setColor(0, QColor(Qt::magenta));
    m_b->setWidth(0, 4.0);
    m->redrawAll();
    bool found = false;
    for (PlotItem* it : m->allPlot()->items())
        if (auto* c = qobject_cast<Curve*>(it); c && c->pen().color() == QColor(Qt::magenta)) {
            found = true;
            QCOMPARE(c->pen().widthF(), 4.0);
        }
    QVERIFY(found);
    m->plotTabs()->setCurrentIndex(0);
}

void GuiTestBrowser::plotImage() {
    MeasurePage* m = m_win->measurePage();
    const QString png = m_tmp.filePath(QStringLiteral("plot.png"));
    QVERIFY(MeasurePage::savePlot(m->allPlot(), png));
    const QImage img(png);
    QCOMPARE(img.width(), 2000);
    const QString svg = m_tmp.filePath(QStringLiteral("plot.svg"));
    QVERIFY(MeasurePage::savePlot(m->spectrumPlot(), svg));
    QVERIFY(readAll(svg).contains("<svg"));
    MeasurePage::copyPlot(m->spectrumPlot());
    QCOMPARE(QApplication::clipboard()->image().width(), 2000);
}

void GuiTestBrowser::unloadAndClose() {
    const int n = m_b->count();
    QVERIFY(m_b->apply(0, lr::loaded::normaliseOp(QStringLiteral("area"))));
    QStringList warned;
    m_b->setDiscardQuestion([&](const QString& t) { warned << t; return false; });
    QVERIFY(!m_b->unload(0));                         // refused: unsaved
    QCOMPARE(m_b->count(), n);
    QVERIFY(warned.last().contains(QStringLiteral("will be lost")));
    // closing the window warns and stays open when refused
    QVERIFY(!m_win->close());
    QVERIFY(m_win->isVisible());
    QVERIFY(warned.last().contains(QStringLiteral("will be lost unless")));
    m_b->setDiscardQuestion([&](const QString& t) { warned << t; return true; });
    QVERIFY(m_b->unload(0));
    QCOMPARE(m_b->count(), n - 1);
    QVERIFY(m_b->unload(0));                          // saved: no question
    m_b->setDiscardQuestion({});
}

void GuiTestBrowser::openFile() {
    const int n = m_b->count();
    const QString csv = m_tmp.filePath(QStringLiteral("two.csv"));
    QFile f(csv);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("# sample: polystyrene\n# processing_steps: baseline arPLS, strength 6\nraman_shift_cm1,intensity\n"
            "100,1\n200,2\n300,5\n400,2\n");
    f.close();
    QVERIFY(m_b->openFiles({csv, m_tmp.filePath(QStringLiteral("missing.csv"))}).size() == 1);
    QCOMPARE(m_b->count(), n + 1);
    QVERIFY(m_b->hasModifiedMark(n));                  // processed in an earlier session
    QVERIFY(!m_b->itemText(n).endsWith(QStringLiteral(" *")));
    QCOMPARE(m_b->set().saveAction(n), lr::loaded::SaveAction::Overwrite);
}

void GuiTestBrowser::onlyOnMeasureArea() {
    m_win->showArea(int(pageAreas().indexOf(QStringLiteral("Data"))));
    QVERIFY(!m_b->isVisible());
    m_win->showArea(0);
    QVERIFY(m_b->isVisible());
}


// Review 2026-12-10: raw data of another file, other formats, unchanged copies, stale rows, a raw file named
// *_processed.csv.
void GuiTestBrowser::saveGuards() {
    measure(QStringLiteral("ethanol"));
    const int r1 = m_b->count() - 1;
    const QString f1 = m_b->set().at(r1).path;
    measure(QStringLiteral("toluene"));
    const int r2 = m_b->count() - 1;
    const QByteArray raw1 = readAll(f1);
    QVERIFY(raw1.contains("signal,background"));
    QStringList asked;
    // another row's raw file under Save as: asks (Cancel: untouched)
    QVERIFY(m_b->apply(r2, lr::loaded::despikeOp()));
    m_b->setFileChooser([&](const QString&) { return f1; });
    m_b->setOverwriteQuestion([&](const QString& f) { asked << f; return SpectrumBrowser::SaveChoice::Cancel; });
    QVERIFY(!m_b->saveAs(r2));
    QCOMPARE(asked, QStringList{f1});
    QCOMPARE(readAll(f1), raw1);
    // a name with another extension: written as CSV under .csv, never as "out.spc"
    const QString spc = m_tmp.filePath(QStringLiteral("out.spc"));
    m_b->setFileChooser([&](const QString&) { return spc; });
    QVERIFY(m_b->saveAs(r2));
    QVERIFY(!QFile::exists(spc));
    QVERIFY(QFile::exists(spc + QStringLiteral(".csv")));
    // an unchanged recording saved as itself: nothing rewritten; as a copy: byte for byte
    asked.clear();
    m_b->setFileChooser([&](const QString&) { return f1; });
    QVERIFY(m_b->saveAs(r1));
    QCOMPARE(readAll(f1), raw1);
    QVERIFY(asked.isEmpty());
    const QString copy = m_tmp.filePath(QStringLiteral("copy.csv"));
    m_b->setFileChooser([&](const QString&) { return copy; });
    QVERIFY(m_b->saveAs(r1));
    QCOMPARE(readAll(copy), raw1);
    // r1 (raw) saved over r2's processed file: r2 loses its file and asks for a name next time
    m_b->setFileChooser([&](const QString&) { return spc + QStringLiteral(".csv"); });
    QVERIFY(m_b->saveAs(r1));
    QVERIFY(m_b->set().at(r2).path.isEmpty());
    // a processed file replaced on disk by raw data: Save asks again
    measure(QStringLiteral("water"));
    const int r3 = m_b->count() - 1;
    QVERIFY(m_b->apply(r3, lr::loaded::normaliseOp(QStringLiteral("max"))));
    const QString p3 = m_tmp.filePath(QStringLiteral("p3.csv"));
    m_b->setFileChooser([&](const QString&) { return p3; });
    QVERIFY(m_b->saveAs(r3));
    QVERIFY(m_b->apply(r3, lr::loaded::smoothOp(9)));
    QFile::remove(p3);
    QVERIFY(QFile::copy(f1, p3));
    asked.clear();
    QVERIFY(!m_b->save(r3));
    QCOMPARE(asked, QStringList{p3});
    QCOMPARE(readAll(p3), raw1);
    m_b->revert(r3);
    // a raw recording named *_processed.csv: Save (dialogs off: new name) neither loops nor overwrites it
    const QString named = m_tmp.filePath(QStringLiteral("x_processed.csv"));
    QVERIFY(QFile::copy(f1, named));
    QVERIFY(m_b->openFiles({named}).isEmpty());
    const int r4 = m_b->count() - 1;
    QVERIFY(m_b->apply(r4, lr::loaded::despikeOp()));
    m_b->setFileChooser({});
    m_b->setOverwriteQuestion({});
    QVERIFY(m_b->save(r4));
    QCOMPARE(readAll(named), raw1);
    QCOMPARE(QFileInfo(m_b->set().at(r4).path).fileName(), QStringLiteral("x_processed2.csv"));
    m_b->revert(r2);
}

// A new spectrum does not take the selection away from an earlier one being read; unloading reports a valid row.
void GuiTestBrowser::selectionAndUnload() {
    QVERIFY(m_b->count() >= 3);
    m_b->setCurrentRow(0);
    measure(QStringLiteral("ethanol"));
    QCOMPARE(m_b->currentRow(), 0);
    m_b->setCurrentRow(m_b->count() - 1);
    measure(QStringLiteral("ethanol"));
    QCOMPARE(m_b->currentRow(), m_b->count() - 1);       // following the newest: follows
    QSignalSpy cur(m_b, &SpectrumBrowser::currentChanged);
    m_b->setCurrentRow(0);
    cur.clear();
    m_b->setDiscardQuestion([](const QString&) { return true; });
    QVERIFY(m_b->unload(0));
    for (const auto& args : cur) {
        const int row = args.at(0).toInt();
        QVERIFY2(row >= -1 && row < m_b->count(), qPrintable(QString::number(row)));
    }
    QCOMPARE(cur.last().at(0).toInt(), m_b->currentRow());
    m_b->setDiscardQuestion({});
    // "No baseline correction" above the plot: offered greyed, not as a step that does nothing
    QComboBox* bl = m_win->measurePage()->baselineBox();
    const int was = bl->currentIndex();
    bl->setCurrentIndex(bl->findData(QStringLiteral("none")));
    QMenu menu;
    m_b->fillMenu(menu, 0);
    QMenu* proc = nullptr;
    for (QAction* a : menu.actions())
        if (a->menu() && a->text() == QLatin1String("Process")) proc = a->menu();
    QVERIFY(proc && !proc->actions().first()->isEnabled());
    bl->setCurrentIndex(was);
}

// All loaded: the selected spectrum is drawn even beyond 40; Full view fits a file outside 150-3500 cm⁻¹.
void GuiTestBrowser::allLoadedLimits() {
    MeasurePage* m = m_win->measurePage();
    m_b->setDiscardQuestion([](const QString&) { return true; });
    m_b->unloadAll();
    const QString nir = m_tmp.filePath(QStringLiteral("nir.csv"));
    QFile f(nir);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("raman_shift_cm1,intensity\n3600,1\n3700,3\n3800,2\n3900,5\n4000,1\n");
    f.close();
    m->plotTabs()->setCurrentIndex(1);
    QVERIFY(m_b->openFiles({nir}).isEmpty());
    m->redrawAll();
    QVERIFY(m->allPlot()->xRange().lo >= 3600 - 1e-6 && m->allPlot()->xRange().hi <= 4000 + 1e-6);
    m->allPlot()->autoRange();
    QCOMPARE(m->allPlot()->xRange().lo, 3600.0);
    QStringList many;
    for (int k = 0; k < 41; ++k) many << nir;
    QVERIFY(m_b->openFiles(many).isEmpty());
    m_b->setColor(0, QColor(Qt::magenta));
    m_b->setCurrentRow(0);
    m->redrawAll();
    QCOMPARE(int(m->allPlot()->items().size()), 40);
    bool found = false;
    for (PlotItem* it : m->allPlot()->items())
        if (auto* c = qobject_cast<Curve*>(it); c && c->pen().color() == QColor(Qt::magenta)) found = true;
    QVERIFY(found);
    m_b->unloadAll();
    m_b->setDiscardQuestion({});
    m->plotTabs()->setCurrentIndex(0);
}

QTEST_MAIN(GuiTestBrowser)
#include "gui_test_browser.moc"
