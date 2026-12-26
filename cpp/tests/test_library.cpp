// Spectral library (library.h) and matching (match.h): schema and versioning, CRUD, import/export formats
// (incl. a synthetic RRUFF file and band lists), full-spectrum HQI search, peak search, NNLS and mixtures.
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <random>

#include "core/errors.h"
#include "core/fileio.h"
#include "core/library.h"
#include "core/match.h"
#include "core/peaks.h"
#include "core/processing.h"
#include "core/simulator.h"

using namespace lr;
using namespace lr::library;

namespace {

void writeText(const QString& path, const QString& text) {
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write(text.toUtf8());
}

// Raw SQL on a library file through a separate connection: the first value of a query, 0 for statements
// without result, -1 on errors.
int sqlInt(const QString& path, const QString& sql) {
    int v = -1;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "test-raw");
        db.setDatabaseName(path);
        if (db.open()) {
            QSqlQuery q(db);
            if (q.exec(sql)) v = q.next() ? q.value(0).toInt() : 0;
            db.close();
        }
    }
    QSqlDatabase::removeDatabase("test-raw");
    return v;
}

// Synthetic Raman-like spectrum: Lorentzian bands on a sloping background.
void bandsSpectrum(const std::vector<std::pair<double, double>>& bands, Vec& x, Vec& y, double noise = 0,
                   unsigned seed = 1) {
    std::mt19937 rng(seed);
    std::normal_distribution<double> nd(0, 1);
    x.clear();
    y.clear();
    for (double s = 100; s <= 3200; s += 1.5) {
        double v = 50 + 0.02 * s;
        for (const auto& b : bands) v += b.second / (1 + std::pow((s - b.first) / 6.0, 2));
        x.push_back(s);
        y.push_back(v + noise * nd(rng));
    }
}

std::unique_ptr<SimCora> simulator() {
    auto s = std::make_unique<SimCora>(defaultCalibration(), [](const QString&) {}, 1000.0, 7);
    s->connect();
    s->initialize();
    s->pressArm();
    return s;
}

const char* kRruff =
    "##NAMES=Quartz\n"
    "##RRUFFID=R040031\n"
    "##IDEAL CHEMISTRY=SiO_2_\n"
    "##LOCALITY=Hot Springs, Arkansas, USA\n"
    "##OWNER=RRUFF\n"
    "##SOURCE=Synthetic test file\n"
    "##DESCRIPTION=Colourless crystal\n"
    "##STATUS=The identification of this mineral has been confirmed by X-ray diffraction.\n"
    "##URL=rruff.info/quartz/R040031\n"
    "##PIN_ID=\n"
    "##ORIENTATION=unoriented\n";

QString rruffText(double band, double extra = 0) {
    QString t = QString::fromLatin1(kRruff);
    for (double s = 100; s <= 1400; s += 1.0) {
        const double v = 1000.0 / (1 + std::pow((s - band) / 4.0, 2)) + 300.0 / (1 + std::pow((s - 206) / 6.0, 2)) +
                         (extra > 0 ? 400.0 / (1 + std::pow((s - extra) / 5.0, 2)) : 0.0) + 10;
        t += QString("%1, %2\n").arg(s, 0, 'f', 2).arg(v, 0, 'f', 4);
    }
    t += "##END=\n";
    return t;
}

}  // namespace

class TestLibrary : public QObject {
    Q_OBJECT
    QTemporaryDir tmp;

    QString file(const QString& name) const { return tmp.filePath(name); }

private slots:
    void initTestCase() { QVERIFY(tmp.isValid()); }

    void sources() {
        for (Source s : allSources()) {
            QCOMPARE(sourceFromKey(sourceKey(s)), s);
            QCOMPARE(sourceFromKey(sourceLabel(s)), s);
        }
        QCOMPARE(sourceFromKey("RRUFF"), Source::Rruff);
        QVERIFY_THROWS_EXCEPTION(Error, sourceFromKey("internet"));
    }

    void blobs() {
        const Vec v = {0.0, -1.5, 3.14159265358979, 1e-300, 1e300, std::nan("")};
        const QByteArray b = toBlob(v);
        QCOMPARE(b.size(), 48);
        QCOMPARE(quint8(b[8 + 7]), quint8(0xBF));      // -1.5 little-endian: sign/exponent in the last byte
        const Vec w = fromBlob(b);
        QCOMPARE(w.size(), v.size());
        for (size_t i = 0; i + 1 < v.size(); ++i) QCOMPARE(w[i], v[i]);
        QVERIFY(std::isnan(w.back()));
    }

    void schema() {
        const QString p = file("schema/lib.sqlite");
        {
            Library lib;
            QVERIFY(!lib.isOpen());
            QVERIFY_THROWS_EXCEPTION(Error, lib.count());
            lib.open(p);
            QVERIFY(lib.isOpen());
            QVERIFY(!lib.readOnly());
            QCOMPARE(lib.schemaVersion(), Library::kSchemaVersion);
            QCOMPARE(lib.info("format"), QString("LibreRaman spectral library"));
            QVERIFY(lib.info("schema_history").startsWith("0->1"));
            QVERIFY(!lib.onNetwork());
            QCOMPARE(lib.journalMode(), QString("wal"));
            QCOMPARE(lib.count(), 0);
            lib.setInfo("owner", "lab 3");
        }
        QCOMPARE(sqlInt(p, "PRAGMA user_version"), 1);
        {
            Library lib;
            lib.open(p, OpenMode::ReadOnly);       // close() left the file in rollback-journal mode
            QVERIFY(lib.readOnly());
            QCOMPARE(lib.journalMode(), QString("delete"));
            QCOMPARE(lib.info("owner"), QString("lab 3"));
            Entry e;
            e.name = "x";
            QVERIFY_THROWS_EXCEPTION(Error, lib.add(e));
            QVERIFY_THROWS_EXCEPTION(Error, lib.setInfo("a", "b"));
        }
        // missing files
        Library lib;
        QVERIFY_THROWS_EXCEPTION(Error, lib.open(file("missing.sqlite"), OpenMode::ReadOnly));
        QVERIFY_THROWS_EXCEPTION(Error, lib.open(file("missing.sqlite"), OpenMode::ReadWrite, false));
        QVERIFY(!QFile::exists(file("missing.sqlite")));
        // newer schema
        const QString newer = file("newer.sqlite");
        QVERIFY(QFile::copy(p, newer));
        QCOMPARE(sqlInt(newer, "PRAGMA user_version = 99"), 0);
        try {
            lib.open(newer);
            QFAIL("opened a newer library");
        } catch (const Error& e) {
            QVERIFY2(QString(e.what()).contains("newer LibreRaman"), e.what());
        }
        QVERIFY(!lib.isOpen());
        // another SQLite database and a text file
        const QString other = file("other.sqlite");
        QCOMPARE(sqlInt(other, "CREATE TABLE t (a INTEGER)"), 0);
        try {
            lib.open(other);
            QFAIL("opened a foreign database");
        } catch (const Error& e) {
            QVERIFY2(QString(e.what()).contains("not a LibreRaman library"), e.what());
        }
        writeText(file("text.sqlite"), "this is not a database, just some text that is long enough............\n");
        QVERIFY_THROWS_EXCEPTION(Error, lib.open(file("text.sqlite")));
        // an empty (version 0) file is migrated, but not when opened read-only
        writeText(file("empty.sqlite"), "");
        QVERIFY_THROWS_EXCEPTION(Error, lib.open(file("empty.sqlite"), OpenMode::ReadOnly));
        lib.open(file("empty.sqlite"));
        QCOMPARE(lib.schemaVersion(), 1);
        lib.close();
        QVERIFY(!lib.isOpen());
        // network detection
        QVERIFY(Library::isNetworkPath("//server/share/lib.sqlite"));
        QVERIFY(!Library::isNetworkPath(p));
    }

    void crud() {
        Library lib;
        lib.open(file("crud.sqlite"));
        Entry e;
        e.name = "Polystyrene film";
        e.formula = "(C8H8)n";
        e.cas = "9003-53-6";
        e.cls = "polymer";
        e.tags = QStringList{"reference", "film"};
        e.source = Source::Own;
        e.licence = "own data";
        e.laserNm = 532.1;
        e.conditions = "1 s x 10";
        e.op = "AO";
        e.notes = "petri dish lid";
        e.provenance.insert("instrument", "Cora 5000");
        Vec x, y;
        bandsSpectrum({{620, 300}, {1001, 2000}, {1031, 600}, {1602, 900}, {3054, 1200}}, x, y);
        e.spectra.push_back({0, "raw", false, x, y});
        Vec xr(x.rbegin(), x.rend()), yr(y.rbegin(), y.rend());      // stored ascending
        e.spectra.push_back({0, "processed", true, xr, yr});
        e.peaks = {{1001.4, 1.0, 6, "ring breathing"}, {1602, 0.45, 8, {}}};
        const qint64 id = lib.add(e);
        QVERIFY(id > 0);
        QCOMPARE(lib.count(), 1);

        auto g = lib.get(id);
        QVERIFY(g.has_value());
        QCOMPARE(g->name, e.name);
        QCOMPARE(g->formula, e.formula);
        QCOMPARE(g->cas, e.cas);
        QCOMPARE(g->cls, e.cls);
        QCOMPARE(g->tags, e.tags);
        QCOMPARE(g->source, Source::Own);
        QCOMPARE(g->laserNm, 532.1);
        QCOMPARE(g->op, QString("AO"));
        QCOMPARE(g->provenance.value("instrument").toString(), QString("Cora 5000"));
        QVERIFY(g->created.isValid());
        QCOMPARE(g->spectrumCount, 2);
        QCOMPARE(g->peakCount, 2);
        QCOMPARE(int(g->spectra.size()), 2);
        QCOMPARE(g->spectra[0].x, x);
        QCOMPARE(g->spectra[0].y, y);
        QCOMPARE(g->spectra[1].x, x);               // sorted on storing
        QVERIFY(g->spectra[1].processed);
        QCOMPARE(g->preferredSpectrum()->label, QString("processed"));
        QCOMPARE(g->peaks[0].label, QString("ring breathing"));
        QVERIFY(!lib.get(id + 100).has_value());
        QVERIFY(lib.get(id, false)->spectra.empty());

        // update metadata only
        g->name = "Polystyrene (PS)";
        g->spectra.clear();
        lib.update(*g, true);
        auto g2 = lib.get(id);
        QCOMPARE(g2->name, QString("Polystyrene (PS)"));
        QCOMPARE(int(g2->spectra.size()), 2);
        QVERIFY(g2->modified >= g2->created);
        // update replacing data
        g2->spectra.resize(1);
        g2->peaks.clear();
        lib.update(*g2);
        QCOMPARE(lib.get(id)->spectrumCount, 1);
        QCOMPARE(lib.get(id)->peakCount, 0);
        Entry ghost = *g2;
        ghost.id = 9999;
        QVERIFY_THROWS_EXCEPTION(Error, lib.update(ghost));

        // more entries for filters
        auto mk = [&](const QString& name, const QString& cls, Source s, double laser) {
            Entry n;
            n.name = name;
            n.cls = cls;
            n.source = s;
            n.laserNm = laser;
            n.peaks = {{500, 1, 0, {}}};
            return lib.add(n);
        };
        mk("Calcite", "mineral", Source::Rruff, 532);
        mk("Calcite 785", "mineral", Source::Rruff, 785);
        mk("Aspirin (computed)", "drug", Source::Computed, 0);
        mk("Toluene", "solvent", Source::Literature, 0);
        QCOMPARE(lib.count(), 5);
        QCOMPARE(lib.classes(), QStringList({"drug", "mineral", "polymer", "solvent"}));
        Filter f;
        f.text = "calc";
        QCOMPARE(int(lib.find(f).size()), 2);
        f = {};
        f.cls = "MINERAL";
        QCOMPARE(int(lib.find(f).size()), 2);
        f = {};
        f.source = Source::Computed;
        QCOMPARE(lib.find(f).at(0).name, QString("Aspirin (computed)"));
        f = {};
        f.laserNm = 532;
        QCOMPARE(int(lib.find(f).size()), 4);       // 532.1, 532 and two without laser
        f.includeUnknownLaser = false;
        QCOMPARE(int(lib.find(f).size()), 2);
        f = {};
        f.spectraOnly = true;
        QCOMPARE(int(lib.find(f).size()), 1);
        f = {};
        f.text = "50%_";                            // LIKE wildcards are escaped
        QCOMPARE(int(lib.find(f).size()), 0);
        f = {};
        f.limit = 2;
        const auto two = lib.find(f, true);
        QCOMPARE(int(two.size()), 2);
        QCOMPARE(two[0].name, QString("Aspirin (computed)"));   // sorted by name
        QCOMPARE(int(two[0].peaks.size()), 1);
        const auto all = lib.find({}, true);
        QCOMPARE(all.back().name, QString("Toluene"));
        for (const auto& a : all)
            if (a.id == id) QCOMPARE(int(a.spectra.size()), 1);

        // delete cascades to spectra and peaks
        lib.remove(id);
        QCOMPARE(lib.count(), 4);
        const QString path = lib.path();
        lib.close();
        QCOMPARE(sqlInt(path, "SELECT COUNT(*) FROM spectra"), 0);
        QCOMPARE(sqlInt(path, "SELECT COUNT(*) FROM peaks WHERE entry_id = " + QString::number(id)), 0);
    }

    void addSpectrum() {
        Library lib;
        lib.open(file("own.sqlite"));
        auto sim = simulator();
        AcquireOptions o;
        o.exposure_s = 0.5;
        Spectrum sp = sim->acquire(o);
        sp.setMeta("sample", "ethanol 96%");
        sp.setMeta("operator", "Ann");
        const qint64 id = lib.addSpectrum(sp);
        auto e = lib.get(id);
        QCOMPARE(e->name, QString("ethanol 96%"));
        QCOMPARE(e->source, Source::Own);
        QCOMPARE(e->licence, QString("own data"));
        QVERIFY(std::abs(e->laserNm - 532.1) < 1);
        QCOMPARE(e->op, QString("Ann"));
        QVERIFY2(e->conditions.contains("exposure 0.5 s"), qPrintable(e->conditions));
        QVERIFY(e->provenance.contains("metadata"));
        QVERIFY(e->provenance.contains("measured"));
        QCOMPARE(int(e->spectra.size()), 1);
        QCOMPARE(e->spectra[0].x, sp.shift);
        QVERIFY(!e->spectra[0].processed);
        QVERIFY(e->peaks.size() >= 5);                     // ethanol: 433, 882, 1052, 1096, 1454, 2876, 2929 ...
        bool c882 = false;
        for (const auto& p : e->peaks) c882 = c882 || std::abs(p.position - 882) < 6;
        QVERIFY(c882);
        // given metadata wins over the spectrum's
        Entry meta;
        meta.name = "EtOH";
        meta.formula = "C2H6O";
        meta.op = "Bo";
        const qint64 id2 = lib.addSpectrum(sp, meta);
        QCOMPARE(lib.get(id2)->name, QString("EtOH"));
        QCOMPARE(lib.get(id2)->op, QString("Bo"));
        fileio::DataSpectrum empty;
        QVERIFY_THROWS_EXCEPTION(Error, lib.addSpectrum(empty));
    }

    void rruff() {
        const QString dir = file("rruff");
        QDir().mkpath(dir);
        const QString p1 = dir + "/Quartz__R040031-3__Raman__532__0__unoriented__Raman_Data_Processed__1234.txt";
        writeText(p1, rruffText(464));
        writeText(dir + "/Calcite__R040070-1__Raman__780__0__unoriented__Raman_Data_RAW__5678.txt",
                  QString(rruffText(1086, 712)).replace("Quartz", "Calcite").replace("SiO_2_", "CaCO_3_")
                      .replace("R040031", "R040070"));
        writeText(dir + "/broken.txt", "##NAMES=Nothing\n##END=\n");
        writeText(dir + "/notes.txt", "some notes\n");
        QVERIFY(isRruffFile(p1));
        QVERIFY(!isRruffFile(dir + "/notes.txt"));
        const RruffSpectrum r = readRruff(p1);
        QCOMPARE(r.name, QString("Quartz"));
        QCOMPARE(r.rruffId, QString("R040031"));
        QCOMPARE(r.formula, QString("SiO2"));
        QCOMPARE(r.locality, QString("Hot Springs, Arkansas, USA"));
        QCOMPARE(r.laserNm, 532.0);
        QVERIFY(r.processed);
        QCOMPARE(int(r.x.size()), 1301);
        QCOMPARE(r.x.front(), 100.0);
        QVERIFY(std::abs(r.y[364] - (1000.0 + 300.0 / (1 + std::pow((464 - 206) / 6.0, 2)) + 10)) < 1e-4);
        QCOMPARE(r.header.front().first, QString("NAMES"));
        QVERIFY_THROWS_EXCEPTION(Error, readRruff(dir + "/broken.txt"));

        const Entry e = entryFromRruff(r);
        QCOMPARE(e.source, Source::Rruff);
        QCOMPARE(e.sourceId, QString("R040031"));
        QVERIFY(e.licence.contains("RRUFF"));
        QCOMPARE(e.cls, QString("mineral"));
        QVERIFY(e.notes.contains("Hot Springs"));
        QCOMPARE(e.provenance.value("url").toString(), QString("rruff.info/quartz/R040031"));
        QVERIFY(e.spectra.at(0).processed);
        bool q464 = false;
        for (const auto& p : e.peaks) q464 = q464 || std::abs(p.position - 464) < 1;
        QVERIFY(q464);

        Library lib;
        lib.open(file("rruff.sqlite"));
        QStringList errors;
        const auto ids = lib.importRruffFolder(dir, &errors);
        QCOMPARE(int(ids.size()), 2);
        QCOMPARE(errors.size(), 2);
        const auto calcite = lib.get(ids[0]);   // sorted by file name: Calcite first
        QCOMPARE(calcite->name, QString("Calcite"));
        QCOMPARE(calcite->formula, QString("CaCO3"));
        QCOMPARE(calcite->laserNm, 780.0);
        QVERIFY(!calcite->spectra[0].processed);
        // importFile recognises RRUFF too
        const auto one = lib.importFile(p1);
        QCOMPARE(lib.get(one.at(0))->source, Source::Rruff);
        QVERIFY_THROWS_EXCEPTION(Error, lib.importRruffFolder(dir + "/nope"));
    }

    void bandLists() {
        const QString p = file("bands.csv");
        writeText(p, "# class: solvent\n"
                     "# source: Smith, J. Raman Spectrosc. (2001)\n"
                     "# licence: factual data\n"
                     "name,bands\n"
                     "Toluene,521;786:s;1003:vs;1030:m;1210:0.2;3057\n"
                     "\"Acetone, dry\",\"787, 1710, 2925\"\n"
                     "# class: mineral\n"
                     "Calcite,156 282 712 1086:s\n");
        const auto lists = readBandList(p);
        QCOMPARE(int(lists.size()), 3);
        QCOMPARE(lists[0].name, QString("Toluene"));
        QCOMPARE(lists[0].cls, QString("solvent"));
        QCOMPARE(lists[0].reference, QString("Smith, J. Raman Spectrosc. (2001)"));
        QCOMPARE(int(lists[0].bands.size()), 6);
        QCOMPARE(lists[0].bands[1].intensity, 1.0);
        QCOMPARE(lists[0].bands[3].intensity, 0.5);
        QCOMPARE(lists[0].bands[4].intensity, 0.2);
        QCOMPARE(lists[0].bands[0].intensity, 0.0);
        QCOMPARE(lists[1].name, QString("Acetone, dry"));
        QCOMPARE(int(lists[1].bands.size()), 3);
        QCOMPARE(lists[2].cls, QString("mineral"));
        QCOMPARE(lists[2].bands.back().position, 1086.0);

        const QString p2 = file("bands2.csv");
        writeBandList(p2, lists);
        const auto back = readBandList(p2);
        QCOMPARE(int(back.size()), 3);
        QCOMPARE(back[1].name, lists[1].name);
        QCOMPARE(back[0].bands[4].intensity, 0.2);
        QCOMPARE(back[2].cls, QString("mineral"));
        QCOMPARE(back[0].licence, QString("factual data"));

        writeText(file("bad.csv"), "Toluene,521;abc\n");
        QVERIFY_THROWS_EXCEPTION(Error, readBandList(file("bad.csv")));

        Library lib;
        lib.open(file("bands.sqlite"));
        const auto ids = lib.importBandList(p);
        QCOMPARE(int(ids.size()), 3);
        const auto t = lib.get(ids[0]);
        QCOMPARE(t->source, Source::Literature);
        QCOMPARE(t->peakCount, 6);
        QCOMPARE(t->spectrumCount, 0);
        QCOMPARE(t->licence, QString("factual data"));
        QVERIFY(t->preferredSpectrum() == nullptr);
        Entry comp;
        comp.source = Source::Computed;
        comp.notes = "B3LYP/6-31G*";
        const auto ids2 = lib.importBandList(p, comp);
        QCOMPARE(lib.get(ids2[0])->source, Source::Computed);
        QCOMPARE(lib.get(ids2[0])->notes, QString("B3LYP/6-31G*"));
        // export of an entry without spectrum: band list
        lib.exportEntry(ids[0], file("toluene-out.csv"));
        QCOMPARE(readBandList(file("toluene-out.csv")).at(0).bands.size(), size_t(6));
    }

    void importExport() {
        Library lib;
        lib.open(file("io.sqlite"));
        Vec x, y;
        bandsSpectrum({{1001, 2000}, {1602, 900}}, x, y, 2.0);
        fileio::DataSpectrum ds;
        ds.name = "PS film";
        ds.x = x;
        ds.y = y;
        ds.setMeta("sample", "PS film");
        ds.setMeta("laser_nm", "785");
        const QString csv = file("ps.csv");
        fileio::writeCsv(csv, ds);
        Entry defaults;
        defaults.cls = "polymer";
        defaults.op = "Cy";
        const auto ids = lib.importFile(csv, defaults);
        QCOMPARE(int(ids.size()), 1);
        auto e = lib.get(ids[0]);
        QCOMPARE(e->name, QString("PS film"));
        QCOMPARE(e->cls, QString("polymer"));
        QCOMPARE(e->op, QString("Cy"));
        QCOMPARE(e->laserNm, 785.0);
        QCOMPARE(e->sourceId, QString("ps.csv"));
        QVERIFY(e->provenance.contains("imported"));
        QCOMPARE(int(e->spectra[0].x.size()), int(x.size()));
        QVERIFY_THROWS_EXCEPTION(Error, lib.importFile(file("nothing.csv")));

        // export JCAMP-DX and CSV, read back with fileio
        e->licence = "CC BY 4.0";
        e->formula = "(C8H8)n";
        lib.update(*e, true);
        lib.exportEntry(ids[0], file("out.jdx"));
        lib.exportEntry(ids[0], file("out.csv"));
        for (const QString& f : {file("out.jdx"), file("out.csv")}) {
            const auto back = fileio::read(f);
            QCOMPARE(int(back.size()), 1);
            QCOMPARE(int(back[0].x.size()), int(x.size()));
            QVERIFY(std::abs(back[0].y[100] - y[100]) < 0.1);
        }
        const auto back = fileio::read(file("out.csv"));
        QCOMPARE(back[0].metaValue("licence"), QString("CC BY 4.0"));
        QCOMPARE(back[0].metaValue("library_source"), QString("Own"));
        QVERIFY_THROWS_EXCEPTION(Error, lib.exportEntry(12345, file("x.csv")));

        // copy to another library
        const QString other = file("copy/other.sqlite");
        QCOMPARE(lib.exportTo(ids, other), 1);
        QVERIFY_THROWS_EXCEPTION(Error, lib.exportTo(ids, lib.path()));
        Library lib2;
        lib2.open(other, OpenMode::ReadOnly);
        const auto copied = lib2.find({}, true);
        QCOMPARE(int(copied.size()), 1);
        QCOMPARE(copied[0].licence, QString("CC BY 4.0"));
        QCOMPARE(copied[0].spectra[0].y, e->spectra[0].y);
        QCOMPARE(copied[0].created, e->created);
        QVERIFY(copied[0].provenance.contains("copied_from"));
    }

    void demo() {
        Library lib;
        lib.open(file("demo.sqlite"));
        createDemo(lib);
        const auto own = lib.find([] {
            Filter f;
            f.source = Source::Own;
            return f;
        }());
        QCOMPARE(int(own.size()), 5);
        for (const auto& e : own) {
            QCOMPARE(e.spectrumCount, 1);
            QVERIFY(e.peakCount > 0);
            QVERIFY(e.licence.contains("MIT"));
        }
        QVERIFY(lib.count() > 20);                 // + standards as literature band lists
        const auto [x, y] = simulatorSpectrum("water");
        QCOMPARE(int(x.size()), 2048);
        QVERIFY(std::is_sorted(x.begin(), x.end()));
        QVERIFY_THROWS_EXCEPTION(Error, simulatorSpectrum("gold"));
    }

    // ---------------------------------------------------------------------------------------- matching
    void hqiBasics() {
        Vec x, y, y2;
        bandsSpectrum({{1001, 2000}, {1602, 900}}, x, y);
        const match::Prepared a = match::prepare(x, y);
        QVERIFY(!a.empty());
        QCOMPARE(a.xFirst(), 150.0);
        QCOMPARE(a.xLast(), 3198.0);                                          // data end at 3199
        QCOMPARE(a.y.size(), size_t(1525));
        QVERIFY(std::abs(match::hqi(a, a) - 1.0) < 1e-12);
        Vec ys = y;
        for (double& v : ys) v = 3 * v + 500;                                  // scale and offset
        QVERIFY(match::hqi(a, match::prepare(x, ys)) > 0.999);
        bandsSpectrum({{700, 2000}, {2200, 900}}, x, y2);
        QVERIFY(match::hqi(a, match::prepare(x, y2)) < 0.1);
        // overlap reported, partial ranges, no overlap
        Vec xa(x.begin(), x.begin() + 600), ya(y.begin(), y.begin() + 600);   // 100..998.5
        double lo = 0, hi = 0;
        match::hqi(a, match::prepare(xa, ya), &lo, &hi);
        QCOMPARE(lo, 150.0);
        QCOMPARE(hi, 998.0);
        match::Preprocess pp;
        pp.xmin = 2000;
        QCOMPARE(match::hqi(a, match::prepare(xa, ya, pp)), 0.0);
        QCOMPARE(match::hqi(Vec{1, 2, 3}, Vec{3, 2, 1}), 0.0);                // anticorrelated
        QCOMPARE(match::hqi(Vec{1, 2, 3}, Vec{2, 4, 6}), 1.0);
        // derivative preprocessing still matches itself
        pp = {};
        pp.derivative = 1;
        pp.smoothWindow = 7;
        const match::Prepared d = match::prepare(x, y, pp);
        QVERIFY(std::abs(match::hqi(d, d) - 1.0) < 1e-12);
    }

    // Issue #4: a library whose peak tables were picked automatically with an older default (classic SNIP up to
    // 0.2.4, nothing recorded; SNIP 4th order in 0.3.0/0.3.1, "snip4") is re-picked once with the current one
    // (arPLS 6); an edited table is kept.
    void upgradePeakTables_data() {
        QTest::addColumn<QString>("method");
        QTest::addColumn<QString>("marker");
        QTest::newRow("<= 0.2.4 (classic SNIP)") << "snip" << "";
        QTest::newRow("0.3.0/0.3.1 (snip4)") << "snip4" << "snip4";
    }
    void upgradePeakTables() {
        QFETCH(QString, method);
        QFETCH(QString, marker);
        auto older = [&method](const Vec& x, const Vec& y) {     // the old library::autoPeaks
            const Vec b = processing::baseline(x, y, method, 5.0);
            Vec yc(y.size());
            for (size_t i = 0; i < y.size(); ++i) yc[i] = y[i] - b[i];
            auto pk = peaks::pick(x, yc, 5.0, 2.0, false, 50.0);
            std::sort(pk.begin(), pk.end(), [](const auto& a, const auto& c) { return a.height > c.height; });
            if (pk.size() > 40) pk.resize(40);
            const double hmax = pk.empty() ? 1.0 : pk.front().height;
            std::vector<PeakEntry> out;
            for (const auto& q : pk) out.push_back({q.position, q.height / hmax, q.width, {}});
            std::sort(out.begin(), out.end(), [](const auto& a, const auto& c) { return a.position < c.position; });
            return out;
        };
        const QString path = file("upgrade-" + method + ".sqlite");
        auto [x, y] = simulatorSpectrum("zinc sulfide");       // fluorescent: the two methods differ
        qint64 autoId = 0, editedId = 0;
        {
            Library lib;
            lib.open(path);
            QCOMPARE(lib.info("peak_baseline"), QStringLiteral("arpls:6"));   // new files are marked
            Entry e;
            e.name = "ZnS old";
            e.spectra.push_back({0, "raw", false, x, y});
            e.peaks = older(x, y);
            QVERIFY(e.peaks.size() > 1);
            autoId = lib.add(e);
            e.name = "ZnS edited";
            e.peaks = {{348.0, 1.0, 10.0, "ZnS LO"}};
            editedId = lib.add(e);
            lib.setInfo("peak_baseline", marker);               // as written by the older version
        }
        Library lib;
        lib.open(path);
        QCOMPARE(lib.info("peak_baseline"), QStringLiteral("arpls:6"));
        const auto now = lib.get(autoId)->peaks;
        const auto want = match::pickPeaks(x, y);
        QCOMPARE(now.size(), want.size());
        for (size_t i = 0; i < now.size(); ++i) QVERIFY(std::abs(now[i].position - want[i].position) < 1e-6);
        const auto edited = lib.get(editedId)->peaks;
        QCOMPARE(int(edited.size()), 1);
        QCOMPARE(edited[0].label, QStringLiteral("ZnS LO"));
    }

    // The shipped reference set: literature band lists with citations; added once (idempotent), recorded in
    // info, and found by peak search.
    void ownReferences() {
        QTemporaryDir dir;
        const auto put = [&](const char* name, const QByteArray& text) {
            QFile f(dir.filePath(name));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(text);
        };
        const auto names = [](Library& l) {
            QStringList n;
            for (const Entry& e : l.find(Filter{})) n << e.name;
            n.sort();
            return n;
        };
        Library lib;
        lib.open(file("own-references.sqlite"));
        QCOMPARE(readOwnReferences(lib, dir.filePath("none")).added, 0);   // no such folder: nothing to do
        put("a.json", R"([{"name":"Alpha","formula":"A","cas":"1-2-3","cls":"test","tags":["t"],"laser_nm":532,"licence":"mine",
 "peaks":[{"position":500,"intensity":1,"width":7,"label":"v1"}],"sources":[{"ref":"R","doi_or_url":"D","covers":"C"}],
 "notes":"N","confidence":"high"},
 {"name":"Beta","peaks":[{"position":600}]},
 {"name":"Gamma","spectrum":{"label":"s","processed":true,"x":[1,2,3],"y":[4,5,6]}}])");
        OwnReferences r = readOwnReferences(lib, dir.path());
        QVERIFY2(r.errors.isEmpty(), qPrintable(r.errors.join('\n')));
        QCOMPARE(r.added, 3);
        auto all = lib.find(Filter{}, true);
        const auto get = [&](const char* n) {
            return *std::find_if(all.begin(), all.end(), [&](const Entry& e) { return e.name == QLatin1String(n); });
        };
        const Entry a = get("Alpha"), g = get("Gamma");
        QCOMPARE(a.formula + a.cas + a.cls + a.licence, QString("A1-2-3testmine"));
        QVERIFY(a.tags.contains("t") && a.notes.contains("R — D (C)") && a.notes.contains("Confidence: high"));
        QCOMPARE(int(a.peaks.size()), 1);
        QCOMPARE(a.peaks[0].width, 7.0);
        QCOMPARE(a.peaks[0].label, QString("v1"));
        QCOMPARE(g.spectra.at(0).y, (Vec{4, 5, 6}));
        QVERIFY(g.licence.isEmpty());

        // unchanged: skipped, a deleted entry stays deleted; the shipped set leaves own entries alone
        lib.remove(g.id);
        QCOMPARE(readOwnReferences(lib, dir.path()).added, 0);
        lib.setInfo("reference_version", "1");
        addReferenceEntries(lib);
        QCOMPARE(lib.count(), referenceCount() + 2);
        QCOMPARE(readOwnReferences(lib, dir.path(), true).added, 3);       // read again on request
        QCOMPARE(lib.count(), referenceCount() + 3);

        // changed: unedited entries are replaced, an edited one stays
        all = lib.find(Filter{}, true);
        Entry edited = get("Alpha");
        edited.notes = "checked";
        edited.modified = {};
        QTRY_VERIFY(QDateTime::currentDateTimeUtc() > edited.created.addMSecs(5));
        lib.update(edited, true);
        put("a.json", R"([{"name":"Alpha","sources":[{"ref":"R","doi_or_url":"D"}],"peaks":[{"position":1}]},{"name":"Delta","peaks":[{"position":2}]}])");
        QCOMPARE(readOwnReferences(lib, dir.path()).added, 1);
        QStringList n = names(lib);
        QCOMPARE(n.count("Alpha"), 1);
        QVERIFY(n.contains("Delta") && !n.contains("Beta") && !n.contains("Gamma"));
        QCOMPARE(lib.get(edited.id)->notes, QString("checked"));

        // files with a fault are named with the line and left out; the others are read
        put("b.json", "[\r\n {\"name\": \"B1\"},\r\n {\"name\": \"B2\" \"x\"}\r\n]");
        put("c.json", "[\n {\"name\": \"C1 [{\"},\n\n {\"formula\": \"X\"}\n]");
        put("d.json", "[\n {\"name\": \"D1\",\n \"spectrum\": {\"x\": [1, 2], \"y\": [1]}}]");
        put("e.json", "[{\"name\": \"E1\", \"peaks\": [{\"position\": 3}]}]");
        r = readOwnReferences(lib, dir.path());
        QCOMPARE(r.added, 1);
        QCOMPARE(int(r.errors.size()), 3);
        QVERIFY2(r.errors[0].startsWith("b.json, line 3: "), qPrintable(r.errors[0]));
        QVERIFY2(r.errors[1].startsWith("c.json, line 4: entry without a name"), qPrintable(r.errors[1]));
        QVERIFY2(r.errors[2].startsWith("d.json, line 2: D1: "), qPrintable(r.errors[2]));
        n = names(lib);
        QVERIFY(n.contains("E1") && !n.contains("B1") && !n.contains("C1 [{") && !n.contains("D1"));
        QFile::remove(dir.filePath("e.json"));                             // file gone: its entries stay
        QCOMPARE(readOwnReferences(lib, dir.path()).added, 0);
        QVERIFY(names(lib).contains("E1"));
    }

    // A shipped entry that is new in an update (here ethylene carbonate) beside an entry of the user's of the same name:
    // never two of them, the user's stays.
    void referenceBesideOwn() {
        const QString ec = "Ethylene carbonate (EC)", emc = "Ethyl methyl carbonate (EMC)";
        const auto count = [](Library& l, const QString& n) {
            int k = 0;
            for (const Entry& e : l.find(Filter{})) k += e.name.compare(n, Qt::CaseInsensitive) == 0;
            return k;
        };
        const auto entry = [](Library& l, const QString& n) {
            for (const Entry& e : l.find(Filter{}, true)) if (e.name.compare(n, Qt::CaseInsensitive) == 0) return e;
            return Entry{};
        };
        const auto shipped = [](const Entry& e) { return e.provenance.contains("reference_key"); };
        const auto before = [&](Library& l, const char* name) {          // as version 12 left it: without these entries
            l.open(file(name));
            addReferenceEntries(l);
            l.remove(entry(l, ec).id);
            l.remove(entry(l, emc).id);
            l.setInfo("reference_version", "12");
        };
        {   // nothing of the user's: they are ordinary solvents
            Library l;
            before(l, "beside-none.sqlite");
            ReferenceUpdate r;
            addReferenceEntries(l, &r);
            QVERIFY(r.leftOut.isEmpty());
            QCOMPARE(l.count(), referenceCount());
            for (const char* n : {"Ethylene carbonate (EC)", "Ethyl methyl carbonate (EMC)", "Diethyl carbonate (DEC)",
                                  "Fluoroethylene carbonate (FEC)", "Vinylene carbonate (VC)", "Propylene carbonate (PC)",
                                  "Dimethyl carbonate (DMC)"}) {
                QCOMPARE(count(l, n), 1);
                const Entry e = entry(l, n);
                QCOMPARE(e.cls, QString("solvent"));
                QVERIFY(e.sourceId.startsWith("https://doi.org/") && !e.peaks.empty());
            }
        }
        {   // the user's own entry (upper and lower case do not count); one that was beside a shipped entry before stays so
            Library l;
            before(l, "beside-own.sqlite");
            for (const char* n : {"ethylene carbonate (EC)", "Toluene"}) {
                Entry e;
                e.name = n;
                e.peaks = {{500, 1, 0, {}}};
                l.add(e);
            }
            ReferenceUpdate r;
            addReferenceEntries(l, &r);
            QCOMPARE(r.leftOut, QStringList{ec});
            QCOMPARE(count(l, ec), 1);
            QVERIFY(!shipped(entry(l, ec)));
            QCOMPARE(count(l, emc), 1);
            QCOMPARE(count(l, "Toluene"), 2);
            QVERIFY(readOwnReferences(l, file("no-folder")).back.isEmpty());
            QCOMPARE(addReferenceEntries(l), 0);
            l.remove(entry(l, ec).id);                                   // gone: the shipped one comes at the next start
            QCOMPARE(readOwnReferences(l, file("no-folder")).back, QStringList{ec});
            QVERIFY(count(l, ec) == 1 && shipped(entry(l, ec)));
            l.remove(entry(l, ec).id);                                   // a shipped entry the user deletes stays away
            QVERIFY(readOwnReferences(l, file("no-folder")).back.isEmpty());
            QCOMPARE(count(l, ec), 0);
        }
        {   // the shipped entry of a former set, edited by the user: stays, once
            Library l;
            before(l, "beside-edited.sqlite");
            Library now;
            now.open(file("beside-now.sqlite"));
            addReferenceEntries(now);
            Entry e = *now.get(entry(now, ec).id);
            e.id = 0;
            e.provenance["reference_key"] = "former:" + ec;
            e.created = QDateTime::currentDateTimeUtc().addSecs(-60);
            Entry edited = *l.get(l.add(e));
            edited.notes = "checked";
            l.update(edited, true);
            addReferenceEntries(l);
            QCOMPARE(count(l, ec), 1);
            QCOMPARE(entry(l, ec).notes, QString("checked"));
        }
        {   // an own reference file: read before the update, with the update, and changed afterwards
            QTemporaryDir dir;
            const auto put = [&](const QByteArray& t) {
                QFile f(dir.filePath("own.json"));
                QVERIFY(f.open(QIODevice::WriteOnly));
                f.write(t);
            };
            const QByteArray both = R"js([{"name":"Ethylene carbonate (EC)","notes":"own","peaks":[{"position":893}]},{"name":"Other","peaks":[{"position":1}]}])js";
            put(both);
            Library l;
            before(l, "beside-file.sqlite");
            readOwnReferences(l, dir.path());
            ReferenceUpdate r;
            addReferenceEntries(l, &r);
            QCOMPARE(r.leftOut, QStringList{ec});
            QVERIFY(count(l, ec) == 1 && entry(l, ec).notes == "own");
            put(R"([{"name":"Other","peaks":[{"position":1}]}])");       // taken out of the file
            QCOMPARE(readOwnReferences(l, dir.path()).back, QStringList{ec});
            QVERIFY(count(l, ec) == 1 && shipped(entry(l, ec)));
            put(both);                                                   // and in again: the shipped one gives way
            const OwnReferences o = readOwnReferences(l, dir.path());
            QCOMPARE(o.instead, QStringList{ec});
            QVERIFY(count(l, ec) == 1 && entry(l, ec).notes == "own");
            QVERIFY(readOwnReferences(l, dir.path(), true).back.isEmpty());
            QCOMPARE(l.count(), referenceCount() + 1);
        }
    }

    // Entries of a set that has been renamed or no longer exists: the unedited go, the edited stay once, without a remark.
    void renamedReferenceSet() {
        Library lib;
        lib.open(file("renamed.sqlite"));
        addReferenceEntries(lib);
        Entry e = *lib.get(std::as_const(lib).find(Filter{}).front().id);
        const QString name = e.name;
        const int before = lib.count();
        lib.remove(e.id);
        e.provenance["reference_key"] = "former:" + name;
        e.created = QDateTime::currentDateTimeUtc().addSecs(-60);
        const qint64 id = lib.add(e);
        Entry edited = *lib.get(id);
        edited.notes = "checked";
        lib.update(edited, true);
        for (const char* n : {"Former A", "Former B"}) {
            Entry f;
            f.name = n;
            f.source = Source::Literature;
            f.provenance["reference_key"] = QStringLiteral("former:") + n;
            f.peaks = {{500, 1, 0, {}}};
            if (n[7] == 'B') f.created = QDateTime::currentDateTimeUtc().addSecs(-60);
            const qint64 fid = lib.add(f);
            if (n[7] == 'B') { f = *lib.get(fid); f.notes = "mine"; lib.update(f, true); }
        }
        lib.setInfo("reference_version", "1");
        ReferenceUpdate r;
        addReferenceEntries(lib, &r);
        QVERIFY(r.removed.isEmpty() && r.kept.isEmpty());
        QStringList names;
        for (const Entry& x : lib.find(Filter{})) names << x.name;
        QCOMPARE(names.count(name), 1);
        QCOMPARE(lib.get(id)->notes, QString("checked"));
        QVERIFY(!names.contains("Former A") && names.contains("Former B"));
        for (const Entry& x : lib.find(Filter{}))
            if (x.name == "Former B") QVERIFY(!x.tags.contains("withdrawn") && lib.get(x.id)->notes == "mine");
        QCOMPARE(lib.count(), before + 1);
    }

    void referenceEntries() {
        Library lib;
        lib.open(file("reference.sqlite"));
        QElapsedTimer clock;
        clock.start();
        const int n = addReferenceEntries(lib);
        qInfo("reference entries: %d in %lld ms", n, clock.elapsed());
        QCOMPARE(n, referenceCount());
        QVERIFY(n >= 30);
        QCOMPARE(addReferenceEntries(lib), 0);
        QCOMPARE(lib.info("reference_version"), QString::number(referenceVersion()));
        Filter f;
        f.text = "HOPG";
        const auto found = lib.find(f, true);
        QCOMPARE(int(found.size()), 1);
        QCOMPARE(found[0].source, Source::Literature);
        QVERIFY(found[0].tags.contains("reference"));
        QVERIFY(found[0].notes.contains("doi.org"));
        // the main bands of anatase find anatase first
        match::Matcher m;
        m.load(lib);
        const std::vector<PeakEntry> q{{144, 1, 0, {}}, {399, 0.2, 0, {}}, {516, 0.2, 0, {}}, {639, 0.3, 0, {}}};
        const auto hits = m.searchPeaks(q, {}, 3);
        QVERIFY(!hits.empty());
        QVERIFY2(hits[0].name.contains("anatase", Qt::CaseInsensitive), qPrintable(hits[0].name));
        // solvents: cyclohexane (ASTM E1840 bands) is found from its strongest lines
        const std::vector<PeakEntry> cy{{801.3, 0.95, 0, {}}, {2852.9, 1, 0, {}}, {2938.3, 0.67, 0, {}},
                                        {1028.3, 0.15, 0, {}}, {1266.4, 0.14, 0, {}}, {1444.4, 0.1, 0, {}}};
        const auto hc = m.searchPeaks(cy, {}, 3);
        QVERIFY(!hc.empty());
        QVERIFY2(hc[0].name.contains("Cyclohexane"), qPrintable(hc[0].name));
        // disordered carbon (D 1382, G 1595, broad, on a sloping background, 405 nm) is found as carbon, and no
        // rubber, cellulose or chitin: their deposited spectra were carbon D and G bands and are left out
        // (SBS too: it was polyethylene)
        {
            for (const char* name : {"Butadiene rubber (BR)", "Cellulose (measured spectrum)", "Chitin",
                                     "SBS (styrene butadiene styrene)"})
                for (const Entry& e : lib.find(Filter{})) QVERIFY2(e.name != QLatin1String(name), name);
            Vec cx, cy2;
            for (int i = 180; i <= 2456; i += 2) {
                const double d = (i - 1382.0) / 95.0, g = (i - 1595.0) / 42.0, p = (i - 949.0) / 6.0;
                cx.push_back(i);
                cy2.push_back(100 + 0.05 * i + 180 / (1 + d * d) + 260 / (1 + g * g) + 60 / (1 + p * p) +
                              4 * std::sin(1.7 * i));
            }
            const auto hcb = m.search(cx, cy2, 2);
            QCOMPARE(int(hcb.size()), 2);
            QVERIFY2(hcb[0].name.contains("Charcoal"), qPrintable(hcb[0].name));
            for (const auto& h : hcb) QVERIFY2(h.formula == "C", qPrintable(h.name));
        }
        // a one-band entry (crystalline silicon, 520 cm-1) takes part in full-spectrum search: its drawn
        // spectrum is wide enough for the minimum overlap
        {
            Vec sx, sy;
            for (int i = 100; i <= 1800; ++i) {
                sx.push_back(i);
                const double d = (i - 520.0) / 2.0;
                sy.push_back(1000.0 / (1 + d * d) + 3 * std::sin(1.7 * i));
            }
            const auto hsi = m.search(sx, sy, 5);
            QStringList names;
            for (const auto& h : hsi) names << h.name;
            QVERIFY2(names.contains("Silicon (crystalline)"), qPrintable(names.join("; ")));
        }
        // measured reference spectra (open data sets): stored with a peak table, and found by full-spectrum
        // search from a noisy copy with a sloping background
        const auto withData = lib.find(Filter{}, true);
        for (const char* name : {"Polypropylene (PP)", "Lithium carbonate (measured spectrum)", "PVDF (measured spectrum)",
                                 "Corundum", "Anatase"}) {
            const auto e = std::find_if(withData.begin(), withData.end(), [&](const Entry& x) { return x.name == name; });
            QVERIFY2(e != withData.end(), name);
            QVERIFY(!e->spectra.empty() && e->spectra[0].x.size() > 300);
            QVERIFY(e->peakCount > 3 || e->peaks.size() > 3);
            Vec y = e->spectra[0].y;
            for (std::size_t i = 0; i < y.size(); ++i)
                y[i] = 1000 * y[i] + 0.2 * e->spectra[0].x[i] + 15 * std::sin(1.7 * i);
            const auto hs = m.search(e->spectra[0].x, y, 3);
            QVERIFY(!hs.empty());
            QVERIFY2(hs[0].name == name, qPrintable(hs[0].name));
        }
        // band-list entries take part in full-spectrum search (drawn with the width of the query's peaks): the
        // simulator's spectra (recorded on the Cora at 532 nm, plus noise) find their literature band lists with
        // both methods
        auto sim = simulator();
        const QList<QPair<QString, QString>> samples{{"ethanol", "Ethanol"}, {"chloroform", "Chloroform"},
                                                     {"carbon tetrachloride", "Carbon tetrachloride"},
                                                     {"water", "Water (liquid H2O)"}, {"zinc sulfide", "Zinc sulfide (sphalerite, ZnS)"}};
        for (const auto& [sample, expected] : samples) {
            sim->setSample(sample);
            AcquireOptions o;
            o.exposure_s = 0.5;
            const Spectrum sp = sim->acquire(o);
            const auto hb = m.search(sp.shift, sp.intensity, 10);
            QStringList names;
            for (const auto& h : hb) names << QString("%1 %2").arg(h.name).arg(h.score, 0, 'f', 3);
            qInfo("%s (band width %.1f): %s", qPrintable(sample), m.bandWidth(), qPrintable(names.join("; ")));
            if (expected == "-") continue;   // not in the reference set
            QVERIFY(!hb.empty());
            QVERIFY2(hb[0].name == expected && hb[0].bandList, qPrintable(names.join("; ")));
            const auto hp = m.searchPeaks(sp.shift, sp.intensity, {}, 10);
            names.clear();
            for (const auto& h : hp) names << QString("%1 %2").arg(h.name).arg(h.score, 0, 'f', 3);
            qInfo("%s, peaks: %s", qPrintable(sample), qPrintable(names.join("; ")));
            // water (one broad band) and fluorescent ZnS (background bumps picked as peaks, TO band distorted) are
            // cases for full-spectrum search
            if (sample == "water" || sample == "zinc sulfide") continue;
            QVERIFY2(!hp.empty() && hp[0].name == expected, qPrintable(names.join("; ")));
        }
        // real spectra measured on the Cora (532 nm, 2026-11-24): polystyrene (the verification standard; not the
        // mislabelled ROD "cobalt oxide", which is a polystyrene spectrum) and ethanol
        for (const auto& [f, want] : {std::pair{"polystyrene.csv", "polystyrene"}, {"ethanol.csv", "ethanol"}}) {
            const auto real = fileio::read(QStringLiteral(GOLDEN_DIR "/cora/") + f);
            QVERIFY(!real.empty());
            const auto hr = m.search(real[0].x, real[0].y, 3);
            QStringList names;
            for (const auto& h : hr) names << QString("%1 %2").arg(h.name).arg(h.score, 0, 'f', 3);
            qInfo("%s: %s", f, qPrintable(names.join("; ")));
            QVERIFY2(!hr.empty() && hr[0].name.toLower().contains(want), qPrintable(names.join("; ")));
        }
        // a library from an older reference set: unedited entries are renewed, retired ones removed, edited ones and
        // the user's own entries kept
        Library old;
        old.open(file("reference-old.sqlite"));
        addReferenceEntries(old);
        auto all = old.find(Filter{}, false);
        old.remove(std::find_if(all.begin(), all.end(), [](const Entry& e) { return e.name == "Benzene"; })->id);
        Entry edited = *std::find_if(all.begin(), all.end(), [](const Entry& e) { return e.name == "Ethanol"; });
        edited.notes = "checked on our Cora";
        QTest::qWait(5);
        old.update(edited, true);
        Entry retired;
        retired.name = "Retired entry";
        retired.source = Source::Literature;
        retired.provenance["reference_key"] = "rod:Retired entry";
        retired.peaks = {{500, 1, 0, {}}};
        old.add(retired);
        Entry own;
        own.name = "My sample";
        own.peaks = {{600, 1, 0, {}}};
        old.add(own);
        old.setInfo("reference_version", "1");
        addReferenceEntries(old);
        all = old.find(Filter{}, false);
        auto count = [&](const QString& n) {
            return std::count_if(all.begin(), all.end(), [&](const Entry& e) { return e.name == n; });
        };
        QCOMPARE(int(all.size()), referenceCount() + 1);   // + "My sample"; Benzene back, the retired one gone
        QCOMPARE(count("Benzene"), 1);
        QCOMPARE(count("Retired entry"), 0);
        QCOMPARE(count("My sample"), 1);
        QCOMPARE(count("Ethanol"), 1);
        QCOMPARE(std::find_if(all.begin(), all.end(), [](const Entry& e) { return e.name == "Ethanol"; })->notes,
                 QString("checked on our Cora"));
        QCOMPARE(addReferenceEntries(old), 0);   // up to date: nothing to do
        // spectra withdrawn since: gone from an old library if unedited, marked (and not blocking the replacement) if
        // the user edited them; an own spectrum under the same key is left alone
        {
            const QString pet = "Poly(ethylene terephthalate) (PET, measured spectrum)";
            Library was;
            was.open(file("reference-withdrawn.sqlite"));
            auto put = [&](const QString& name, const QString& label) {
                Entry e;
                e.name = name;
                e.source = Source::Literature;
                e.provenance["reference_key"] = "polymers:" + name;
                SpectrumData s;
                s.label = label;
                for (int i = 0; i < 100; ++i) {
                    s.x.push_back(200 + 10 * i);
                    s.y.push_back(i % 7);
                }
                e.spectra.push_back(s);
                return was.add(e);
            };
            auto edit = [&](qint64 id) {
                QTest::qWait(5);
                Entry e = *was.get(id);
                e.notes = "my note";
                was.update(e, true);
            };
            put("Poly(lactic acid) (PLA)", "OSF PLAS171 (532 nm)");
            const qint64 pc = put("Polycarbonate (PC)", "OSF PLAS236 (532 nm)"), oldPet = put(pet, "OSF PLAS115 (532 nm)"),
                         own = put("Poly(vinyl alcohol) (PVA)", "our film");
            for (qint64 id : {pc, oldPet, own}) edit(id);
            was.setInfo("reference_version", "9");
            // before the update, and in a library that cannot be updated, the wrong spectra are not searched either
            match::Matcher before;
            before.load(was);
            QCOMPARE(int(before.size()), 1);                 // "our film"
            // a failure half way (here: one insert refused) leaves the library as it was
            const auto sql = [&](const QString& s) {
                {
                    QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "trigger");
                    db.setDatabaseName(file("reference-withdrawn.sqlite"));
                    QVERIFY(db.open());
                    QSqlQuery q(db);
                    QVERIFY2(q.exec(s), qPrintable(q.lastError().text()));
                }
                QSqlDatabase::removeDatabase("trigger");
            };
            sql("CREATE TRIGGER full BEFORE INSERT ON entries WHEN NEW.name = 'Benzene' BEGIN SELECT RAISE(ABORT, 'disk full'); END");
            QVERIFY_THROWS_EXCEPTION(Error, addReferenceEntries(was));
            QCOMPARE(was.count(), 4);
            QCOMPARE(was.info("reference_version"), QString("9"));
            QCOMPARE(was.get(pc)->notes, QString("my note"));
            sql("DROP TRIGGER full");
            ReferenceUpdate report;
            QCOMPARE(addReferenceEntries(was, &report), referenceCount());
            QCOMPARE(report.removed, QStringList{"Poly(lactic acid) (PLA)"});
            QCOMPARE(report.kept.size(), 2);
            QCOMPARE(was.count(), referenceCount() + 3);
            for (qint64 id : {pc, oldPet}) {
                const Entry e = *was.get(id);
                QVERIFY(e.tags.contains("withdrawn"));
                QVERIFY(e.notes.startsWith("Withdrawn reference: ") && e.notes.endsWith("my note"));
                QCOMPARE(int(e.spectra.size()), 1);
            }
            match::Matcher wm;   // marked entries are not searched
            wm.load(was);
            Filter own3;
            own3.text = "my note";
            const int shown = int(was.find(own3).size());
            match::Matcher wo;
            wo.load(was, own3);
            QCOMPARE(shown, 3);
            QCOMPARE(int(wo.size()), 1);
            QCOMPARE(was.get(own)->notes, QString("my note"));
            QVERIFY(!was.get(own)->tags.contains("withdrawn"));
            QCOMPARE(addReferenceEntries(was), 0);
            QCOMPARE(was.get(pc)->notes.count("Withdrawn"), 1);
            // an own spectrum added to such an entry is searched, with its own bands; the wrong one is not
            Entry both = *was.get(pc);
            SpectrumData mine;
            mine.label = "our PC sheet";
            for (int i = 0; i < 600; ++i) {
                const double u = (200 + 3.0 * i - 889) / 8;
                mine.x.push_back(200 + 3.0 * i);
                mine.y.push_back(1000 * std::exp(-u * u) + i % 3);
            }
            both.spectra.push_back(mine);
            both.peaks = {{1615, 1, 10, {}}};
            was.update(both);
            const auto hits = [&] {
                match::Matcher m;
                m.load(was);
                return m.search(mine.x, mine.y, 1);
            }();
            QVERIFY(!hits.empty() && hits[0].id == pc && hits[0].score > 0.99);
            // unedited by its dates, but with a second spectrum: not the shipped entry any more, stays
            Entry extra;
            extra.name = "Chitin";
            extra.source = Source::Literature;
            extra.provenance["reference_key"] = "polymers:Chitin";
            extra.spectra = {mine, mine};
            extra.spectra[0].label = "OSF BIOL022 (532 nm)";
            const qint64 chitin = was.add(extra);
            was.setInfo("reference_version", "9");
            addReferenceEntries(was);
            QVERIFY(was.get(chitin) && was.get(chitin)->spectra.size() == 2);
            QVERIFY(was.get(pc) && was.get(pc)->spectra.size() == 2);
            // a library of a newer version is left alone
            was.setInfo("reference_version", QString::number(referenceVersion() + 1));
            QVERIFY_THROWS_EXCEPTION(Error, addReferenceEntries(was));
            QCOMPARE(was.info("reference_version").toInt(), referenceVersion() + 1);
        }
    }

    // Every shipped spectrum is what its name says, as far as this can be tested: only carbons have the pair D and G
    // as their two strongest bands, and well-known materials have their main bands where the literature has them.
    void referenceBands() {
        Library lib;
        lib.open(file("reference-bands.sqlite"));
        addReferenceEntries(lib);
        const auto all = lib.find(Filter{}, true);
        for (const Entry& e : all) {
            QVERIFY2(!e.spectra.empty() || !e.peaks.empty() || e.name == "Lithium fluoride", qPrintable(e.name));
            if (e.spectra.empty() || e.formula == "C") continue;
            auto p = e.peaks;
            std::sort(p.begin(), p.end(), [](const PeakEntry& a, const PeakEntry& b) { return a.intensity > b.intensity; });
            if (p.size() < 2) continue;
            const double lo = std::min(p[0].position, p[1].position), hi = std::max(p[0].position, p[1].position);
            QVERIFY2(!(lo >= 1330 && lo <= 1370 && hi >= 1570 && hi <= 1610), qPrintable(e.name + " shows carbon D and G"));
        }
        // bands and tolerance (cm-1); sources in resources/reference/README.md
        const std::vector<std::pair<QString, std::vector<double>>> bands = {
            {"PEEK", {1146, 1595}}, {"Polytetrafluoroethylene", {291, 385, 733, 1381}}, {"ABS", {1001, 2237}},
            {"Polycaprolactone", {1110, 1724, 2919}}, {"Poly(methyl methacrylate)", {813, 1725, 2950}},
            {"Poly(ethylene terephthalate) (PET, measured", {1287, 1614, 1725}}, {"PVDF (measured", {797}},
            {"Expanded polystyrene", {1001, 1602, 3054}}, {"Polyethylene (PE)", {1062, 1130, 1295, 1440}},
            {"Lithium carbonate (measured", {1090}}};
        for (const auto& [name, want] : bands) {
            const auto it = std::find_if(all.begin(), all.end(), [n = name](const Entry& e) {
                return e.name.startsWith(n) && !e.spectra.empty();
            });
            QVERIFY2(it != all.end(), qPrintable(name));
            for (double w : want)
                QVERIFY2(std::any_of(it->peaks.begin(), it->peaks.end(),
                                     [w](const PeakEntry& p) { return std::abs(p.position - w) <= 8; }),
                         qPrintable(QString("%1: no band at %2").arg(name).arg(w)));
        }
    }

    // The remark beside the hits: only for carbon, also with another compound beside it, never for the shipped spectra
    // of other materials.
    void carbonRemark() {
        Library lib;
        lib.open(file("carbon-remark.sqlite"));
        addReferenceEntries(lib);
        for (const Entry& e : lib.find(Filter{}, true))
            if (const SpectrumData* s = e.preferredSpectrum(); s && e.formula != "C")
                QVERIFY2(!match::carbonDominates(s->x, s->y), qPrintable(e.name));
        const auto make = [](double d, double g, double gw, double other, unsigned seed) {
            std::pair<Vec, Vec> out;
            auto lor = [](double x, double p, double w) { return 1 / (1 + std::pow((x - p) / (w / 2), 2)); };
            for (double x = 100; x < 3200; x += 2) {
                seed = seed * 1103515245u + 12345u;
                const double noise = double((seed >> 16) & 0x7fff) / 32768.0 - 0.5;
                out.first.push_back(x);
                out.second.push_back(500 + 0.05 * x + d * lor(x, 1348, gw * 2) + g * lor(x, 1585, gw) +
                                     other * lor(x, 950, 12) + 20 * noise);
            }
            return out;
        };
        const auto test = [&](const std::pair<Vec, Vec>& s) { return match::carbonDominates(s.first, s.second); };
        QVERIFY(test(make(950, 1000, 80, 0, 1)));      // carbon black
        QVERIFY(test(make(950, 1000, 80, 150, 2)));    // with another compound beside it
        QVERIFY(test(make(200, 1000, 25, 0, 3)));      // graphite
        QVERIFY(!test(make(300, 300, 80, 1500, 4)));   // the other compound stronger
        QVERIFY(!test(make(0, 0, 80, 0, 5)));          // noise
    }

    void searchFluorescent() {
        Library lib;
        lib.open(file("fluor.sqlite"));
        createDemo(lib);
        match::Matcher m;
        QCOMPARE(m.preprocess().baseline, QStringLiteral("arpls"));
        m.load(lib);
        auto sim = simulator();
        for (const QString& sample : {QStringLiteral("carbon tetrachloride"), QStringLiteral("chloroform"),
                                      QStringLiteral("ethanol"), QStringLiteral("water")}) {
            sim->setSample(sample);
            AcquireOptions o;
            o.exposure_s = 0.5;
            const Spectrum sp = sim->acquire(o);
            Vec y = sp.intensity;
            const double amp = *std::max_element(y.begin(), y.end());
            for (size_t i = 0; i < y.size(); ++i) {
                const double u = (sp.shift[i] - 1800) / 1300;
                y[i] += amp * std::exp(-u * u);
            }
            const auto hits = m.search(sp.shift, y, 5);
            QVERIFY2(hits[0].name.toLower() == sample,
                     qPrintable(QString("%1 matched as %2 (%3)").arg(sample, hits[0].name).arg(hits[0].score)));
            QVERIFY2(hits[0].score > 0.8, qPrintable(QString("%1: HQI %2").arg(sample).arg(hits[0].score)));
        }
    }

    void searchSimulator() {
        Library lib;
        lib.open(file("match.sqlite"));
        createDemo(lib);
        match::Matcher m;
        m.load(lib);
        QVERIFY(m.size() > 20);
        auto sim = simulator();
        for (const QString& sample : sim->sampleNames()) {
            if (sample.startsWith(QStringLiteral("reaction:")) || sample.startsWith(QStringLiteral("demo:")))
                continue;                                                    // mixtures, not library entries
            // the stored spectrum itself
            const auto [x, y] = simulatorSpectrum(sample);
            auto hits = m.search(x, y, 5);
            QVERIFY(!hits.empty());
            QCOMPARE(hits[0].name.toLower(), sample);
            QVERIFY(hits[0].score > 0.9999);
            QCOMPARE(int(hits.size()), 5);           // only entries with spectra (5 demo spectra)
            // a fresh noisy measurement of the same sample
            sim->setSample(sample);
            AcquireOptions o;
            o.exposure_s = 0.5;
            const Spectrum sp = sim->acquire(o);
            hits = m.search(sp.shift, sp.intensity, 5);
            QCOMPARE(hits[0].name.toLower(), sample);
            // arPLS 6 (default) follows broad bands a little, so noisy water/ZnS score ~0.9, still far ahead
            QVERIFY2(hits[0].score > 0.8, qPrintable(QString("%1: HQI %2").arg(sample).arg(hits[0].score)));
            QVERIFY2(hits[1].score < hits[0].score - 0.1,
                     qPrintable(QString("%1: runner-up %2 %3").arg(sample, hits[1].name).arg(hits[1].score)));
            QVERIFY(hits[0].licence.contains("MIT"));
            QVERIFY(hits[0].hi - hits[0].lo > 2500);
        }
        // in-memory filters
        const auto [x, y] = simulatorSpectrum("ethanol");
        Filter f;
        f.cls = "inorganic";
        auto hits = m.search(x, y, 5, f);
        QCOMPARE(int(hits.size()), 1);
        QCOMPARE(hits[0].name, QString("Zinc sulfide"));
        f = {};
        f.laserNm = 785;
        f.includeUnknownLaser = false;
        QVERIFY(m.search(x, y, 5, f).empty());
        f = {};
        f.source = Source::Rruff;
        QVERIFY(m.search(x, y, 5, f).empty());
        // derivative preprocessing ranks the same
        match::Preprocess pp;
        pp.derivative = 1;
        pp.smoothWindow = 9;
        m.setPreprocess(pp);
        sim->setSample("chloroform");
        const Spectrum sp = sim->acquire(AcquireOptions{});
        hits = m.search(sp.shift, sp.intensity, 3);
        QCOMPARE(hits[0].name, QString("Chloroform"));
        QVERIFY(m.prepared(hits[0].id) != nullptr);
        QVERIFY(m.prepared(-1) == nullptr);
    }

    void peakMatching() {
        using library::PeakEntry;
        const std::vector<PeakEntry> ref = {{459, 1, 0, {}}, {314, 0.4, 0, {}}, {218, 0.3, 0, {}}, {790, 0.1, 0, {}}};
        auto s = match::peakScore(ref, ref, 8);
        QCOMPARE(s.score, 1.0);
        QCOMPARE(s.matched, 4);
        std::vector<PeakEntry> shifted = ref;
        for (auto& p : shifted) p.position += 4;
        QVERIFY(std::abs(match::peakScore(shifted, ref, 8).score - 0.75) < 1e-12);
        for (auto& p : shifted) p.position += 10;
        QCOMPARE(match::peakScore(shifted, ref, 8).score, 0.0);
        QCOMPARE(match::peakScore({}, ref, 8).score, 0.0);
        // one-to-one: two query peaks close to one library peak count once
        s = match::peakScore({{459, 1, 0, {}}, {461, 1, 0, {}}}, {{460, 1, 0, {}}}, 8);
        QCOMPARE(s.matched, 1);
        QVERIFY(std::abs(s.score - std::sqrt(0.5 * (1 - 0.5 / 8)) * std::sqrt(1 - 0.5 / 8)) < 1e-12);
        // library peaks outside the query range do not count
        s = match::peakScore({{459, 1, 0, {}}}, ref, 8, 400, 600);
        QCOMPARE(s.libraryPeaks, 1);
        QCOMPARE(s.score, 1.0);

        Library lib;
        lib.open(file("peaks.sqlite"));
        createDemo(lib);
        match::Matcher m;
        m.load(lib);
        auto sim = simulator();
        for (const QString& sample : {QString("carbon tetrachloride"), QString("ethanol"), QString("chloroform")}) {
            sim->setSample(sample);
            AcquireOptions o;
            o.exposure_s = 1;
            const Spectrum sp = sim->acquire(o);
            auto hits = m.searchPeaks(sp.shift, sp.intensity, {}, 5);
            QVERIFY(!hits.empty());
            QVERIFY2(hits[0].name.toLower() == sample, qPrintable(sample + " -> " + hits[0].name));
            QVERIFY(hits[0].matched >= 3);
            QVERIFY(hits[0].score > 0.6);
            // the literature band lists alone also find it
            Filter lit;
            lit.source = Source::Literature;
            hits = m.searchPeaks(sp.shift, sp.intensity, {}, 3, lit);
            QVERIFY2(hits[0].name.toLower() == sample, qPrintable(sample + " (literature) -> " + hits[0].name));
        }
    }

    void nnls() {
        std::mt19937 rng(3);
        std::uniform_real_distribution<double> u(0, 1);
        Eigen::MatrixXd A(50, 4);
        for (int i = 0; i < 50; ++i)
            for (int j = 0; j < 4; ++j) A(i, j) = u(rng);
        Eigen::VectorXd c(4);
        c << 0.5, 0.0, 2.0, 1.25;
        Eigen::VectorXd x = match::nnls(A, A * c);
        QVERIFY((x - c).norm() < 1e-9);
        // unconstrained solution has a negative coefficient: NNLS satisfies the KKT conditions
        Eigen::VectorXd c2(4);
        c2 << 1.0, -0.8, 0.5, 0.3;
        Eigen::VectorXd b = A * c2;
        x = match::nnls(A, b);
        QVERIFY(x.minCoeff() >= 0);
        const Eigen::VectorXd w = A.transpose() * (b - A * x);
        for (int j = 0; j < 4; ++j) {
            if (x(j) > 0) QVERIFY(std::abs(w(j)) < 1e-9);
            else QVERIFY(w(j) <= 1e-9);
        }
        // compare with brute force over all active sets
        double best = 1e300;
        for (int mask = 1; mask < 16; ++mask) {
            std::vector<int> cols;
            for (int j = 0; j < 4; ++j)
                if (mask & (1 << j)) cols.push_back(j);
            Eigen::MatrixXd As(50, Eigen::Index(cols.size()));
            for (size_t k = 0; k < cols.size(); ++k) As.col(Eigen::Index(k)) = A.col(cols[k]);
            const Eigen::VectorXd s = As.colPivHouseholderQr().solve(b);
            if (s.minCoeff() < 0) continue;
            best = std::min(best, (As * s - b).norm());
        }
        QVERIFY(std::abs((A * x - b).norm() - best) < 1e-9);
        QCOMPARE(match::nnls(A, -A * c).norm(), 0.0);      // all-negative target: zero
        QCOMPARE(match::nnls(Eigen::MatrixXd(0, 0), Eigen::VectorXd()).size(), Eigen::Index(0));
    }

    void mixture() {
        Library lib;
        lib.open(file("mix.sqlite"));
        createDemo(lib, false);
        match::Matcher m;
        m.load(lib);
        // 60 % ethanol + 40 % carbon tetrachloride, in units of the unit-norm prepared references
        const auto [x, ye] = simulatorSpectrum("ethanol");
        const auto [x2, yc] = simulatorSpectrum("carbon tetrachloride");
        QCOMPARE(x, x2);
        auto norm = [](const Vec& v) {
            double s = 0;
            for (double a : v) s += a * a;
            return std::sqrt(s);
        };
        const double ne = norm(match::prepare(x, ye).y), nc = norm(match::prepare(x, yc).y);
        std::mt19937 rng(11);
        std::normal_distribution<double> nd(0, 1);
        Vec y(x.size());
        double ymax = 0;
        for (size_t i = 0; i < x.size(); ++i) {
            y[i] = 0.6 * ye[i] / ne + 0.4 * yc[i] / nc;
            ymax = std::max(ymax, y[i]);
        }
        for (double& v : y) v += 0.01 * ymax * nd(rng);

        qint64 idE = 0, idC = 0;
        for (const auto& e : lib.find()) {
            if (e.name == "Ethanol") idE = e.id;
            if (e.name == "Carbon tetrachloride") idC = e.id;
        }
        QVERIFY(idE > 0 && idC > 0);
        const match::Mixture fit = m.fitMixture(x, y, {idC, idE});
        QCOMPARE(fit.components[0].id, idE);
        QVERIFY2(std::abs(fit.components[0].fraction - 0.6) < 0.03, qPrintable(QString::number(fit.components[0].fraction)));
        QVERIFY(std::abs(fit.components[1].fraction - 0.4) < 0.03);
        QVERIFY(fit.hqi > 0.98);
        QCOMPARE(fit.parts.size(), size_t(2));
        QCOMPARE(fit.x.size(), fit.fit.size());

        const auto mixes = m.searchMixtures(x, y, 5, 3, 5);
        QVERIFY(!mixes.empty());
        const match::Mixture& best = mixes[0];
        QCOMPARE(int(best.components.size()), 2);
        QCOMPARE(best.components[0].name, QString("Ethanol"));
        QCOMPARE(best.components[1].name, QString("Carbon tetrachloride"));
        QVERIFY(std::abs(best.components[0].fraction - 0.6) < 0.03);
        QVERIFY(best.hqi > mixes.back().hqi - 1e-12);
        // a pure spectrum stays a single component
        const auto pure = m.searchMixtures(x, ye, 5, 3, 3);
        QCOMPARE(int(pure[0].components.size()), 1);
        QCOMPARE(pure[0].components[0].name, QString("Ethanol"));
        QVERIFY_THROWS_EXCEPTION(Error, m.fitMixture(x, y, {424242}));
    }
};

QTEST_GUILESS_MAIN(TestLibrary)
#include "test_library.moc"
