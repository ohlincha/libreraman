#include "loadedset.h"

#include "errors.h"
#include "processing.h"
#include "series.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>

namespace lr::loaded {

// ------------------------------------------------------------------------------------------------ steps
std::vector<Step> parseSteps(const QString& text) {
    std::vector<Step> out;
    for (const QString& s : text.split(QLatin1String(kStepSeparator), Qt::SkipEmptyParts))
        if (!s.trimmed().isEmpty()) out.push_back({s.trimmed()});
    return out;
}

QString joinSteps(const std::vector<Step>& steps) {
    QStringList t;
    for (const Step& s : steps) t << QString(s.text).replace(QLatin1Char('|'), QLatin1Char('/'));
    return t.join(QLatin1String(kStepSeparator));
}

std::vector<Step> Item::allSteps() const {
    std::vector<Step> all = fileSteps;
    all.insert(all.end(), steps.begin(), steps.end());
    return all;
}

Operation baselineOp(const QString& method, double strength, const QString& label) {
    const QString text = method == QLatin1String("polynomial")
                             ? QStringLiteral("baseline %1, order %2").arg(label).arg(int(strength) + 1)
                             : QStringLiteral("baseline %1, strength %2").arg(label).arg(strength, 0, 'g', 3);
    return {text, [method, strength](const Vec& x, const Vec& y) {
                const double lo = x.empty() ? 0.0 : std::min(processing::kBaselineFitMin, x.front());
                const Vec b = processing::baseline(x, y, method, strength, lo);
                Vec out(y.size());
                for (std::size_t i = 0; i < y.size(); ++i) out[i] = y[i] - (i < b.size() ? b[i] : 0.0);
                return out;
            }};
}

Operation normaliseOp(const QString& mode) {
    return {mode == QLatin1String("area") ? QStringLiteral("normalised to unit area")
                                          : QStringLiteral("normalised to maximum 1"),
            [mode](const Vec& x, const Vec& y) { return processing::normalize(x, y, mode); }};
}

Operation smoothOp(int window) {
    return {QStringLiteral("smoothed (Savitzky-Golay, %1 points)").arg(window),
            [window](const Vec&, const Vec& y) { return processing::smooth(y, window); }};
}

Operation despikeOp() {
    return {QStringLiteral("spikes removed"), [](const Vec&, const Vec& y) { return processing::despike(y); }};
}

// ------------------------------------------------------------------------------------------------ set
namespace {
void syncSteps(Item& it) {
    const auto all = it.allSteps();
    if (all.empty())
        it.data.meta.erase(std::remove_if(it.data.meta.begin(), it.data.meta.end(),
                                          [](const auto& kv) { return kv.first == QLatin1String(kStepsKey); }),
                           it.data.meta.end());
    else
        it.data.setMeta(QLatin1String(kStepsKey), joinSteps(all));
}
}  // namespace

int Set::addRecorded(const Spectrum& sp, const QString& name) {
    Item it;
    it.data = fileio::fromSpectrum(sp, name);
    it.name = name.isEmpty() ? it.data.name : name;
    it.data.name = it.name;
    if (it.data.metaValue(QStringLiteral("instrument")).isEmpty())
        it.data.setMeta(QStringLiteral("instrument"), sp.model.isEmpty() ? QStringLiteral("Cora 5000") : sp.model);
    if (it.data.metaValue(QStringLiteral("acquired")).isEmpty()) it.data.setMeta(QStringLiteral("acquired"), iso(sp.t));
    it.rawY = it.data.y;
    it.path = sp.metaValue(QStringLiteral("file"));
    it.fileRaw = true;
    m_items.push_back(std::move(it));
    return count() - 1;
}

int Set::addFromFile(const fileio::DataSpectrum& sp) {
    Item it;
    it.data = sp;
    it.name = sp.name;
    it.rawY = sp.y;
    it.fileSteps = parseSteps(sp.metaValue(QLatin1String(kStepsKey)));
    it.path = sp.source;
    it.fileRaw = it.fileSteps.empty() && sp.metaValue(QStringLiteral("processing")).isEmpty();
    m_items.push_back(std::move(it));
    return count() - 1;
}

std::vector<int> Set::openFile(const QString& path) {
    std::vector<int> rows;
    for (const fileio::DataSpectrum& d : fileio::read(path)) rows.push_back(addFromFile(d));
    // a file holding several spectra (series table, JCAMP LINK, SPC) cannot be overwritten by one of them
    if (rows.size() > 1)
        for (int r : rows) at(r).path.clear();
    return rows;
}

void Set::remove(int i) {
    if (i >= 0 && i < count()) m_items.erase(m_items.begin() + i);
}

bool Set::anyUnsaved() const { return unsavedCount() > 0; }

int Set::unsavedCount() const {
    int n = 0;
    for (const Item& it : m_items) n += it.dirty ? 1 : 0;
    return n;
}

void Set::apply(int i, const Operation& op) {
    Item& it = at(i);
    Vec y = op.apply(it.data.x, it.data.y);             // throws: nothing changes
    if (y.size() != it.data.x.size()) throw Error("processing changed the number of points");
    it.data.y = std::move(y);
    it.steps.push_back({op.text});
    it.dirty = true;
    syncSteps(it);
}

void Set::revert(int i) {
    Item& it = at(i);
    if (it.steps.empty()) return;
    it.data.y = it.rawY;
    it.steps.clear();
    it.dirty = false;                                  // the data equal the file's (or the recording's) again
    syncSteps(it);
}

SaveAction Set::saveAction(int i) const {
    const Item& it = at(i);
    if (it.path.isEmpty()) return SaveAction::NeedName;
    if (it.fileRaw && it.modified()) return SaveAction::Ask;
    return SaveAction::Overwrite;
}

void Set::save(int i, const QString& path) {
    Item& it = at(i);
    fileio::DataSpectrum d = it.data;
    d.name = it.name;
    d.source.clear();
    d.meta.erase(std::remove_if(d.meta.begin(), d.meta.end(),
                                [](const auto& kv) {
                                    return kv.first == QLatin1String("file") || kv.first.contains(QLatin1String(" spectrum"));
                                }),
                 d.meta.end());
    if (d.metaValue(QStringLiteral("sample")).isEmpty()) d.setMeta(QStringLiteral("sample"), it.name);
    fileio::writeCsv(path, d);                         // shift and intensity as shown, metadata with the steps
    it.path = path;
    it.data.source = path;
    it.fileRaw = !it.modified();
    it.fileSteps = it.allSteps();
    it.steps.clear();
    it.rawY = it.data.y;                               // "undo processing" now returns to this file's data
    it.dirty = false;
    syncSteps(it);
}

QString Set::suggestedPath(int i, const QString& folder) const {
    const Item& it = at(i);
    QString dir = folder, stem = lr::safeName(it.name.isEmpty() ? QStringLiteral("spectrum") : it.name);
    if (!it.path.isEmpty()) {
        const QFileInfo fi(it.path);
        dir = fi.absolutePath();
        stem = fi.completeBaseName();
    }
    if (it.modified() && !stem.endsWith(QLatin1String("_processed"))) stem += QStringLiteral("_processed");
    QString p = QDir(dir).filePath(stem + QStringLiteral(".csv"));
    for (int k = 2; QFileInfo::exists(p) && QFileInfo(p) != QFileInfo(it.path); ++k)
        p = QDir(dir).filePath(QStringLiteral("%1%2.csv").arg(stem).arg(k));
    return p;
}

std::vector<std::pair<QString, QString>> Set::details(const fileio::DataSpectrum& sp) {
    std::vector<std::pair<QString, QString>> out;
    QStringList used;
    auto add = [&](const QString& label, const QString& value) {
        if (!value.trimmed().isEmpty()) out.emplace_back(label, value.trimmed());
    };
    auto take = [&](const char* key, const QString& label, const QString& suffix = {}) {
        used << QLatin1String(key);
        const QString v = sp.metaValue(QLatin1String(key));
        if (!v.isEmpty()) add(label, v + suffix);
    };
    take("sample", QStringLiteral("Sample"));
    take(kCommentKey, QStringLiteral("Comment"));
    take("acquired", QStringLiteral("Recorded"));
    take("instrument", QStringLiteral("Instrument"));
    take("serial", QStringLiteral("Serial"));
    take("laser_nm", QStringLiteral("Laser"), QStringLiteral(" nm"));
    take("channel", QStringLiteral("Channel"));
    take("settings", QStringLiteral("Settings"));
    take("integration_ms", QStringLiteral("Integration"), QStringLiteral(" ms"));
    take("exposure_s", QStringLiteral("Exposure"), QStringLiteral(" s"));
    take("scans", QStringLiteral("Scans"));
    take("averages", QStringLiteral("Scans averaged"));
    take("tip", QStringLiteral("Tip"));
    take("power", QStringLiteral("Power"));
    take("background", QStringLiteral("Background"));
    take("calibration", QStringLiteral("Calibration"));
    take("mode", QStringLiteral("Mode"));
    take("series_index", QStringLiteral("Series no."));
    take("series_elapsed_s", QStringLiteral("Series time"), QStringLiteral(" s"));
    used << QLatin1String(kStepsKey) << QStringLiteral("file");
    for (const auto& kv : sp.meta) {
        if (used.contains(kv.first) || kv.first.contains(QLatin1String(" spectrum"))) continue;
        add(kv.first, kv.second);
    }
    if (!sp.source.isEmpty()) add(QStringLiteral("File"), QDir::toNativeSeparators(sp.source));
    return out;
}

}  // namespace lr::loaded
