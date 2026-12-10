#include "spectrumbrowser.h"

#include "page.h"
#include "plotwidget.h"
#include "theme.h"

#include <QColorDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QStackedWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace lr::gui {

const QString SpectrumBrowser::kOverwriteQuestion =
    QStringLiteral("This is no longer the recorded raw data. Save under a new name, or overwrite?");

namespace {

constexpr int kModifiedRole = Qt::UserRole + 1;
const char* const kOpenFilter =
    "Spectra (*.csv *.txt *.spc *.jdx *.dx *.dat);;LibreRaman CSV (*.csv);;Galactic SPC (*.spc);;"
    "JCAMP-DX (*.jdx *.dx);;All files (*)";

// Colour swatch, and for a processed spectrum a pencil beside it.
QIcon rowIcon(const QColor& c, bool modified, bool shown) {
    const qreal dpr = 2.0;
    QPixmap pm(QSize(30, 14) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    QColor fill = c;
    if (!shown) fill.setAlpha(60);
    p.setPen(QPen(fill.darker(130), 1));
    p.setBrush(shown ? QBrush(fill) : QBrush(Qt::NoBrush));
    p.drawRoundedRect(QRectF(1.5, 1.5, 11, 11), 3, 3);
    if (modified) {                                   // pencil, tip at the bottom left
        p.translate(22.5, 7);
        p.rotate(-45);
        const QColor ink = theme::warningText();
        p.setPen(QPen(ink.darker(120), 0.8));
        p.setBrush(ink);
        p.drawRect(QRectF(-2.5, -2.2, 9.0, 4.4));
        QPainterPath tip;
        tip.moveTo(-2.5, -2.2);
        tip.lineTo(-6.8, 0);
        tip.lineTo(-2.5, 2.2);
        tip.closeSubpath();
        p.drawPath(tip);
    }
    return QIcon(pm);
}

QLabel* heading(const QString& text) {
    auto* l = new QLabel(QStringLiteral("<b>%1</b>").arg(text));
    return l;
}

}  // namespace

SpectrumBrowser::SpectrumBrowser(QWidget* parent) : QWidget(parent) {
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(3);
    auto* top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 0, 0);
    top->addWidget(heading(QStringLiteral("Spectra")));
    top->addStretch();
    m_open = new QToolButton;
    m_open->setText(QStringLiteral("Open…"));
    m_open->setToolTip(QStringLiteral("Open spectrum files"));
    connect(m_open, &QToolButton::clicked, this, &SpectrumBrowser::openFilesDialog);
    top->addWidget(m_open);
    v->addLayout(top);

    m_listStack = new QStackedWidget;
    auto* empty = new QLabel(QStringLiteral("Measure, or open a file."));
    empty->setAlignment(Qt::AlignCenter);
    empty->setWordWrap(true);
    empty->setStyleSheet(QStringLiteral("color: %1;").arg(theme::mutedText().name()));
    m_list = new QListWidget;
    m_list->setObjectName(QStringLiteral("spectrumBrowser"));
    m_list->setIconSize(QSize(30, 14));
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setTextElideMode(Qt::ElideMiddle);           // long names: the time stays visible
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setResizeMode(QListView::Adjust);
    m_list->setToolTip(QStringLiteral("Right-click: colour, line width, show or hide, process, save, unload"));
    connect(m_list, &QListWidget::customContextMenuRequested, this, &SpectrumBrowser::showMenu);
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        refreshDetails();
        emit currentChanged(row);
        emit changed();                               // the selected spectrum is drawn on top
    });
    m_listStack->addWidget(empty);
    m_listStack->addWidget(m_list);
    v->addWidget(m_listStack, 2);

    v->addWidget(heading(QStringLiteral("Details")));
    m_details = new QTreeWidget;
    m_details->setObjectName(QStringLiteral("spectrumDetails"));
    m_details->setColumnCount(2);
    m_details->setHeaderHidden(true);
    m_details->setRootIsDecorated(false);
    m_details->setIndentation(0);
    m_details->setSelectionMode(QAbstractItemView::NoSelection);
    m_details->setFocusPolicy(Qt::NoFocus);
    m_details->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_details->setTextElideMode(Qt::ElideRight);       // the full value is the tooltip
    m_details->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_details->header()->setStretchLastSection(true);
    v->addWidget(m_details, 3);
    refreshDetails();
}

// ------------------------------------------------------------------------------------------------ rows
int SpectrumBrowser::addRecorded(const lr::Spectrum& sp) {
    const int row = m_set.addRecorded(sp, spectrumDisplayName(sp));
    addRows({row});
    return row;
}

QStringList SpectrumBrowser::openFiles(const QStringList& paths) {
    QStringList errors;
    std::vector<int> rows;
    for (const QString& p : paths) {
        try {
            const auto r = m_set.openFile(p);
            rows.insert(rows.end(), r.begin(), r.end());
        } catch (const std::exception& e) {
            errors << QStringLiteral("%1: %2").arg(QFileInfo(p).fileName(), QString::fromUtf8(e.what()));
        }
    }
    addRows(rows);
    if (!errors.isEmpty()) warn(QStringLiteral("Open"), errors.join(QLatin1Char('\n')));
    return errors;
}

void SpectrumBrowser::openFilesDialog() {
    const QString dir = m_folder ? m_folder() : QDir::homePath();
    const QStringList paths = QFileDialog::getOpenFileNames(this, QStringLiteral("Open spectra"),
                                                            QFileInfo::exists(dir) ? dir : QDir::homePath(),
                                                            QString::fromLatin1(kOpenFilter));
    if (!paths.isEmpty()) openFiles(paths);
}

void SpectrumBrowser::addRows(const std::vector<int>& rows) {
    if (rows.empty()) return;
    const PlotPalette& pal = PlotPalette::defaultPalette();
    for (int r : rows) {
        lr::loaded::Item& it = m_set.at(r);
        if (it.color.isEmpty()) it.color = pal.seriesColor(m_nextColor++).name();
        m_list->addItem(new QListWidgetItem);
        refreshRow(r);
    }
    m_listStack->setCurrentIndex(1);
    m_list->setCurrentRow(rows.back());               // the newest is selected (details, processing)
    emit changed();
}

void SpectrumBrowser::refreshRow(int row) {
    QListWidgetItem* li = m_list->item(row);
    if (!li) return;
    const lr::loaded::Item& it = m_set.at(row);
    li->setText(it.name + (it.dirty ? QStringLiteral(" *") : QString()));
    li->setIcon(rowIcon(QColor(it.color), it.modified(), it.shown));
    li->setData(kModifiedRole, it.modified());
    QFont f = li->font();
    f.setItalic(!it.shown);
    li->setFont(f);
    li->setForeground(it.shown ? palette().color(QPalette::Text) : theme::mutedText());
    QStringList tip{it.name};
    if (it.modified()) tip << QStringLiteral("Processed: ") + lr::loaded::joinSteps(it.allSteps());
    if (it.dirty) tip << QStringLiteral("Not saved");
    if (!it.shown) tip << QStringLiteral("Hidden in the plot");
    li->setToolTip(tip.join(QLatin1Char('\n')));
}

QString SpectrumBrowser::itemText(int row) const {
    const QListWidgetItem* li = m_list->item(row);
    return li ? li->text() : QString();
}

bool SpectrumBrowser::hasModifiedMark(int row) const {
    const QListWidgetItem* li = m_list->item(row);
    return li && li->data(kModifiedRole).toBool();
}

int SpectrumBrowser::currentRow() const { return m_list->currentRow(); }
void SpectrumBrowser::setCurrentRow(int row) { m_list->setCurrentRow(row); }

QColor SpectrumBrowser::colorOf(int row) const { return QColor(m_set.at(row).color); }

void SpectrumBrowser::setColor(int row, const QColor& c) {
    if (!c.isValid()) return;
    m_set.at(row).color = c.name();
    refreshRow(row);
    emit changed();
}

void SpectrumBrowser::setWidth(int row, double px) {
    m_set.at(row).width = px;
    emit changed();
}

void SpectrumBrowser::setShown(int row, bool on) {
    m_set.at(row).shown = on;
    refreshRow(row);
    emit changed();
}

// ------------------------------------------------------------------------------------------------ processing
bool SpectrumBrowser::apply(int row, const lr::loaded::Operation& op) {
    try {
        m_set.apply(row, op);
    } catch (const std::exception& e) {
        warn(QStringLiteral("Processing"), QStringLiteral("%1: %2").arg(op.text, QString::fromUtf8(e.what())));
        return false;
    }
    emit message(QStringLiteral("%1: %2").arg(m_set.at(row).name, op.text));
    refreshRow(row);
    refreshDetails();
    emit changed();
    return true;
}

void SpectrumBrowser::revert(int row) {
    m_set.revert(row);
    refreshRow(row);
    refreshDetails();
    emit changed();
}

// ------------------------------------------------------------------------------------------------ saving
QString SpectrumBrowser::chooseFile(int row) {
    const QString suggested = m_set.suggestedPath(row, m_folder ? m_folder() : QDir::homePath());
    if (m_choose) return m_choose(suggested);
    if (!dialogsEnabled()) return suggested;
    QDir().mkpath(QFileInfo(suggested).absolutePath());
    return QFileDialog::getSaveFileName(this, QStringLiteral("Save spectrum"), suggested,
                                        QStringLiteral("LibreRaman CSV (*.csv)"));
}

bool SpectrumBrowser::save(int row) {
    if (row < 0 || row >= count()) return false;
    switch (m_set.saveAction(row)) {
    case lr::loaded::SaveAction::NeedName:
        return saveAs(row);
    case lr::loaded::SaveAction::Ask: {
        SaveChoice c = SaveChoice::NewName;
        const QString file = m_set.at(row).path;
        if (m_ask) {
            c = m_ask(file);
        } else if (dialogsEnabled()) {
            QMessageBox q(this);
            q.setWindowTitle(QStringLiteral("Save"));
            q.setIcon(QMessageBox::Question);
            q.setText(kOverwriteQuestion);
            q.setInformativeText(QDir::toNativeSeparators(file));
            QPushButton* asNew = q.addButton(QStringLiteral("Save as new…"), QMessageBox::AcceptRole);
            QPushButton* over = q.addButton(QStringLiteral("Overwrite"), QMessageBox::DestructiveRole);
            q.addButton(QMessageBox::Cancel);
            q.setDefaultButton(asNew);
            q.exec();
            c = q.clickedButton() == asNew ? SaveChoice::NewName
                : q.clickedButton() == over ? SaveChoice::Overwrite
                                            : SaveChoice::Cancel;
        }
        if (c == SaveChoice::Cancel) return false;
        if (c == SaveChoice::NewName) return saveAs(row);
        break;
    }
    case lr::loaded::SaveAction::Overwrite:
        if (!m_set.at(row).dirty) return true;          // the file already holds this
        break;
    }
    const QString path = m_set.at(row).path;
    try {
        m_set.save(row, path);
    } catch (const std::exception& e) {
        warn(QStringLiteral("Save"), QString::fromUtf8(e.what()));
        return false;
    }
    emit message(QStringLiteral("Saved %1").arg(QDir::toNativeSeparators(path)));
    refreshRow(row);
    refreshDetails();
    return true;
}

bool SpectrumBrowser::saveAs(int row) {
    if (row < 0 || row >= count()) return false;
    QString path = chooseFile(row);
    if (path.isEmpty()) return false;
    if (!path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive) && QFileInfo(path).suffix().isEmpty())
        path += QStringLiteral(".csv");
    const lr::loaded::Item& it = m_set.at(row);
    if (QFileInfo(path) == QFileInfo(it.path) && m_set.saveAction(row) == lr::loaded::SaveAction::Ask)
        return save(row);                               // the recorded file itself: the raw-data question
    try {
        QDir().mkpath(QFileInfo(path).absolutePath());
        m_set.save(row, path);
    } catch (const std::exception& e) {
        warn(QStringLiteral("Save"), QString::fromUtf8(e.what()));
        return false;
    }
    emit message(QStringLiteral("Saved %1").arg(QDir::toNativeSeparators(path)));
    refreshRow(row);
    refreshDetails();
    return true;
}

// ------------------------------------------------------------------------------------------------ unloading
bool SpectrumBrowser::unload(int row) {
    if (row < 0 || row >= count()) return false;
    if (m_set.at(row).dirty) {
        const QString text = QStringLiteral("The changes to %1 are not saved and will be lost.").arg(m_set.at(row).name);
        const bool ok = m_discard ? m_discard(text)
                        : !dialogsEnabled() ||
                              QMessageBox::warning(this, QStringLiteral("Unload"), text,
                                                   QMessageBox::Discard | QMessageBox::Cancel,
                                                   QMessageBox::Cancel) == QMessageBox::Discard;
        if (!ok) return false;
    }
    m_set.remove(row);
    delete m_list->takeItem(row);
    if (!count()) m_listStack->setCurrentIndex(0);
    refreshDetails();
    emit changed();
    return true;
}

void SpectrumBrowser::unloadAll() {
    const int n = m_set.unsavedCount();
    if (n) {
        const QString text = n == 1 ? QStringLiteral("One processed spectrum is not saved; its changes will be lost.")
                                    : QStringLiteral("%1 processed spectra are not saved; their changes will be lost.").arg(n);
        const bool ok = m_discard ? m_discard(text)
                        : !dialogsEnabled() ||
                              QMessageBox::warning(this, QStringLiteral("Unload all"), text,
                                                   QMessageBox::Discard | QMessageBox::Cancel,
                                                   QMessageBox::Cancel) == QMessageBox::Discard;
        if (!ok) return;
    }
    m_set.clear();
    m_list->clear();
    m_listStack->setCurrentIndex(0);
    refreshDetails();
    emit changed();
}

bool SpectrumBrowser::confirmClose() {
    const int n = m_set.unsavedCount();
    if (!n) return true;
    const QString text = n == 1 ? QStringLiteral("One processed spectrum is not saved. Its changes will be lost unless "
                                                 "it is saved.")
                                : QStringLiteral("%1 processed spectra are not saved. Their changes will be lost unless "
                                                 "they are saved.").arg(n);
    if (m_discard) return m_discard(text);
    if (!dialogsEnabled()) return true;
    QMessageBox q(this);
    q.setWindowTitle(QStringLiteral("Quit"));
    q.setIcon(QMessageBox::Warning);
    q.setText(text);
    QPushButton* quit = q.addButton(QStringLiteral("Quit without saving"), QMessageBox::DestructiveRole);
    q.addButton(QMessageBox::Cancel);
    q.setDefaultButton(QMessageBox::Cancel);
    q.exec();
    return q.clickedButton() == quit;
}

// ------------------------------------------------------------------------------------------------ details
void SpectrumBrowser::refreshDetails() {
    m_details->clear();
    const int row = currentRow();
    if (row < 0 || row >= count()) {
        auto* t = new QTreeWidgetItem(m_details, {QStringLiteral("No spectrum selected.")});
        t->setForeground(0, theme::mutedText());
        t->setFirstColumnSpanned(true);
        return;
    }
    const lr::loaded::Item& it = m_set.at(row);
    auto bold = [](QTreeWidgetItem* t) {
        QFont f = t->font(0);
        f.setBold(true);
        t->setFont(0, f);
        t->setFirstColumnSpanned(true);
    };
    auto add = [this](const QString& k, const QString& v) {
        auto* t = new QTreeWidgetItem(m_details, {k, v});
        t->setToolTip(1, v);
        t->setForeground(0, theme::mutedText());
    };
    bold(new QTreeWidgetItem(m_details, {it.name}));
    const auto steps = it.allSteps();                 // processing first: it says what the curve is
    if (steps.empty())
        add(QStringLiteral("Processing"), QStringLiteral("none (recorded data)"));
    for (std::size_t k = 0; k < steps.size(); ++k)
        add(k == 0 ? QStringLiteral("Processing") : QString(),
            QStringLiteral("%1. %2%3").arg(k + 1).arg(steps[k].text,
                                                   k >= it.fileSteps.size() && it.dirty ? QStringLiteral(" (not saved)")
                                                                                         : QString()));
    lr::fileio::DataSpectrum shown = it.data;
    shown.source = it.path;
    for (const auto& kv : lr::loaded::Set::details(shown)) add(kv.first, kv.second);
}

// ------------------------------------------------------------------------------------------------ menu
void SpectrumBrowser::showMenu(const QPoint& pos) {
    QListWidgetItem* li = m_list->itemAt(pos);
    if (!li) return;
    const int row = m_list->row(li);
    m_list->setCurrentRow(row);
    QMenu m(this);
    fillMenu(m, row);
    m.exec(m_list->viewport()->mapToGlobal(pos));
}

void SpectrumBrowser::fillMenu(QMenu& m, int row) {
    if (row < 0 || row >= count()) return;
    const lr::loaded::Item& it = m_set.at(row);
    m.addAction(QStringLiteral("Colour…"), this, [this, row] {
        const QColor c = QColorDialog::getColor(colorOf(row), this, QStringLiteral("Colour"));
        if (c.isValid()) setColor(row, c);
    });
    QMenu* w = m.addMenu(QStringLiteral("Line width"));
    for (const auto& [label, px] : std::vector<std::pair<QString, double>>{
             {QStringLiteral("Thin"), 1.0}, {QStringLiteral("Normal"), 1.4}, {QStringLiteral("Thick"), 2.5},
             {QStringLiteral("Very thick"), 4.0}}) {
        QAction* a = w->addAction(label, this, [this, row, px = px] { setWidth(row, px); });
        a->setCheckable(true);
        a->setChecked(std::abs(it.width - px) < 0.05);
    }
    m.addAction(it.shown ? QStringLiteral("Hide in plot") : QStringLiteral("Show in plot"), this,
                [this, row, on = !it.shown] { setShown(row, on); });
    m.addSeparator();
    QMenu* p = m.addMenu(QStringLiteral("Process"));
    if (m_baseline) {
        const lr::loaded::Operation b = m_baseline();
        p->addAction(QStringLiteral("Subtract %1").arg(b.text), this, [this, row, b] { apply(row, b); });
    }
    p->addAction(QStringLiteral("Normalise to maximum"), this, [this, row] { apply(row, lr::loaded::normaliseOp("max")); });
    p->addAction(QStringLiteral("Normalise to area"), this, [this, row] { apply(row, lr::loaded::normaliseOp("area")); });
    p->addAction(QStringLiteral("Smooth (Savitzky-Golay, 9 points)"), this, [this, row] { apply(row, lr::loaded::smoothOp(9)); });
    p->addAction(QStringLiteral("Remove spikes"), this, [this, row] { apply(row, lr::loaded::despikeOp()); });
    p->addSeparator();
    QAction* undo = p->addAction(QStringLiteral("Undo processing"), this, [this, row] { revert(row); });
    undo->setEnabled(!it.steps.empty());
    m.addSeparator();
    QAction* sv = m.addAction(QStringLiteral("Save"), this, [this, row] { save(row); });
    sv->setEnabled(it.dirty || it.path.isEmpty());
    m.addAction(QStringLiteral("Save as…"), this, [this, row] { saveAs(row); });
    m.addSeparator();
    m.addAction(QStringLiteral("Unload"), this, [this, row] { unload(row); });
    m.addAction(QStringLiteral("Unload all"), this, &SpectrumBrowser::unloadAll);
}

void SpectrumBrowser::warn(const QString& title, const QString& text) {
    emit message(QStringLiteral("%1: %2").arg(title, text));
    if (dialogsEnabled()) QMessageBox::warning(this, title, text);
}

}  // namespace lr::gui
