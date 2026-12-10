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
    if (!file.isEmpty()) {
        sp.saveCsv(file);
        sp.setMeta("file", file);
    }
    return sp;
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

    void stepsText() {
        const std::vector<Step> st = {{"a | b"}, {"c"}};
        QCOMPARE(parseSteps(joinSteps(st)).size(), std::size_t(2));
        QVERIFY(parseSteps({}).empty());
    }
};

QTEST_MAIN(TestLoadedSet)
#include "test_loadedset.moc"
