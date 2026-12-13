#include "core/usage.h"


#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <algorithm>
#include <cmath>
#include <functional>

namespace lr {

namespace usage {

QString logsDir(const QString& root) { return root + "/logs"; }
QString sessionsDir(const QString& root) { return root + "/logs/sessions"; }
QString csvFile(const QString& root) { return root + "/logs/usage.csv"; }

static const QStringList kColumns = {"start", "end", "user", "folder", "group", "instrument", "spectra", "problems",
                                     "errors", "ended", "log", "duration_min", "warnings", "level"};

static QString field(QString s) {
    s.replace('\n', ' ').replace('\r', ' ');
    if (s.contains(',') || s.contains('"')) s = '"' + s.replace('"', "\"\"") + '"';
    return s;
}

static QVector<QStringList> parseCsv(const QString& text) {
    QVector<QStringList> rows;
    QStringList row;
    QString cur;
    bool quoted = false;
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (quoted) {
            if (c == '"' && i + 1 < text.size() && text[i + 1] == '"') cur += '"', ++i;
            else if (c == '"') quoted = false;
            else cur += c;
        } else if (c == '"') quoted = true;
        else if (c == ',') row << cur, cur.clear();
        else if (c == '\n') {
            row << cur;
            cur.clear();
            rows << row;
            row.clear();
        } else if (c != '\r') cur += c;
    }
    if (!cur.isEmpty() || !row.isEmpty()) rows << (row << cur);
    return rows;
}

QByteArray toCsv(const QVector<UsageRow>& rows) {
    QString out = kColumns.join(',') + "\n";
    for (const UsageRow& r : rows) {
        const QStringList f = {r.start.toString(Qt::ISODate), r.end.toString(Qt::ISODate), r.user, r.slug, r.group,
                               r.instrument, QString::number(r.spectra), r.problems.join(" | "), QString::number(r.errors),
                               r.ended, r.log, QString::number(r.minutes()), QString::number(r.warnings),
                               QString::number(r.level())};
        QStringList q;
        for (const QString& s : f) q << field(s);
        out += q.join(',') + "\n";
    }
    return out.toUtf8();
}

QVector<UsageRow> read(const QString& root) {
    QVector<UsageRow> v;
    QFile f(csvFile(root));
    if (!f.open(QIODevice::ReadOnly)) return v;
    const QVector<QStringList> rows = parseCsv(QString::fromUtf8(f.readAll()));
    if (rows.isEmpty()) return v;
    const QStringList head = rows[0];
    for (int i = 1; i < rows.size(); ++i) {
        auto get = [&](const char* k) {
            const int c = head.indexOf(k);
            return c >= 0 && c < rows[i].size() ? rows[i][c] : QString();
        };
        UsageRow r;
        r.start = QDateTime::fromString(get("start"), Qt::ISODate);
        r.end = QDateTime::fromString(get("end"), Qt::ISODate);
        r.user = get("user");
        r.slug = get("folder");
        r.group = get("group");
        r.instrument = get("instrument");
        r.spectra = get("spectra").toInt();
        if (!get("problems").isEmpty()) r.problems = get("problems").split(" | ");
        r.errors = get("errors").toInt();
        r.ended = get("ended");
        r.log = get("log");
        r.warnings = get("warnings").toInt();
        r.worst = get("level").toInt();
        if (r.start.isValid()) v << r;
    }
    return v;
}

bool upsert(const QString& root, const UsageRow& row, QString* error) {
    QVector<UsageRow> rows = read(root);
    bool found = false;
    for (UsageRow& r : rows)
        if (!row.log.isEmpty() && r.log == row.log) {
            r = row;
            found = true;
        }
    if (!found) rows << row;
    QDir().mkpath(logsDir(root));
    QSaveFile f(csvFile(root));
    if (!f.open(QIODevice::WriteOnly) || f.write(toCsv(rows)) < 0 || !f.commit()) {
        if (error) *error = "can't write " + csvFile(root);
        return false;
    }
    return true;
}

static QString firstUpper(const QString& s) { return s.left(1).toUpper() + s.mid(1); }

QString describe(const QJsonObject& e) {
    const QString k = e["kind"].toString();
    if (k == "sign_in")
        return "Signed in: " + e["user"].toString() + (e["group"].toString().isEmpty() ? QString() : " (" + e["group"].toString() + ")");
    if (k == "sign_out") return firstUpper(e["how"].toString());
    if (k == "connect") return "Connected to the " + e["instrument"].toString();
    if (k == "measurement") {
        QString s = "Spectrum " + e["name"].toString() + " saved: " + e["file"].toString();
        if (!e["settings"].toString().isEmpty()) s += " · " + e["settings"].toString();
        if (!e["note"].toString().isEmpty()) s += " · " + e["note"].toString();
        return s;
    }
    if (k == "error") return "Error: " + e["error"].toString();
    if (k == "warning") return "Warning: " + e["text"].toString();
    if (k == "stopped") return "Stopped";
    if (k == "problem") return "Problem reported: " + e["note"].toString();
    return k + " " + QString::fromUtf8(QJsonDocument(e).toJson(QJsonDocument::Compact));
}

int level(const QJsonObject& e) {
    const QString k = e["kind"].toString();
    if (k == "error") return 2;
    if (k == "problem" || k == "warning" || k == "stopped") return 1;
    if (k == "measurement") return e["warning"].toBool() ? 1 : 0;
    return 0;
}

int worstLevel(const QVector<QJsonObject>& events) {
    int w = 0;
    for (const QJsonObject& e : events) w = std::max(w, level(e));
    return w;
}

static void readJsonl(const QString& path, const std::function<void(const QJsonObject&)>& f) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return;
    while (!file.atEnd()) {
        const QJsonObject o = QJsonDocument::fromJson(file.readLine()).object();
        if (!o.isEmpty()) f(o);
    }
}

QVector<QJsonObject> readSession(const QString& root, const UsageRow& row) {
    QVector<QJsonObject> v;
    if (!row.log.isEmpty()) readJsonl(sessionsDir(root) + "/" + row.log, [&](const QJsonObject& o) { v << o; });
    std::stable_sort(v.begin(), v.end(), [](const QJsonObject& a, const QJsonObject& b) { return a["t"].toDouble() < b["t"].toDouble(); });
    return v;
}

}  // namespace usage

}  // namespace lr
