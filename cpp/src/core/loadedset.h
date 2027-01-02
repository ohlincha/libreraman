#pragma once
// The spectra loaded in the window's browser (recorded in this session or opened from files), independent of any
// widget so that other programs (LibreIR) can share the design: per spectrum the recorded (raw) data, the current
// data after the processing steps applied to it, the steps themselves, the file it lives in and whether that file
// holds the recorded raw data.
//
// Rules (tests/test_loadedset.cpp):
// * Processing is applied to one spectrum at a time (apply()); each step is listed (Step::text) and the spectrum is
//   then "modified" until it is saved. revert() returns to the recorded data.
// * Saving never silently overwrites recorded raw data: saveAction() says Ask when the file holds raw data and the
//   spectrum was processed; the caller then asks "save under a new name, or overwrite?" (also for any other file
//   that holdsRawData()). A file that already holds processed data is overwritten without asking. A spectrum
//   without a file always needs a name; only a single-spectrum CSV is a spectrum's file (SPC, JCAMP-DX and
//   multi-spectrum files are never overwritten by a CSV).
// * A saved processed spectrum is a LibreRaman CSV (fileio::writeCsv) whose metadata lists the steps
//   ("processing_steps", " | " between steps) and the comment; reading it back (fileio::read + fromFile) restores
//   the steps and marks the file as processed (not raw).
// * Metadata: details() lists how the spectrum was recorded (instrument, laser, exposure/integration, scans, tip,
//   comment, …) in a fixed order, then every other key; the steps are separate.
#include <QString>
#include <functional>
#include <utility>
#include <vector>

#include "fileio.h"
#include "spectrum.h"

namespace lr::loaded {

inline constexpr char kStepsKey[] = "processing_steps";   // meta key of the steps in a saved file
inline constexpr char kCommentKey[] = "comment";          // free-text comment entered when recording
inline constexpr char kStepSeparator[] = " | ";

// A processing step: what was done, with its parameters, as listed in the details ("baseline arPLS, strength 6").
struct Step {
    QString text;
};

// The operations offered for one spectrum (the GUI's Process menu). Each returns the new y for (x, y).
struct Operation {
    QString text;                                          // step text
    std::function<Vec(const Vec& x, const Vec& y)> apply;
};
Operation baselineOp(const QString& method, double strength, const QString& label);   // label: shown name
Operation normaliseOp(const QString& mode);                // "max" or "area"
Operation smoothOp(int window = 9);
Operation despikeOp();

struct Item {
    QString name;
    fileio::DataSpectrum data;          // x, current y, metadata (as written to a file)
    Vec rawY;                           // y as recorded / as read (before this session's steps)
    std::vector<Step> fileSteps;        // steps already in the file it was read from
    std::vector<Step> steps;            // steps applied in this session
    QString path;                       // file on disk ("" = none)
    bool fileRaw = true;                // the file at `path` holds the recorded raw data
    bool dirty = false;                 // changed since read / saved
    QString color;                      // "#rrggbb"; empty = automatic
    double width = 1.4;                 // line width (px)
    bool shown = true;                  // drawn in "All loaded"

    bool modified() const { return !fileSteps.empty() || !steps.empty(); }   // not the recorded raw data
    std::vector<Step> allSteps() const;
};

enum class SaveAction { NeedName, Ask, Overwrite };

class Set {
public:
    // A spectrum just recorded (saved by the measurement in meta "file"): raw, not dirty.
    int addRecorded(const Spectrum& sp, const QString& name);
    // A spectrum read from a file (fileio::read): steps from its metadata; raw unless it lists steps.
    int addFromFile(const fileio::DataSpectrum& sp);
    std::vector<int> openFile(const QString& path, const fileio::ReadOptions& options = {});   // reads (throws lr::Error) and adds every spectrum

    int count() const { return int(m_items.size()); }
    const Item& at(int i) const { return m_items.at(std::size_t(i)); }
    Item& at(int i) { return m_items.at(std::size_t(i)); }
    void remove(int i);
    void clear() { m_items.clear(); }
    bool anyUnsaved() const;
    int unsavedCount() const;

    // Applies a step to one spectrum (lr::Error from the operation is passed on; nothing changes then).
    void apply(int i, const Operation& op);
    void revert(int i);                                   // back to the data as recorded / read

    SaveAction saveAction(int i) const;
    // Writes item i to `path` (CSV) and makes it that file's spectrum: path set, not dirty, fileRaw false if it has
    // steps. Unchanged recorded data are copied byte for byte (all columns kept); its own file unchanged: nothing
    // is written. Other items that lived in `path` lose their file. Throws lr::Error when the file cannot be written
    // (the old file then stays as it was).
    void save(int i, const QString& path);
    // `path` exists and holds recorded raw data (a spectrum file with a spectrum without processing steps).
    static bool holdsRawData(const QString& path);
    // Suggested name for "save under a new name": <file without .csv>_processed.csv next to the file (numbered
    // _processed2, … if taken), or <name>.csv in `folder` without a file.
    QString suggestedPath(int i, const QString& folder) const;

    // Recording details (label, value) in a fixed order, then the remaining metadata.
    static std::vector<std::pair<QString, QString>> details(const fileio::DataSpectrum& sp);

private:
    void detachOthers(int i, const QString& path);
    std::vector<Item> m_items;
};

std::vector<Step> parseSteps(const QString& text);
QString joinSteps(const std::vector<Step>& steps);

}  // namespace lr::loaded
