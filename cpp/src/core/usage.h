#pragma once
// Who used the instrument and when, as in LibreIR and LibreUVVis. One row per sign-in in <data>/logs/usage.csv
// (written at sign-in and updated as the session goes on, so a crash leaves the row with its last activity), and one
// log per sign-in next to it: <data>/logs/sessions/<start>-<user>.jsonl (sign-in/out, connections, every spectrum
// saved with its file, errors, problem notes). The recorder is gui/usagerecorder.h.
#include <QDateTime>
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QVector>
#include <algorithm>

namespace lr {

struct UsageRow {
    QDateTime start, end;     // end: the last activity
    QString user, slug, group;
    QString instrument;       // the instruments connected in the session ("Cora 5000 (simulator)", ...)
    int spectra = 0;          // spectra saved
    QStringList problems;     // notes from Report a problem
    int errors = 0;
    int warnings = 0;         // entries marked as warnings (see usage::level)
    int worst = 0;            // the worst entry in the whole session log (with traffic), set at sign-out
    QString ended;            // "signed out", "auto sign-out", "program closed", "" (still on, or the program stopped)
    QString log;              // the session log's file name (in logs/sessions)
    bool flagged() const { return !problems.isEmpty(); }
    // 0 normal, 1 warnings, 2 errors (the traffic light in the usage log)
    int level() const { return std::max(worst, errors ? 2 : (warnings || flagged()) ? 1 : 0); }
    int minutes() const { return start.isValid() && end.isValid() ? int(start.secsTo(end) / 60) : 0; }
};

namespace usage {
QString logsDir(const QString& dataRoot);        // <data>/logs
QString sessionsDir(const QString& dataRoot);    // <data>/logs/sessions
QString csvFile(const QString& dataRoot);        // <data>/logs/usage.csv
QVector<UsageRow> read(const QString& dataRoot, bool* readable = nullptr);   // oldest first; readable false: there but unreadable, never overwritten
QString unreadableText(const QString& dataRoot);   // what to tell the user then
bool upsert(const QString& dataRoot, const UsageRow& row, QString* error = nullptr);   // by log file name
QByteArray toCsv(const QVector<UsageRow>& rows);
// One sign-in's log, oldest first: {"t", "kind", ...}
QVector<QJsonObject> readSession(const QString& dataRoot, const UsageRow& row);
QString describe(const QJsonObject& event);      // one readable line
// 0 normal, 1 warning (a problem note, a stop, a laser-damage warning), 2 error
int level(const QJsonObject& event);
int worstLevel(const QVector<QJsonObject>& events);
}  // namespace usage

}  // namespace lr
