#pragma once
// Browser of the loaded spectra (left of the Measure area, under the area buttons): the spectra recorded in this
// session and the files opened here, the selected spectrum's details, and per spectrum (right-click): colour,
// line width, show/hide in the "All loaded" plot, processing (applied to that spectrum only), save, unload.
//
// The data and the rules (modified marking, the save/overwrite decision, metadata) live in core/loadedset.h; this
// widget only shows them and asks the questions:
// * a processed spectrum carries a pencil mark; one with unsaved changes also a "*" after its name;
// * Save of a processed spectrum whose file holds the recorded raw data asks "This is no longer the recorded raw
//   data. Save under a new name, or overwrite?" (Save as new… is the default);
// * unloading a spectrum with unsaved changes, and closing the window (MainWindow::closeEvent, confirmClose())
//   warn that the changes are lost.
// Without dialogs (dialogsEnabled() false: tests, screenshots) the hooks below decide; by default "save as new" with
// the suggested name, and discarding is allowed.
//
// Reusable: nothing here knows the instrument; the host supplies the baseline method (setBaselineSource), the
// folder for new files (setFolderSource) and draws the plot from set() on changed().
#include <QColor>
#include <QWidget>
#include <functional>
#include <optional>

#include "core/loadedset.h"

class QLabel;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QStackedWidget;
class QToolButton;
class QTreeWidget;

namespace lr::gui {

class SpectrumBrowser : public QWidget {
    Q_OBJECT
public:
    enum class SaveChoice { NewName, Overwrite, Cancel };

    explicit SpectrumBrowser(QWidget* parent = nullptr);

    lr::loaded::Set& set() { return m_set; }
    const lr::loaded::Set& set() const { return m_set; }
    int count() const { return m_set.count(); }

    int addRecorded(const lr::Spectrum& sp);           // named like the Data list ("<sample> HH:MM:SS [#n]")
    QStringList openFiles(const QStringList& paths);   // returns the errors (also shown/logged)
    // A file that needs the laser wavelength (SPC with absolute x and none in the file) asks for it (nm; 0 = cancel).
    void setLaserQuestion(std::function<double(const QString& file)> fn) { m_laserAsk = std::move(fn); }
    // The next openFiles() uses this laser wavelength instead of asking (> 0), or refuses without asking (< 0):
    // the remote "open FILE --laser-nm N".
    void setLaserForNextOpen(double nm) { m_nextLaser = nm; }
    double laserForNextOpen() const { return m_nextLaser; }
    void openFilesDialog();

    int currentRow() const;
    void setCurrentRow(int row);
    QColor colorOf(int row) const;
    void setColor(int row, const QColor& c);
    void setWidth(int row, double px);
    void setShown(int row, bool on);
    bool apply(int row, const lr::loaded::Operation& op);   // false (and a message) if the step failed
    void revert(int row);
    bool save(int row);                                 // asks as described above; true when written
    bool saveAs(int row);
    bool unload(int row);                               // asks if unsaved; true when unloaded
    void unloadAll();
    // Closing: true if nothing is unsaved or the user accepts losing the changes.
    bool confirmClose();

    // ---- host and tests
    // the baseline offered in Process (none: "No baseline correction" chosen, offered greyed)
    void setBaselineSource(std::function<std::optional<lr::loaded::Operation>()> fn) { m_baseline = std::move(fn); }
    void setFolderSource(std::function<QString()> fn) { m_folder = std::move(fn); }
    void setOverwriteQuestion(std::function<SaveChoice(const QString& file)> fn) { m_ask = std::move(fn); }
    void setFileChooser(std::function<QString(const QString& suggested)> fn) { m_choose = std::move(fn); }
    void setDiscardQuestion(std::function<bool(const QString& text)> fn) { m_discard = std::move(fn); }
    void fillMenu(QMenu& menu, int row);               // the right-click menu of a row
    QListWidget* list() const { return m_list; }
    QTreeWidget* detailsView() const { return m_details; }
    QToolButton* openButton() const { return m_open; }
    QString itemText(int row) const;                    // as listed (with "*" when unsaved)
    bool hasModifiedMark(int row) const;

    static const QString kOverwriteQuestion;           // its own raw file
    static const QString kOverwriteRawQuestion;        // another file holding raw data

signals:
    void changed();                                     // data, colour, width, visibility or the list changed
    void currentChanged(int row);
    void message(const QString& text);                  // for the log

private:
    void refreshRow(int row);
    void refreshDetails();
    void addRows(const std::vector<int>& rows, bool select);
    SaveChoice askOverwrite(const QString& file, const QString& question);
    bool write(int row, const QString& path);
    void showMenu(const QPoint& pos);
    void warn(const QString& title, const QString& text);
    double askLaser(const QString& file);   // the laser question (nm; 0 = cancelled)
    QString chooseFile(int row);

    lr::loaded::Set m_set;
    int m_nextColor = 0;
    QListWidget* m_list;
    QStackedWidget* m_listStack;
    QTreeWidget* m_details;
    QToolButton* m_open;
    std::function<std::optional<lr::loaded::Operation>()> m_baseline;
    std::function<QString()> m_folder;
    std::function<SaveChoice(const QString&)> m_ask;
    std::function<QString(const QString&)> m_choose;
    std::function<bool(const QString&)> m_discard;
    std::function<double(const QString&)> m_laserAsk;
    double m_nextLaser = 0;
};

}  // namespace lr::gui
