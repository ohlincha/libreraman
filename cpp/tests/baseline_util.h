#pragma once
// Baseline ("characterisation") goldens: the program's present output, byte for byte, so that a change elsewhere
// (e.g. a second instrument driver) cannot alter it unnoticed. Files in tests/golden/baseline/.
// To accept an intended change: LIBRERAMAN_UPDATE_BASELINE=1 ctest -R baseline, then review the diff in git.
// On a mismatch the new output is written next to the golden as <name>.actual (not committed).
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QString>
#include <QStringList>
#include <QtTest>

namespace baseline {

inline QString path(const QString& name) { return QStringLiteral(GOLDEN_DIR) + "/baseline/" + name; }

inline bool updating() { return qEnvironmentVariableIsSet("LIBRERAMAN_UPDATE_BASELINE"); }

// The first differing line (text) or byte offset (binary), for the failure message.
inline QString firstDifference(const QByteArray& want, const QByteArray& got) {
    const QList<QByteArray> a = want.split('\n'), b = got.split('\n');
    for (int i = 0; i < std::max(a.size(), b.size()); ++i) {
        const QByteArray x = i < a.size() ? a[i] : QByteArray("<end>"), y = i < b.size() ? b[i] : QByteArray("<end>");
        if (x != y)
            return QStringLiteral("line %1:\n  golden: %2\n  now:    %3")
                .arg(i + 1)
                .arg(QString::fromUtf8(x.left(200)), QString::fromUtf8(y.left(200)));
    }
    return QStringLiteral("(no differing line)");
}

// Compares (or, when updating, writes) one golden file. Returns false with a message on a mismatch.
inline bool check(const QString& name, const QByteArray& got, QString* why) {
    QFile f(path(name));
    if (updating()) {
        QDir().mkpath(QFileInfo(f).absolutePath());
        if (!f.open(QIODevice::WriteOnly)) { *why = "cannot write " + f.fileName(); return false; }
        f.write(got);
        return true;
    }
    if (!f.open(QIODevice::ReadOnly)) { *why = "missing golden " + f.fileName() + " (run with LIBRERAMAN_UPDATE_BASELINE=1)"; return false; }
    const QByteArray want = f.readAll();
    if (want == got) return true;
    QFile a(f.fileName() + ".actual");
    if (a.open(QIODevice::WriteOnly)) a.write(got);
    *why = name + " differs from its golden, " + firstDifference(want, got) + "\n  (new output: " + a.fileName() + ")";
    return false;
}

}  // namespace baseline

#define BASELINE(name, bytes)                                   \
    do {                                                        \
        QString why_;                                           \
        QVERIFY2(baseline::check((name), (bytes), &why_), qPrintable(why_)); \
    } while (0)
