#include "gui/usagerecorder.h"

#include "core/spectrum.h"
#include "gui/controller.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTimer>

namespace lr::gui {

static QString instrumentName(const InstrumentInfo& i) {
    return i.model + (i.simulated ? QStringLiteral(" (simulator)") : QString());
}

UsageRecorder::UsageRecorder(Controller* ctl, QObject* parent) : QObject(parent), m_ctl(ctl) {
    m_flush = new QTimer(this);
    m_flush->setSingleShot(true);
    m_flush->setInterval(5000);
    connect(m_flush, &QTimer::timeout, this, [this] { if (active()) usage::upsert(m_root, m_row); });
    connect(ctl, &Controller::connected, this, [this](const InstrumentInfo& info) {
        if (!active()) return;
        noteInstrument();
        onEvent({{"kind", "connect"}, {"instrument", instrumentName(info)}});
    });
    connect(ctl, &Controller::error, this, [this](const QString& msg) { onEvent({{"kind", "error"}, {"error", msg}}); });
    connect(ctl, &Controller::spectrum, this, [this](const lr::Spectrum& sp) {
        const QString file = sp.metaValue(QStringLiteral("file"));
        const QString series = sp.metaValue(QStringLiteral("series_index"));
        if (file.isEmpty() && series.isEmpty()) return;   // not saved
        QJsonObject e{{"kind", "measurement"}, {"name", sp.metaValue(QStringLiteral("sample"))},
                      {"file", file.isEmpty() ? QStringLiteral("series spectrum ") + series : QDir::toNativeSeparators(file)}};
        e["settings"] = QStringLiteral("%1 s × %2").arg(sp.exposure_s).arg(sp.averages);
        if (sp.metaValue(QStringLiteral("laser_damage")) == QLatin1String("suspected"))
            e["note"] = QStringLiteral("laser damage suspected");
        onEvent(e);
        if (e.contains("note")) onEvent({{"kind", "warning"}, {"text", e["note"].toString()}});
    });
}

UsageRecorder::~UsageRecorder() {
    if (active()) signOut(QStringLiteral("program closed"));
}

void UsageRecorder::noteInstrument() {
    if (m_ctl->connection() != Controller::Connection::Connected) return;
    const QString name = instrumentName(m_ctl->info());
    QStringList v = m_row.instrument.isEmpty() ? QStringList() : m_row.instrument.split(QStringLiteral(", "));
    v.removeAll(name);
    v << name;
    m_row.instrument = v.join(QStringLiteral(", "));
}

bool UsageRecorder::signIn(const QString& dataRoot, const QString& name, const QString& slug, const QString& group,
                           QString* error) {
    if (active()) signOut(QStringLiteral("signed out"));
    m_root = dataRoot;
    if (!QDir().mkpath(usage::sessionsDir(m_root))) {
        if (error) *error = QStringLiteral("Cannot create ") + QDir::toNativeSeparators(usage::sessionsDir(m_root));
        return false;
    }
    m_row = UsageRow();
    m_row.start = m_row.end = QDateTime::currentDateTime();
    m_row.user = name;
    m_row.slug = slug;
    m_row.group = group;
    const QString base = m_row.start.toString(QStringLiteral("yyyy-MM-dd_HHmmss")) + QLatin1Char('-') + slug;
    m_row.log = base + QStringLiteral(".jsonl");
    for (int n = 2; QFile::exists(usage::sessionsDir(m_root) + QLatin1Char('/') + m_row.log); ++n)   // signed in again
        m_row.log = base + QStringLiteral("-%1.jsonl").arg(n);                                         // within a second
    write({{"kind", "sign_in"}, {"user", name}, {"folder", slug}, {"group", group}});
    noteInstrument();
    QString e;
    if (!usage::upsert(m_root, m_row, &e)) {
        if (error) *error = e;
        return false;
    }
    return true;
}

void UsageRecorder::signOut(const QString& how) {
    if (!active()) return;
    m_flush->stop();
    m_row.ended = how;
    if (how == QLatin1String("signed out")) m_row.end = QDateTime::currentDateTime();
    write({{"kind", "sign_out"}, {"how", how}});
    m_row.worst = usage::worstLevel(usage::readSession(m_root, m_row));
    usage::upsert(m_root, m_row);
    m_row = UsageRow();
}

void UsageRecorder::problem(const QString& note) {
    if (!active() || note.trimmed().isEmpty()) return;
    write({{"kind", "problem"}, {"note", note.simplified()}});
    m_row.problems << note.simplified();
    m_row.end = QDateTime::currentDateTime();
    usage::upsert(m_root, m_row);
}

void UsageRecorder::write(QJsonObject e) {
    e["t"] = QDateTime::currentMSecsSinceEpoch() / 1000.0;
    e["time"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    QFile f(usage::sessionsDir(m_root) + QLatin1Char('/') + m_row.log);
    if (f.open(QIODevice::Append)) f.write(QJsonDocument(e).toJson(QJsonDocument::Compact) + "\n");
}

void UsageRecorder::onEvent(const QJsonObject& e) {
    if (!active()) return;
    write(e);
    const QString k = e["kind"].toString();
    if (k == QLatin1String("measurement")) ++m_row.spectra;
    else if (k == QLatin1String("error")) ++m_row.errors;
    if (usage::level(e) == 1 && k != QLatin1String("problem")) ++m_row.warnings;
    m_row.end = QDateTime::currentDateTime();
    if (k == QLatin1String("measurement")) {          // a fast series: the usage table at most every 5 s
        if (!m_flush->isActive()) m_flush->start();
    } else {
        m_flush->stop();
        usage::upsert(m_root, m_row);
    }
}

}  // namespace lr::gui
