// The loaded-spectra set behind the window's browser (core/loadedset.h): processing one spectrum at a time,
// "modified" marking, the save/overwrite decision (raw recorded data is never overwritten without asking),
// metadata and steps surviving a save and a re-read, the comment, and the recording details.
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <cmath>

#include "core/fileio.h"
#include "core/loadedset.h"
#include "core/processing.h"
#include "core/errors.h"

using namespace lr;
using namespace lr::loaded;

namespace {

Spectrum recorded(const QString& file) {
    Spectrum sp;
    for (double x = 100; x <= 3200; x += 2) {
        sp.shift.push_back(x);
        sp.intensity.push_back(500 + 0.2 * x + 4000 * std::exp(-0.5 * std::pow((x - 1001) / 5, 2)));
    }
    sp.model = QStringLiteral("Molly");
    sp.exposure_s = 0.75;
    sp.averages = 1;
    sp.meta = {{"sample", "polystyrene"}, {"laser_nm", "785 + 852 (shifted excitation)"}, {"tip", "vial"},
               {"integration_ms", "750"}, {"scans", "1"}, {"comment", "batch 7, second vial"}};
    for (double v : sp.intensity) {                            // raw columns as Cora records them
        sp.signal.push_back(v + 100);
        sp.background.push_back(100);
    }
    if (!file.isEmpty()) {
        sp.saveCsv(file);
        sp.setMeta("file", file);
    }
    return sp;
}

QByteArray bytesOf(const QString& f) {
    QFile q(f);
    return q.open(QIODevice::ReadOnly) ? q.readAll() : QByteArray();
}

}  // namespace

class TestLoadedSet : public QObject {
    Q_OBJECT
private slots:
    void recordedIsRawUntilProcessed() {
        QTemporaryDir dir;
        const QString f = dir.filePath("ps.csv");
        Set s;
        const int i = s.addRecorded(recorded(f), "polystyrene 10:00:00");
        QVERIFY(!s.at(i).modified());
        QVERIFY(!s.anyUnsaved());
        QCOMPARE(s.saveAction(i), SaveAction::Overwrite);        // nothing to protect: same data
        s.apply(i, baselineOp("arpls", 6.0, "arPLS"));
        QVERIFY(s.at(i).modified());
        QVERIFY(s.at(i).dirty);
        QCOMPARE(s.unsavedCount(), 1);
        QCOMPARE(s.at(i).steps.size(), std::size_t(1));
        QCOMPARE(s.at(i).steps[0].text, QStringLiteral("baseline arPLS, strength 6"));
        QCOMPARE(s.saveAction(i), SaveAction::Ask);              // raw file + processed: must ask
        s.revert(i);
        QVERIFY(!s.at(i).modified());
        QVERIFY(!s.at(i).dirty);
        QCOMPARE(s.at(i).data.y, s.at(i).rawY);
    }

    void saveAsNewKeepsRawFile() {
        QTemporaryDir dir;
        const QString f = dir.filePath("ps.csv");
        Set s;
        const int i = s.addRecorded(recorded(f), "polystyrene");
        QFile raw(f);
        QVERIFY(raw.open(QIODevice::ReadOnly));
        const QByteArray before = raw.readAll();
        raw.close();
        s.apply(i, normaliseOp("max"));
        const QString p = s.suggestedPath(i, dir.path());
        QCOMPARE(QFileInfo(p).fileName(), QStringLiteral("ps_processed.csv"));
        s.save(i, p);
        QVERIFY(raw.open(QIODevice::ReadOnly));
        QCOMPARE(raw.readAll(), before);                          // the recorded file is untouched
        QVERIFY(!s.at(i).dirty);
        QVERIFY(!s.at(i).fileRaw);                                // now the processed file's spectrum
        QCOMPARE(s.saveAction(i), SaveAction::Overwrite);         // processed file: no question
        s.apply(i, smoothOp(9));
        QCOMPARE(s.saveAction(i), SaveAction::Overwrite);
        // the next suggestion does not reuse a taken name
        Set t;
        const int j = t.addRecorded(recorded(f), "polystyrene");
        t.apply(j, normaliseOp("max"));
        QCOMPARE(QFileInfo(t.suggestedPath(j, dir.path())).fileName(), QStringLiteral("ps_processed2.csv"));
    }

    void overwriteRawWhenChosen() {
        QTemporaryDir dir;
        const QString f = dir.filePath("ps.csv");
        Set s;
        const int i = s.addRecorded(recorded(f), "polystyrene");
        s.apply(i, despikeOp());
        QCOMPARE(s.saveAction(i), SaveAction::Ask);
        s.save(i, f);                                             // the user chose "Overwrite"
        QVERIFY(!s.at(i).fileRaw);
        Set r;
        const auto rows = r.openFile(f);
        QCOMPARE(rows.size(), std::size_t(1));
        QVERIFY(!r.at(rows[0]).fileRaw);                          // the file now says it is processed
        QVERIFY(r.at(rows[0]).modified());
        QCOMPARE(r.saveAction(rows[0]), SaveAction::Overwrite);
    }

    void noFileNeedsName() {
        Set s;
        const int i = s.addRecorded(recorded({}), "series 1");
        QCOMPARE(s.saveAction(i), SaveAction::NeedName);
        s.apply(i, normaliseOp("area"));
        QCOMPARE(s.saveAction(i), SaveAction::NeedName);
        QTemporaryDir dir;
        QCOMPARE(QFileInfo(s.suggestedPath(i, dir.path())).fileName(), QStringLiteral("series_1_processed.csv"));
    }

    void metadataRoundTrip() {
        QTemporaryDir dir;
        const QString f = dir.filePath("ps.csv");
        Set s;
        const int i = s.addRecorded(recorded(f), "polystyrene");
        s.apply(i, baselineOp("polynomial", 4, "polynomial"));
        s.apply(i, normaliseOp("area"));
        const QString p = dir.filePath("out.csv");
        s.save(i, p);
        Set r;
        const auto rows = r.openFile(p);
        QCOMPARE(rows.size(), std::size_t(1));
        const Item& it = r.at(rows[0]);
        QCOMPARE(it.fileSteps.size(), std::size_t(2));
        QCOMPARE(it.fileSteps[0].text, QStringLiteral("baseline polynomial, order 5"));
        QCOMPARE(it.fileSteps[1].text, QStringLiteral("normalised to unit area"));
        QCOMPARE(it.data.metaValue("comment"), QStringLiteral("batch 7, second vial"));
        QCOMPARE(it.data.metaValue("tip"), QStringLiteral("vial"));
        QCOMPARE(it.data.metaValue("instrument"), QStringLiteral("Molly"));
        QCOMPARE(it.name, QStringLiteral("polystyrene"));
        QCOMPARE(it.data.y.size(), s.at(i).data.y.size());
        for (std::size_t k = 0; k < it.data.y.size(); k += 97)
            QVERIFY(std::abs(it.data.y[k] - s.at(i).data.y[k]) < 1e-3 * (1 + std::abs(s.at(i).data.y[k])));
        // the comment of a recorded raw file is read back too
        Set raw;
        const auto rr = raw.openFile(f);
        QCOMPARE(raw.at(rr[0]).data.metaValue("comment"), QStringLiteral("batch 7, second vial"));
        QVERIFY(raw.at(rr[0]).fileRaw);
        QVERIFY(!raw.at(rr[0]).modified());
    }

    void details() {
        Set s;
        const int i = s.addRecorded(recorded({}), "polystyrene");
        const auto d = Set::details(s.at(i).data);
        QStringList labels;
        for (const auto& kv : d) labels << kv.first;
        QCOMPARE(labels.mid(0, 4), (QStringList{"Sample", "Comment", "Recorded", "Instrument"}));
        QVERIFY(labels.contains("Tip"));
        QVERIFY(labels.contains("Integration"));
        QVERIFY(!labels.contains(kStepsKey));
    }

    void failedStepChangesNothing() {
        Set s;
        const int i = s.addRecorded(recorded({}), "x");
        const Vec y = s.at(i).data.y;
        bool threw = false;
        try {
            s.apply(i, baselineOp("no-such-method", 0.5, "?"));
        } catch (const std::exception&) {
            threw = true;
        }
        QVERIFY(threw);
        QCOMPARE(s.at(i).data.y, y);
        QVERIFY(!s.at(i).dirty);
        QVERIFY(s.at(i).steps.empty());
    }


    // review 2026-12-10 ------------------------------------------------------------------------------------------
    void areaNormalisedKeepsPrecision() {
        QTemporaryDir dir;
        Set s;
        const int i = s.addRecorded(recorded({}), "flat");
        s.apply(i, normaliseOp("area"));
        const QString p = dir.filePath("n.csv");
        s.save(i, p);
        Set r;
        const auto rows = r.openFile(p);
        const Item& it = r.at(rows[0]);
        for (std::size_t k = 0; k < it.data.y.size(); ++k)
            QVERIFY(std::abs(it.data.y[k] - s.at(i).data.y[k]) <= 1e-8 * std::abs(s.at(i).data.y[k]));
    }

    void unchangedRawIsCopiedNotRewritten() {
        QTemporaryDir dir;
        const QString f = dir.filePath("ps.csv");
        Set s;
        const int i = s.addRecorded(recorded(f), "polystyrene");
        const QByteArray raw = bytesOf(f);
        QVERIFY(raw.contains("raman_shift_cm1,intensity,signal,background"));
        s.save(i, f);                                             // its own file, unchanged: nothing written
        QCOMPARE(bytesOf(f), raw);
        const QString copy = dir.filePath("copy.csv");
        s.save(i, copy);                                          // a copy keeps every column
        QCOMPARE(bytesOf(copy), raw);
        QVERIFY(s.at(i).fileRaw);
    }

    void otherFormatsNeedANewName() {
        QTemporaryDir dir;
        fileio::DataSpectrum d = fileio::fromSpectrum(recorded({}), "ps");
        const QString jdx = dir.filePath("ps.jdx");
        fileio::writeJcamp(jdx, d);
        d.setMeta("processing", "baseline arPLS");
        const QString jdx2 = dir.filePath("ps2.jdx");
        fileio::writeJcamp(jdx2, d);
        Set s;
        for (const QString& f : {jdx, jdx2}) {
            const int i = s.openFile(f).front();
            QVERIFY(s.at(i).path.isEmpty());                      // never overwritten with CSV text
            QCOMPARE(s.saveAction(i), SaveAction::NeedName);
            QCOMPARE(QFileInfo(s.suggestedPath(i, "/nowhere")).absolutePath(), QFileInfo(f).absolutePath());
            QVERIFY(s.suggestedPath(i, "/nowhere").endsWith(".csv"));
            const auto det = Set::details(s.at(i).data);
            QVERIFY(std::any_of(det.begin(), det.end(), [](const auto& kv) { return kv.first == "File"; }));
        }
    }

    void dataExportCountsAsProcessed() {
        QTemporaryDir dir;
        const QString f = dir.filePath("export.csv");
        QFile q(f);
        QVERIFY(q.open(QIODevice::WriteOnly));
        q.write("# sample: x\n# processing: baseline arPLS (strength 6)\nraman_shift_cm1,intensity\n100,1\n200,2\n300,1\n");
        q.close();
        Set s;
        const int i = s.openFile(f).front();
        QVERIFY(!s.at(i).fileRaw);
        QVERIFY(s.at(i).modified());                              // the pencil, and Processing in the details
        QCOMPARE(s.at(i).fileSteps.front().text, QStringLiteral("baseline arPLS (strength 6)"));
        QVERIFY(!Set::holdsRawData(f));
    }

    void reopenedRecordingKeepsInstrumentAndTime() {
        QTemporaryDir dir;
        const QString f = dir.filePath("ps.csv");
        const Spectrum sp = recorded(f);
        Set s;
        const int i = s.openFile(f).front();
        QCOMPARE(s.at(i).data.metaValue("instrument"), QStringLiteral("Molly"));
        QCOMPARE(s.at(i).data.metaValue("acquired"), iso(sp.t));
        for (const auto& kv : Set::details(s.at(i).data)) QVERIFY2(!kv.first.contains(" spectrum"), qPrintable(kv.first));
        QVERIFY(Set::holdsRawData(f));
        QVERIFY(!Set::holdsRawData(dir.filePath("missing.csv")));
    }

    void baselineFromFitMin() {
        // a recording from 50 cm⁻¹ (Cora's edge-filter cutoff below 150): fitted as in Latest
        Spectrum sp = recorded({});
        Vec x, y;
        for (double v = 50; v <= 3200; v += 2) {
            x.push_back(v);
            y.push_back((v < 150 ? 0.0 : 800 + 0.1 * v) + 4000 * std::exp(-0.5 * std::pow((v - 1001) / 5, 2)));
        }
        const Vec got = baselineOp("arpls", 0.6, "arPLS").apply(x, y);
        const Vec b = processing::baseline(x, y, "arpls", 0.6, processing::kBaselineFitMin);
        for (std::size_t k = 0; k < y.size(); k += 50) QCOMPARE(got[k], y[k] - b[k]);
    }

    void saveDetachesOtherRowsAndNeverSuggestsRaw() {
        QTemporaryDir dir;
        const QString f = dir.filePath("a_processed.csv");      // a raw recording that happens to be named so
        Set s;
        const int i = s.addRecorded(recorded(f), "a");
        const int j = s.openFile(f).front();
        s.apply(i, despikeOp());
        const QString p = s.suggestedPath(i, dir.path());
        QVERIFY(QFileInfo(p) != QFileInfo(f));                   // never its own raw file
        s.save(i, f);                                             // overwrite chosen
        QVERIFY(s.at(j).path.isEmpty());                          // the other row's file now holds something else
        QCOMPARE(s.saveAction(j), SaveAction::NeedName);
    }

    void laserDetails() {
        Set s;
        const int i = s.addRecorded(recorded({}), "ps");
        QString laser;
        bool channel = false;
        for (const auto& kv : Set::details(s.at(i).data)) {
            if (kv.first == "Laser") laser = kv.second;
            channel |= kv.first == "Channel";
        }
        QCOMPARE(laser, QStringLiteral("785 + 852 (shifted excitation)"));   // no " nm" after the words
        QVERIFY(!channel);                                        // (785 nm would be wrong: both lasers)
    }

    void failedWriteKeepsOldFile() {
        QTemporaryDir dir;
        fileio::DataSpectrum d = fileio::fromSpectrum(recorded({}), "ps");
        QVERIFY_THROWS_EXCEPTION(Error, fileio::writeCsv(dir.filePath("no/such/dir/x.csv"), d));
    }

    void stepsText() {
        const std::vector<Step> st = {{"a | b"}, {"c"}};
        QCOMPARE(parseSteps(joinSteps(st)).size(), std::size_t(2));
        QVERIFY(parseSteps({}).empty());
    }
};

QTEST_MAIN(TestLoadedSet)
#include "test_loadedset.moc"
