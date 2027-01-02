// The user list (as in LibreIR): names that look alike, duplicates, rename, retire, merge (folders move), and the
// one-time import of the old Who measures names.
#include "core/usage.h"
#include "core/users.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace lr;

static void touch(const QString& path, const QByteArray& data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(data);
}

class TestUsers : public QObject {
    Q_OBJECT
private slots:
    void slugsAndKeys() {
        QCOMPARE(slugify("Björn Lind"), QString("bjorn-lind"));
        QCOMPARE(slugify("C. André Ohlin"), QString("c-andre-ohlin"));
        QCOMPARE(slugify("  Søren  Æbelø "), QString("soren-aebelo"));
        QCOMPARE(nameKey("Chen  Wei"), QString("chen wei"));
    }

    void lookAlike() {
        QVERIFY(namesLookAlike("andy", "Andy"));
        QVERIFY(namesLookAlike("Andy", "C. André Ohlin"));       // a shared start: and-
        QVERIFY(namesLookAlike("CA Ohlin", "C. André Ohlin"));   // the surname
        QVERIFY(namesLookAlike("CAO", "C. André Ohlin"));        // initials
        QVERIFY(namesLookAlike("Bjorn Lind", "Björn Lind"));     // accents
        QVERIFY(namesLookAlike("AnnaBerg", "Anna Berg"));
        QVERIFY(namesLookAlike("Ana Berg", "Anna Berg"));        // a typo
        QVERIFY(!namesLookAlike("Anna Berg", "Chen Wei"));
        QVERIFY(!namesLookAlike("Guest", "Chen Wei"));
        QVERIFY(!namesLookAlike("Li", "Wu"));
    }

    void addAndRefuse() {
        QTemporaryDir dir;
        UserStore s(dir.path());
        QVERIFY(s.load());
        QCOMPARE(s.users().size(), 1);   // Guest
        User u;
        QString e;
        QVERIFY(s.add("C. André Ohlin", "Ohlin group", &u, &e));
        QCOMPARE(u.slug, QString("c-andre-ohlin"));
        QVERIFY(!s.add("c. andré ohlin", "", nullptr, &e));        // exact, any case
        QVERIFY(e.contains("C. André Ohlin"));
        QVERIFY(!s.add("C Andre Ohlin", "", nullptr, &e));         // the same folder
        QVERIFY(!s.add("Logs", "", nullptr, &e));                  // reserved folder names
        QVERIFY(!s.add("2026-12-01", "", nullptr, &e));            // a day folder of the old layout
        QVERIFY(!s.add("  ", "", nullptr, &e));
        QCOMPARE(s.similar("Andy").size(), 1);
        QCOMPARE(s.similar("CA Ohlin").first().name, QString("C. André Ohlin"));
        QVERIFY(s.similar("Chen Wei").isEmpty());
        // saved and read back
        UserStore s2(dir.path());
        QVERIFY(s2.load());
        QCOMPARE(s2.users().size(), 2);
        QCOMPARE(s2.findByName("c. andré ohlin")->group, QString("Ohlin group"));
        QCOMPARE(s2.groups(), QStringList({"Ohlin group", "visitor"}));
    }

    void renameRetire() {
        QTemporaryDir dir;
        UserStore s(dir.path());
        s.load();
        QString e;
        QVERIFY(s.add("Anna Berg", "Ohlin group", nullptr, &e));
        QVERIFY(s.add("Chen Wei", "Ohlin group", nullptr, &e));
        QVERIFY(!s.rename("anna-berg", "chen wei", &e));
        QVERIFY(s.rename("anna-berg", "Anna Berg-Lind", &e));
        QCOMPARE(s.find("anna-berg")->name, QString("Anna Berg-Lind"));   // the folder keeps its name
        QVERIFY(s.find("anna-berg")->aliases.contains("Anna Berg"));
        QCOMPARE(s.similar("Anna Berg").size(), 1);   // the old name is still recognised
        QVERIFY(s.setGroup("chen-wei", "Materials", &e));
        QVERIFY(s.setRetired("chen-wei", true, &e));
        QCOMPARE(s.active().size(), 2);   // Anna and Guest
    }

    void merge() {
        QTemporaryDir dir;
        UserStore s(dir.path());
        s.load();
        QString e;
        QVERIFY(s.add("C. André Ohlin", "Ohlin group", nullptr, &e));
        QVERIFY(s.add("Andy", "", nullptr, &e));
        const QString a = s.folder("andy"), c = s.folder("c-andre-ohlin");
        touch(a + "/2026-12-03/film_001.csv", "andy");
        touch(a + "/2026-12-03/film_002.csv", "andy2");
        touch(a + "/2026-12-03/log.csv", "time,name\nt1,film_001\nt2,film_002\n");
        touch(c + "/2026-12-03/film_001.csv", "andre");
        touch(c + "/2026-12-03/log.csv", "time,name\nt0,film_001\n");
        QVERIFY2(s.merge("andy", "c-andre-ohlin", &e), qPrintable(e));
        QVERIFY(!QDir(a).exists());
        QVERIFY(QFile::exists(c + "/2026-12-03/film_002.csv"));
        QVERIFY(QFile::exists(c + "/2026-12-03/film_001_andy.csv"));   // the clash kept apart
        QFile f(c + "/2026-12-03/film_001.csv");
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), QByteArray("andre"));
        QFile log(c + "/2026-12-03/log.csv");   // day logs joined
        QVERIFY(log.open(QIODevice::ReadOnly));
        QCOMPARE(log.readAll(), QByteArray("time,name\nt0,film_001\nt1,film_001\nt2,film_002\n"));
        QVERIFY(!s.find("andy"));
        QVERIFY(s.find("c-andre-ohlin")->aliases.contains("Andy"));
        UserStore s2(dir.path());
        s2.load();
        QCOMPARE(s2.users().size(), 2);   // Guest and André
        QVERIFY(!s2.merge("guest", "guest", &e));
    }

    void importOperators() {
        QTemporaryDir dir;
        UserStore s(dir.path());
        QString e;
        // the old list: Guest, two people, a duplicate in another case, an empty line
        QCOMPARE(s.importOperators({"Guest", "Anna Berg", "anna berg", "Chen Wei", " "}, &e), 2);
        QVERIFY(QFile::exists(s.file()));
        QCOMPARE(s.users().size(), 3);
        QCOMPARE(s.find("chen-wei")->name, QString("Chen Wei"));
        // only once: a list that exists is left alone
        UserStore s2(dir.path());
        QCOMPARE(s2.importOperators({"Someone Else"}, &e), 0);
        QVERIFY(s2.load());
        QVERIFY(!s2.findByName("Someone Else"));
    }

    // the usage table keeps commas, quotes and line breaks in names and notes, and updates a row by its log
    void usageCsvRoundTrip() {
        QTemporaryDir d;
        lr::UsageRow r;
        r.start = QDateTime(QDate(2026, 12, 14), QTime(9, 0, 0));
        r.end = r.start.addSecs(3600);
        r.user = QStringLiteral("Lind, \"Björn\"");
        r.slug = QStringLiteral("bjorn-lind");
        r.problems = {QStringLiteral("laser off,\nthen on")};
        r.spectra = 3;
        r.log = QStringLiteral("a.jsonl");
        QVERIFY(lr::usage::upsert(d.path(), r));
        r.spectra = 4;
        QVERIFY(lr::usage::upsert(d.path(), r));
        const QVector<lr::UsageRow> rows = lr::usage::read(d.path());
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows[0].user, r.user);
        QCOMPARE(rows[0].spectra, 4);
        QCOMPARE(rows[0].problems, QStringList{QStringLiteral("laser off, then on")});
        QCOMPARE(rows[0].minutes(), 60);
        QCOMPARE(rows[0].level(), 1);
    }
    void usageLogSemicolons() {   // saved again by a spreadsheet: ';', Windows-1252, dates with a space; read, and the next row added
        QTemporaryDir tmp;
        QDir().mkpath(lr::usage::logsDir(tmp.path()));
        QFile f(lr::usage::csvFile(tmp.path()));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("start;end;user;folder;group;errors;ended;log\r\n"
                "2027-01-02 09:00;2027-01-02 10:00;G\xf6ran;goran;\"lab; a\";0;signed out;a.jsonl\r\n");
        f.close();
        bool readable = false;
        QVector<lr::UsageRow> r = lr::usage::read(tmp.path(), &readable);
        QVERIFY(readable);
        QCOMPARE(int(r.size()), 1);
        QCOMPARE(r[0].user, QStringLiteral("G\u00f6ran"));
        QCOMPARE(r[0].group, QStringLiteral("lab; a"));
        QCOMPARE(r[0].start, QDateTime(QDate(2027, 1, 2), QTime(9, 0)));
        lr::UsageRow b = r[0];
        b.log = "b.jsonl";
        QVERIFY(lr::usage::upsert(tmp.path(), b));
        QCOMPARE(int(lr::usage::read(tmp.path()).size()), 2);
    }
    void usageLogUnreadableKept() {   // a log that can't be read is never overwritten
        QTemporaryDir tmp;
        QDir().mkpath(lr::usage::logsDir(tmp.path()));
        const QList<QByteArray> bad = {"Date;Who\n02/01/2027;X\n",
                                       "start,end,user,folder,log\n02/01/2027 09:00,,X,x,a.jsonl\n"};
        for (const QByteArray& b : bad) {
            QFile f(lr::usage::csvFile(tmp.path()));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(b);
            f.close();
            lr::UsageRow n;
            n.start = n.end = QDateTime(QDate(2027, 1, 3), QTime(8, 0));
            n.log = "n.jsonl";
            QString e;
            QVERIFY(!lr::usage::upsert(tmp.path(), n, &e));
            QVERIFY(e.contains("kept as it is"));
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), b);
            f.close();
            bool readable = true;
            lr::usage::read(tmp.path(), &readable);
            QVERIFY(!readable);
        }
    }
    void usageLogKeptWhenUnsure() {   // review: open quote, short or shifted row, a column added, a name twice: kept as it is
        QTemporaryDir tmp;
        QDir().mkpath(lr::usage::logsDir(tmp.path()));
        const QList<QByteArray> bad = {"start,user,log\n2027-01-02 09:00,\"Alice,a.jsonl\n2027-01-02 10:00,Bob,b.jsonl\n",
                                       "start;user;log\n2027-01-02 09:00;Alice\n",
                                       "start;user;log\n2027-01-02 09:00;Alice;Smith;a.jsonl\n",
                                       "start;log;invoice\n2027-01-02 09:00;a.jsonl;4711\n",
                                       "start;log;log\n2027-01-02 09:00;a.jsonl;b\n"};
        for (const QByteArray& b : bad) {
            QFile f(lr::usage::csvFile(tmp.path()));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(b);
            f.close();
            lr::UsageRow n;
            n.start = n.end = QDateTime(QDate(2027, 1, 3), QTime(8, 0));
            n.log = "n.jsonl";
            QVERIFY2(!lr::usage::upsert(tmp.path(), n), b.constData());
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), b);
            f.close();
        }
        // Windows-1252 punctuation; a ';' header whose names are not split by commas
        QFile f(lr::usage::csvFile(tmp.path()));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("start;user;log\n2027-01-02 09:00;O\x92" "Brien \x80" ";a.jsonl\n");
        f.close();
        const QVector<lr::UsageRow> r = lr::usage::read(tmp.path());
        QCOMPARE(int(r.size()), 1);
        QCOMPARE(r[0].user, QStringLiteral("O\u2019Brien \u20ac"));
    }
    void usageLogReviewTwo() {   // review: BOM with ';', a lone quote, a bad date keeps no rows, Windows-1252 beside U+FFFD text
        QTemporaryDir tmp;
        QDir().mkpath(lr::usage::logsDir(tmp.path()));
        QFile f(lr::usage::csvFile(tmp.path()));
        auto put = [&](const QByteArray& b) { QVERIFY(f.open(QIODevice::WriteOnly)); f.write(b); f.close(); };
        put("\xEF\xBB\xBFstart;user;log\r\n2027-01-02 09:00;Alice;a.jsonl\r\n");
        bool readable = false;
        QCOMPARE(int(lr::usage::read(tmp.path(), &readable).size()), 1);
        QVERIFY(readable);
        for (const QByteArray& b : {QByteArray("\""), QByteArray("\"\n")}) {
            put(b);
            lr::UsageRow n;
            n.start = n.end = QDateTime(QDate(2027, 1, 3), QTime(8, 0));
            n.log = "n.jsonl";
            QVERIFY(!lr::usage::upsert(tmp.path(), n));
        }
        put("start,end,log\n2027-01-02T09:00:00,,a.jsonl\n02/01/2027 09:00,,b.jsonl\n");
        QVERIFY(lr::usage::read(tmp.path(), &readable).isEmpty());
        QVERIFY(!readable);
        put("start;user;log\n2027-01-02 09:00;M\xFC" "ller \xEF\xBF\xBD;a.jsonl\n");
        QCOMPARE(lr::usage::read(tmp.path()).value(0).user, QStringLiteral("M\u00fcller \u00ef\u00bf\u00bd"));
    }
    void usageLogQuoteInsideACell() {   // review: a quote inside an unquoted cell is a character, not the start of a quoted cell
        QTemporaryDir tmp;
        QDir().mkpath(lr::usage::logsDir(tmp.path()));
        QFile f(lr::usage::csvFile(tmp.path()));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("start,user,log\n2027-01-02 09:00,Al\"ice,a.jsonl\n2027-01-02 10:00,Bo\"b,b.jsonl\n");
        f.close();
        const QVector<lr::UsageRow> r = lr::usage::read(tmp.path());
        QCOMPARE(int(r.size()), 2);
        QCOMPARE(r[0].user, QStringLiteral("Al\"ice"));
        QCOMPARE(r[1].log, QStringLiteral("b.jsonl"));
    }
    void usageLogEndUnreadableKept() {   // review: an end time that can't be read keeps the file as it is
        QTemporaryDir tmp;
        QDir().mkpath(lr::usage::logsDir(tmp.path()));
        QFile f(lr::usage::csvFile(tmp.path()));
        const QByteArray b = "start,end,log\n2027-01-02 09:00,02/01/2027 10:00,a.jsonl\n";
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(b);
        f.close();
        lr::UsageRow n;
        n.start = n.end = QDateTime(QDate(2027, 1, 3), QTime(8, 0));
        n.log = "n.jsonl";
        QVERIFY(!lr::usage::upsert(tmp.path(), n));
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), b);
    }
};

QTEST_MAIN(TestUsers)
#include "test_users.moc"
