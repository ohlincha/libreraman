#include "setcommand.h"
#include "measurepage.h"
#include "acquiredialogs.h"

#include "focuswindow.h"

#include "plotwidget.h"
#include "spectrumbrowser.h"
#include "statusstrip.h"
#include "theme.h"

#include "core/acqcheck.h"
#include "core/molly.h"
#include "core/peaks.h"
#include "core/processing.h"
#include "core/pyformat.h"
#include "core/response.h"

#include <QButtonGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QInputDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSettings>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimeEdit>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace lr::gui {

namespace {
constexpr char kSampleKey[] = "measure/sample";   // last sample name (#7)

QFormLayout* form(QWidget* parent) {                  // Python form()
    auto* f = new QFormLayout(parent);
    f->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    f->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    f->setRowWrapPolicy(QFormLayout::DontWrapRows);
    f->setHorizontalSpacing(8);
    return f;
}

QGroupBox* box(const QString& title) {                // Python box()
    auto* g = new QGroupBox(title);
    g->setStyleSheet(theme::groupBoxStyle());
    return g;
}

QDoubleSpinBox* doubleBox(int decimals, double lo, double hi, double value, const QString& suffix = {}) {
    auto* b = new QDoubleSpinBox;
    b->setDecimals(decimals);
    b->setRange(lo, hi);
    b->setValue(value);
    b->setSuffix(suffix);
    return b;
}

QSpinBox* intBox(int lo, int hi, int value) {
    auto* b = new QSpinBox;
    b->setRange(lo, hi);
    b->setValue(value);
    return b;
}

double unitSeconds(const QString& unit) {
    if (unit == QLatin1String("min"))
        return 60;
    if (unit == QLatin1String("h"))
        return 3600;
    return 1;
}

std::size_t nearestIndex(const Vec& x, double v) {    // np.argmin(np.abs(x - v))
    std::size_t best = 0;
    double d = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < x.size(); ++i)
        if (std::abs(x[i] - v) < d) {
            d = std::abs(x[i] - v);
            best = i;
        }
    return best;
}

// The processing chain on a measured spectrum; with s.intensity first the instrument's intensity correction.
std::pair<Vec, Vec> processSafe(const lr::Spectrum& sp, const lr::processing::Settings& s) {
    const Vec& x = sp.shift;
    const Vec& y = sp.intensity;
    try {
        if (s.intensity)
            return lr::processing::process(
                x, lr::response::corrected(x, y, sp.metaValue(QLatin1String(lr::response::kSerialKey)), sp.channel), s);
        return lr::processing::process(x, y, s);
    } catch (const std::exception&) {              // e.g. too few points for the smoothing window
        return {y, Vec(y.size(), 0.0)};
    }
}

QString cm1(double v) { return QStringLiteral("%1 cm⁻¹").arg(v, 0, 'f', 0); }

}  // namespace

// The 12 highest peaks of pick(x, y, snr=8, xmin=150), listed by position, on the useful range only (the noise
// level is then also estimated there, not on the junk beyond the detector range). (The Python version kept the
// first 12 by position, which dropped the strong high-shift bands of band-rich spectra such as polystyrene.)
Vec MeasurePage::pickPeaks(const Vec& x, const Vec& y) {
    Vec xs, ys;
    const std::size_t n = std::min(x.size(), y.size());
    for (std::size_t i = 0; i < n; ++i)
        if (x[i] >= kUsefulMin && x[i] <= kUsefulMax && std::isfinite(y[i])) {
            xs.push_back(x[i]);
            ys.push_back(y[i]);
        }
    Vec out;
    if (xs.size() < 16)
        return out;
    try {
        auto pk = lr::peaks::pick(xs, ys, 8.0, 2.0, false, kPeakMin, kUsefulMax);
        std::stable_sort(pk.begin(), pk.end(), [](const auto& a, const auto& b) { return a.height > b.height; });
        if (pk.size() > 12)
            pk.resize(12);
        for (const auto& p : pk)
            out.push_back(p.position);
        std::sort(out.begin(), out.end());
    } catch (const std::exception&) {
    }
    return out;
}

// ============================================================================================ construction
MeasurePage::MeasurePage(Controller* ctl, QWidget* parent) : Page(parent), m_ctl(ctl) {
    setController(ctl);
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(6, 2, 6, 4);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(4);

    // live spectrum
    m_plot = new PlotWidget;
    m_plot->setToolTip(PlotWidget::navigationHelp());
    m_plot->setLabel(Axis::Bottom, QStringLiteral("Raman shift (cm⁻¹)"));
    m_plot->setLabel(Axis::Left, QStringLiteral("Intensity (counts)"));
    m_plot->setGrid(true, true);
    m_plot->setHomeXRange(150, 3500);
    m_plot->setXRange(150, 3500);
    m_plot->setHeadroom(0.18);
    const PlotPalette& pal = m_plot->plotPalette();
    for (int i = 0; i < kFaded; ++i) {                // faded previous spectra, oldest most transparent
        QColor c = pal.previous;
        c.setAlpha(35 + 60 * i / std::max(1, kFaded - 1));
        Curve* old = m_plot->addCurve(QPen(c, 1));
        old->setAutoScale(false);
        old->setZValue(-1);
        m_oldCurves.push_back(old);
    }
    m_baseCurve = m_plot->addCurve(QPen(pal.baseline, 1.2, Qt::DashLine));
    m_baseCurve->setAutoScale(false);
    m_curve = m_plot->addCurve(QPen(pal.main, 1.6));
    m_plot->setLegendVisible(true);                     // names: sample + time (which trace is which)
    m_peakLabels = m_plot->addPeakLabels();
    connect(m_plot, &PlotWidget::rightClicked, this, &MeasurePage::spectrumMenu);
    connect(m_plot, &PlotWidget::autoRangeRequested, this, &MeasurePage::redraw);
    {   // baseline and what is shown, right above the plot: visible on any screen (not in the settings column)
        auto* plotBox = new QWidget;
        auto* pv = new QVBoxLayout(plotBox);
        pv->setContentsMargins(0, 0, 0, 0);
        pv->setSpacing(2);
        m_plotBar = new QHBoxLayout;
        pv->addLayout(m_plotBar);
        pv->addWidget(m_plot, 1);
        m_allPlot = new PlotWidget;
        m_allPlot->setObjectName(QStringLiteral("allLoadedPlot"));
        m_allPlot->setToolTip(PlotWidget::navigationHelp());
        m_allPlot->setLabel(Axis::Bottom, QStringLiteral("Raman shift (cm⁻¹)"));
        m_allPlot->setLabel(Axis::Left, QStringLiteral("Intensity"));
        m_allPlot->setGrid(true, true);
        m_allPlot->setHomeXRange(150, 3500);
        m_allPlot->setXRange(150, 3500);
        m_allPlot->setHeadroom(0.08);
        m_allPlot->setLegendVisible(true);
        connect(m_allPlot, &PlotWidget::rightClicked, this, &MeasurePage::allMenu);
        m_tabs = new QTabWidget;
        m_tabs->setObjectName(QStringLiteral("plotTabs"));
        m_tabs->setDocumentMode(true);
        m_tabs->addTab(plotBox, QStringLiteral("Latest"));
        m_tabs->addTab(m_allPlot, QStringLiteral("All loaded"));
        m_tabs->setTabToolTip(0, QStringLiteral("The newest spectrum"));
        m_tabs->setTabToolTip(1, QStringLiteral("Every spectrum shown in the Spectra list"));
        m_allTimer = new QTimer(this);
        m_allTimer->setSingleShot(true);
        m_allTimer->setInterval(kMinRedrawMs);
        connect(m_allTimer, &QTimer::timeout, this, &MeasurePage::redrawAll);
        connect(m_tabs, &QTabWidget::currentChanged, this, [this](int i) {
            if (i == 1) redrawAll();
        });
        grid->addWidget(m_tabs, 0, 0, 1, 3);
    }

    // series box
    auto* sb = box(QStringLiteral("Series"));
    QFormLayout* f = form(sb);
    m_lblN = new QLabel(QStringLiteral("—"));
    m_lblNext = new QLabel(QStringLiteral("—"));
    m_lblElapsed = new QLabel(QStringLiteral("—"));
    m_lblEnd = new QLabel(QStringLiteral("—"));
    m_bar = new QProgressBar;
    m_bar->setValue(0);
    f->addRow(QStringLiteral("Spectrum"), m_lblN);
    f->addRow(QStringLiteral("Next spectrum in"), m_lblNext);
    f->addRow(QStringLiteral("Series elapsed"), m_lblElapsed);
    f->addRow(QStringLiteral("Series ends"), m_lblEnd);
    f->addRow(m_bar);
    grid->addWidget(sb, 1, 0);

    // trend
    auto* tb = box(QStringLiteral("Trend"));
    auto* tl = new QVBoxLayout(tb);
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel(QStringLiteral("Band at")));
    m_band = intBox(100, 4000, 1000);
    m_band->setSuffix(QStringLiteral(" cm⁻¹"));
    m_band->setToolTip(QStringLiteral("Band followed in the trend (default: the tallest peak)"));
    connect(m_band, &QSpinBox::valueChanged, this, &MeasurePage::recomputeTrend);
    connect(m_band, &QSpinBox::editingFinished, this, [this] { m_bandAuto = false; });
    row->addWidget(m_band);
    m_peakBtn = new QToolButton;
    m_peakBtn->setText(QStringLiteral("peaks ▾"));
    m_peakBtn->setPopupMode(QToolButton::InstantPopup);
    m_peakMenu = new QMenu(m_peakBtn);
    m_peakBtn->setMenu(m_peakMenu);
    connect(m_peakMenu, &QMenu::aboutToShow, this, &MeasurePage::fillPeakMenu);
    row->addWidget(m_peakBtn);
    m_trendMode = new QComboBox;
    m_trendMode->addItems({QStringLiteral("trend"), QStringLiteral("waterfall")});
    connect(m_trendMode, &QComboBox::currentIndexChanged, this, [this] {
        m_tplot->setAutoX(true);
        m_tplot->setAutoY(true);
        redrawTrend();
    });
    row->addWidget(m_trendMode);
    row->addStretch();
    tl->addLayout(row);
    m_tplot = new PlotWidget;
    m_tplot->setToolTip(PlotWidget::navigationHelp());
    m_tplot->setMinimumHeight(90);
    m_tplot->setGrid(true, true);
    m_tplot->setHeadroom(0.08);
    tl->addWidget(m_tplot);
    grid->addWidget(tb, 1, 1, 1, 2);

    // detector + last spectrum
    auto* db = box(QStringLiteral("Detector"));
    f = form(db);
    m_fill = new QProgressBar;
    m_fill->setTextVisible(false);                    // (not drawn by every style, e.g. macOS: own label)
    m_fill->setValue(0);
    m_fill->setMaximumHeight(16);
    m_fillPct = new QLabel(QStringLiteral("—"));
    m_fillPct->setMinimumWidth(QFontMetrics(m_fillPct->font()).horizontalAdvance(QStringLiteral("100 %  ")));
    m_fillPct->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_fillPct->setToolTip(QStringLiteral("Highest raw signal, % of the detector maximum (65535 counts)"));
    auto* fillRow = m_fillRow = new QHBoxLayout;
    fillRow->addWidget(m_fill, 1);
    fillRow->addWidget(m_fillPct);
    m_lblDark = new QLabel(QStringLiteral("—"));
    m_lblSat = new QLabel(QStringLiteral("—"));
    m_lblFluor = new QLabel(QStringLiteral("—"));
    m_lblFluor->setWordWrap(true);
    f->addRow(QStringLiteral("Signal (of max.)"), fillRow);
    f->addRow(QStringLiteral("Mean dark level"), m_lblDark);
    f->addRow(QStringLiteral("Saturation"), m_lblSat);
    f->addRow(QStringLiteral("Fluorescence"), m_lblFluor);
    // laser-damage check (#9): runs on every multi-scan spectrum; the row only appears when it fires
    m_lblDamage = new QLabel;
    m_lblDamage->setWordWrap(true);
    m_lblDamage->setObjectName(QStringLiteral("damageNote"));
    f->addRow(QStringLiteral("Laser damage"), m_lblDamage);
    f->setRowVisible(m_lblDamage, false);
    m_detForm = f;
    grid->addWidget(db, 2, 0);
    auto* lb = box(QStringLiteral("Last spectrum"));
    f = form(lb);
    m_lblTime = new QLabel(QStringLiteral("—"));
    m_lblSet = new QLabel(QStringLiteral("—"));
    m_lblPeaks = new QLabel(QStringLiteral("—"));
    m_lblPeaks->setWordWrap(true);
    m_moreBtn = new QToolButton;
    m_moreBtn->setText(QStringLiteral("⋯"));
    m_moreBtn->setToolTip(QStringLiteral("Add to library…, Clear"));
    m_moreBtn->setPopupMode(QToolButton::InstantPopup);
    m_moreBtn->setAutoRaise(true);
    m_moreBtn->setStyleSheet(QStringLiteral("QToolButton { font-size: 13pt; font-weight: bold; padding: 0 6px; }"
                                            " QToolButton::menu-indicator { image: none; width: 0px; }"));
    m_moreMenu = new QMenu(m_moreBtn);
    m_moreBtn->setMenu(m_moreMenu);
    connect(m_moreMenu, &QMenu::aboutToShow, this, [this] {
        m_moreMenu->clear();
        fillMoreMenu(m_moreMenu);
    });
    fillMoreMenu(m_moreMenu);
    auto* timeRow = new QHBoxLayout;
    timeRow->setContentsMargins(0, 0, 0, 0);
    timeRow->addWidget(m_lblTime, 1);
    m_addLibBtn = new QPushButton(QStringLiteral("Add to library…"));
    m_addLibBtn->setToolTip(QStringLiteral("Store the last spectrum in your spectral library (Library area)"));
    m_addLibBtn->setEnabled(false);
    connect(m_addLibBtn, &QPushButton::clicked, this, &MeasurePage::addLastToLibrary);
    timeRow->addWidget(m_addLibBtn);
    timeRow->addWidget(m_moreBtn);
    f->addRow(QStringLiteral("Time"), timeRow);
    f->addRow(QStringLiteral("Settings"), m_lblSet);
    f->addRow(QStringLiteral("Peaks (cm⁻¹)"), m_lblPeaks);
    grid->addWidget(lb, 2, 1, 1, 2);

    grid->addWidget(buildSettingsPanel(), 0, 3, 3, 1);
    grid->setColumnStretch(0, 2);
    grid->setColumnStretch(1, 2);
    grid->setColumnStretch(2, 1);
    grid->setColumnStretch(3, 0);
    grid->setRowStretch(0, 5);
    grid->setRowStretch(1, 2);
    grid->setRowStretch(2, 1);

    if (m_ctl) {
        connect(m_ctl, &Controller::seriesProgress, this, &MeasurePage::onSeriesProgress);
        connect(m_ctl, &Controller::busyChanged, this, &MeasurePage::setBusy);
    }
    setFolder(defaultFolder());
    m_folderAuto = true;
    m_redrawTimer = new QTimer(this);
    m_redrawTimer->setSingleShot(true);
    connect(m_redrawTimer, &QTimer::timeout, this, &MeasurePage::flushRedraw);
    m_sinceRedraw.start();
    updateMinInterval();
    redrawTrend();
    if (m_ctl) {
        connect(m_ctl, &Controller::kindChanged, this, [this] { setMolly(m_ctl->kind() == Controller::Kind::Molly); });
        if (m_ctl->kind() == Controller::Kind::Molly)
            setMolly(true);
    }
    setCommands("measure", {
        {m_plot, "plot"}, {m_allPlot, "all-loaded-plot"}, {m_tplot, "trend-plot"}, {m_band, "trend-band"}, {m_trendMode, "trend-view"},
        {m_moreBtn, "last-spectrum-menu"}, {m_addLibBtn, "add-to-library"}, {m_comment, "comment"}, {m_tabs, "tab"},
        {m_interval, "series-interval"}, {m_intervalUnit, "series-interval-unit"}, {m_count, "series-number-of-spectra"},
        {m_duration, "series-duration"}, {m_stopBy, "series-stop-after"}, {m_start, "series-start"}, {m_startAt, "series-start-time"},
        {m_seriesOn, "series"}, {m_fastest, "series-as-fast-as-possible"}, {m_baseline, "baseline"}, {m_showBaseline, "show-baseline"},
        {m_showEarlier, "show-earlier-spectra"}, {m_show, "spectrum-shown"}, {m_sample, "name"}, {m_background, "dark-spectrum"},
        {m_acq, "acquisition-time"}});
}

void MeasurePage::setMolly(bool on) {
    m_molly = on;
    m_mollyAuto->setVisible(on);
    for (QWidget* w : std::initializer_list<QWidget*>{m_lblPrebleach, m_prebleach, m_lblBackground, m_background,
                                                      m_lblLaser, m_channel, m_focusBtn, m_fastest})
        w->setVisible(!on);
    m_lblExposure->setText(on ? QStringLiteral("Integration") : QStringLiteral("Exposure"));
    m_lblAcq->setText(QStringLiteral("In total"));
    m_acq->setToolTip(on ? QStringLiteral("Integration × scans (one spectrum takes about 2 s + 11 × this)")
                         : QStringLiteral("Total acquisition time = exposure × scans"));
    m_exposure->setMaximum(on ? lr::molly::kMaxIntegrationS : 600);   // (Molly: about 2 s + 11 × integration × scans)
    m_averages->setMaximum(on ? lr::molly::kMaxScans : 10000);
    m_detForm->setRowVisible(m_fillRow, !on);           // Molly returns finished spectra: no raw counts
    m_detForm->setRowVisible(m_lblDark, !on);
    updateMinInterval();
}

QWidget* MeasurePage::buildSettingsPanel() {
    auto* outer = new QWidget;
    outer->setFixedWidth(380);                      // 1536×864 at 125 % (1229 px wide) fits
    auto* ov = new QVBoxLayout(outer);
    ov->setContentsMargins(0, 0, 0, 0);
    ov->setSpacing(3);
    m_btnOnce = new QPushButton(QStringLiteral("▶  MEASURE"));
    m_btnSeries = new QPushButton(QStringLiteral("⟳  START SERIES"));
    m_btnStop = new QPushButton(QStringLiteral("■  Stop"));
    m_btnPause = new QPushButton(QStringLiteral("❚❚  Pause"));
    m_btnOnce->setStyleSheet(theme::bigButtonStyle(theme::Action::Measure));
    m_btnSeries->setStyleSheet(theme::bigButtonStyle(theme::Action::Series));
    for (QPushButton* b : {m_btnOnce, m_btnSeries})
        b->setMinimumHeight(40);
    for (QPushButton* b : {m_btnStop, m_btnPause})
        b->setMinimumHeight(28);
    m_btnOnce->setToolTip(QStringLiteral("Take one spectrum with the settings below"));
    m_btnSeries->setToolTip(QStringLiteral("Start the time series set up below"));
    m_btnStop->setToolTip(QStringLiteral("Stop the measurement; the laser goes off at once"));
    m_btnPause->setToolTip(QStringLiteral("Pause the series before its next spectrum; press again to continue"));
    m_btnPause->setCheckable(true);
    m_btnClear = new QPushButton(QStringLiteral("Clear"));
    m_btnClear->setMinimumHeight(40);
    m_btnClear->setToolTip(QStringLiteral("Clear the plot, the trend and the panels below (saved files are kept)"));
    connect(m_btnClear, &QPushButton::clicked, this, &MeasurePage::clearAll);
    connect(m_btnOnce, &QPushButton::clicked, this, &MeasurePage::measureOnce);
    connect(m_btnSeries, &QPushButton::clicked, this, &MeasurePage::startSeries);
    connect(m_btnStop, &QPushButton::clicked, this, [this] {
        if (m_ctl)
            m_ctl->stop();
    });
    connect(m_btnPause, &QPushButton::toggled, this, [this](bool on) {
        m_btnPause->setText(on ? QStringLiteral("▶  Resume") : QStringLiteral("❚❚  Pause"));
        if (m_ctl)
            m_ctl->setPaused(on);
    });
    ov->addWidget(m_btnOnce);
    auto* seriesRow = new QHBoxLayout;          // START SERIES at half width, Clear beside it
    seriesRow->addWidget(m_btnSeries, 1);
    seriesRow->addWidget(m_btnClear, 1);
    ov->addLayout(seriesRow);
    auto* focusBtn = m_focusBtn = new QPushButton(QStringLiteral("◎  Focus…"));
    focusBtn->setObjectName(QStringLiteral("focus"));
    focusBtn->setMinimumHeight(28);
    focusBtn->setToolTip(QStringLiteral("Live spectra with the laser on, to set the sample distance"));
    connect(focusBtn, &QPushButton::clicked, this, &MeasurePage::openFocus);
    auto* stopRow = new QHBoxLayout;                // Stop, Pause and Focus in one row (Molly: no Focus)
    stopRow->addWidget(m_btnStop, 2);
    stopRow->addWidget(m_btnPause, 1);
    stopRow->addWidget(focusBtn, 1);
    ov->addLayout(stopRow);

    auto* scroll = m_settingsScroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* w = new QWidget;
    scroll->setWidget(w);
    ov->addWidget(scroll, 1);
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 8, 0);
    v->setSpacing(2);

    // ---- sample
    QGroupBox* s = box(QStringLiteral("Sample"));
    auto* g = new QGridLayout(s);
    g->setHorizontalSpacing(6);
    g->setVerticalSpacing(4);
    m_sample = new QLineEdit(QSettings().value(QLatin1String(kSampleKey)).toString());
    m_sample->setToolTip(QStringLiteral("Sample name (used in the file names)"));
    connect(m_sample, &QLineEdit::editingFinished, this, [this] {
        const QString n = m_sample->text().trimmed();
        if (!n.isEmpty()) QSettings().setValue(QLatin1String(kSampleKey), n);
    });
    m_folderLabel = new ElidedLabel;
    m_folderLabel->setStyleSheet(QStringLiteral("color: %1;").arg(theme::mutedText().name()));
    auto* change = new QToolButton;
    change->setText(QStringLiteral("Change…"));
    change->setToolTip(QStringLiteral("Folder for the spectra (default: a new folder for each day)"));
    connect(change, &QToolButton::clicked, this, &MeasurePage::browse);
    m_comment = new QLineEdit;
    m_comment->setObjectName(QStringLiteral("comment"));
        m_comment->setToolTip(QStringLiteral("Free text saved in the file of each spectrum measured"));
    m_comment->setClearButtonEnabled(true);
    m_comment->setPlaceholderText(QStringLiteral("comment"));
    m_sample->setPlaceholderText(QStringLiteral("sample name"));
    auto* nameRow = new QHBoxLayout;                 // name and comment in one row (the column must not scroll)
    nameRow->setSpacing(4);
    nameRow->addWidget(m_sample, 4);
    nameRow->addWidget(m_comment, 5);
    g->addWidget(new QLabel(QStringLiteral("Sample")), 0, 0);
    g->addLayout(nameRow, 0, 1, 1, 2);
    g->addWidget(new QLabel(QStringLiteral("Saved in")), 1, 0);
    g->addWidget(m_folderLabel, 1, 1);
    g->addWidget(change, 1, 2);
    g->setColumnStretch(1, 1);
    v->addWidget(s);

    // ---- spectrum (two compact columns)
    s = box(QStringLiteral("Spectrum"));
    g = new QGridLayout(s);
    g->setHorizontalSpacing(4);
    g->setVerticalSpacing(4);
    m_exposure = doubleBox(2, 0.01, 600, 1.0, QStringLiteral(" s"));
    m_averages = intBox(1, 10000, 3);
    m_averages->setToolTip(QStringLiteral("Number of scans averaged into one spectrum"));
    m_acq = doubleBox(1, 0.01, 36000, 3.0, QStringLiteral(" s"));
    m_acq->setToolTip(QStringLiteral("Total acquisition time = exposure × scans"));
    m_prebleach = doubleBox(0, 0, 3600, 0, QStringLiteral(" s"));
    m_prebleach->setToolTip(QStringLiteral("Laser on for this long before measuring, to bleach fluorescence"));
    auto fromScans = [this] {
        if (m_sync)
            return;
        m_sync = true;
        m_acq->setValue(m_exposure->value() * m_averages->value());
        m_sync = false;
    };
    auto fromAcq = [this] {
        if (m_sync)
            return;
        m_sync = true;
        m_averages->setValue(std::max(1, int(std::lround(m_acq->value() / m_exposure->value()))));
        m_sync = false;
    };
    connect(m_exposure, &QDoubleSpinBox::valueChanged, this, fromScans);
    connect(m_averages, &QSpinBox::valueChanged, this, fromScans);
    connect(m_acq, &QDoubleSpinBox::valueChanged, this, fromAcq);
    m_background = new QComboBox;
    m_background->addItems({QStringLiteral("each spectrum"), QStringLiteral("once (series)"), QStringLiteral("none")});
    m_background->setToolTip(QStringLiteral("Laser-off background subtracted: with each spectrum, once per series, or none"));
    m_channel = new QComboBox;
    m_channel->addItems({QStringLiteral("532 nm"), QStringLiteral("1064 nm")});
    g->addWidget(m_lblExposure = new QLabel(QStringLiteral("Exposure")), 0, 0);
    g->addWidget(m_exposure, 0, 1);
    g->addWidget(new QLabel(QStringLiteral("Scans")), 0, 2);
    g->addWidget(m_averages, 0, 3);
    m_lblAcq = new QLabel(QStringLiteral("In total"));
    g->addWidget(m_lblAcq, 1, 0);
    g->addWidget(m_acq, 1, 1);
    g->addWidget(m_lblPrebleach = new QLabel(QStringLiteral("Pre-bleach")), 1, 2);
    g->addWidget(m_prebleach, 1, 3);
    g->addWidget(m_lblBackground = new QLabel(QStringLiteral("Background")), 2, 0);
    g->addWidget(m_background, 2, 1);
    g->addWidget(m_lblLaser = new QLabel(QStringLiteral("Laser")), 2, 2);
    g->addWidget(m_channel, 2, 3);
    // Molly (in place of Pre-bleach): the device chooses integration time and scans unless unticked
    m_mollyAuto = new QCheckBox(QStringLiteral("automatic"));
    m_mollyAuto->setObjectName(QStringLiteral("mollyAutomatic"));
    m_mollyAuto->setChecked(true);
    m_mollyAuto->setToolTip(QStringLiteral("The instrument chooses integration time and scans"));
    g->addWidget(m_mollyAuto, 1, 2, 1, 2);
    m_mollyAuto->setVisible(false);
    connect(m_mollyAuto, &QCheckBox::toggled, this, &MeasurePage::updateMinInterval);
    g->setColumnStretch(1, 3);                     // (Background's entries are the longest)
    g->setColumnStretch(3, 2);
    v->addWidget(s);

    // ---- time series
    s = box(QStringLiteral("Time series"));
    QFormLayout* fl = form(s);
    m_seriesOn = new QCheckBox(QStringLiteral("measure repeatedly"));
    m_seriesOn->setChecked(true);
    m_seriesOn->setToolTip(QStringLiteral("Enables START SERIES and the settings below"));
    m_interval = doubleBox(1, 0.1, 100000, 5);
    m_intervalUnit = new QComboBox;
    m_intervalUnit->addItems({QStringLiteral("s"), QStringLiteral("min"), QStringLiteral("h")});
    m_intervalUnit->setCurrentText(QStringLiteral("min"));
    auto* irow = new QHBoxLayout;
    irow->addWidget(m_interval, 1);
    irow->addWidget(m_intervalUnit);
    m_stopBy = new QComboBox;
    m_stopBy->addItems({QStringLiteral("number of spectra"), QStringLiteral("duration (h)")});
    m_count = intBox(1, 100000, 60);
    m_duration = doubleBox(1, 0.01, 1000, 5, QStringLiteral(" h"));
    m_start = new QComboBox;
    m_start->addItems({QStringLiteral("now"), QStringLiteral("in 1 min"), QStringLiteral("in 10 min"),
                       QStringLiteral("in 1 h"), QStringLiteral("at")});
    m_startAt = new QTimeEdit(QTime::currentTime().addSecs(3600));
    m_startAt->setDisplayFormat(QStringLiteral("HH:mm"));
    m_startAt->setToolTip(QStringLiteral("Start time (today, or tomorrow if it has passed)"));
    auto* srow = new QHBoxLayout;
    srow->addWidget(m_start, 1);
    srow->addWidget(m_startAt);
    m_fastest = new QCheckBox(QStringLiteral("as fast as possible (laser stays on)"));
    m_fastest->setToolTip(QStringLiteral("Back-to-back spectra; background taken once at the start"));
    m_minLabel = new QLabel;
    fl->addRow(m_seriesOn);
    fl->addRow(m_fastest);
    fl->addRow(QStringLiteral("Every"), irow);
    fl->addRow(QString(), m_minLabel);
    auto* endRow = new QHBoxLayout;                 // what Stop after counts, beside it (the other one hidden)
    endRow->addWidget(m_stopBy, 3);
    endRow->addWidget(m_count, 2);
    endRow->addWidget(m_duration, 2);
    fl->addRow(QStringLiteral("Stop after"), endRow);
    fl->addRow(QStringLiteral("Start"), srow);
    connect(m_exposure, &QDoubleSpinBox::valueChanged, this, &MeasurePage::updateMinInterval);
    connect(m_averages, &QSpinBox::valueChanged, this, &MeasurePage::updateMinInterval);
    connect(m_interval, &QDoubleSpinBox::valueChanged, this, &MeasurePage::updateMinInterval);
    connect(m_prebleach, &QDoubleSpinBox::valueChanged, this, &MeasurePage::updateMinInterval);
    connect(m_background, &QComboBox::currentIndexChanged, this, &MeasurePage::updateMinInterval);
    connect(m_intervalUnit, &QComboBox::currentIndexChanged, this, &MeasurePage::updateMinInterval);
    connect(m_fastest, &QCheckBox::toggled, this, &MeasurePage::updateMinInterval);
    connect(m_seriesOn, &QCheckBox::toggled, this, &MeasurePage::updateEnabled);
    connect(m_stopBy, &QComboBox::currentIndexChanged, this, &MeasurePage::updateEnabled);
    connect(m_start, &QComboBox::currentIndexChanged, this, &MeasurePage::updateEnabled);
    v->addWidget(s);

    // ---- processing (collapsed by default: the defaults suit most measurements, and the column must fit
    // low screens without scrolling)
    m_procToggle = new QToolButton;
    m_procToggle->setText(QStringLiteral("Processing"));
    m_procToggle->setCheckable(true);
    m_procToggle->setChecked(false);
    m_procToggle->setArrowType(Qt::RightArrow);
    m_procToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_procToggle->setAutoRaise(true);
    m_procToggle->setStyleSheet(QStringLiteral("QToolButton { font-weight: bold; border: none; }"));
    m_procToggle->setToolTip(QStringLiteral("Cosmic rays, smoothing, intensity correction, normalisation, derivative"));
    v->addWidget(m_procToggle);
    s = box(QString());
    m_procBody = s;
    s->setVisible(false);
    connect(m_procToggle, &QToolButton::toggled, this, [this](bool on) {
        m_procToggle->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
        m_procBody->setVisible(on);
    });
    fl = form(s);
    m_baseline = new QComboBox;
    int snip = 0;
    for (const auto& [key, desc] : lr::processing::baselines()) {
        if (key == QLatin1String("arpls"))
            snip = m_baseline->count();
        QString name = desc;                              // the list is narrow: the usual short names
        if (key == QLatin1String("arpls")) name = QStringLiteral("arPLS");
        else if (key == QLatin1String("als")) name = QStringLiteral("ALS (Eilers)");
        else if (key == QLatin1String("none")) name = QStringLiteral("none");
        else if (key == QLatin1String("snip")) name = QStringLiteral("SNIP");
        else if (key == QLatin1String("snip4")) name = QStringLiteral("SNIP, 4th order");
        m_baseline->addItem(name, key);
        m_baseline->setItemData(m_baseline->count() - 1, desc, Qt::ToolTipRole);
    }
    m_baseline->setCurrentIndex(snip);
    m_baseline->setToolTip(QStringLiteral("<p>Baseline method. arPLS (asymmetrically reweighted penalized least squares) suits most samples.</p>"));
    m_normalise = new QComboBox;
    m_normalise->addItems({QStringLiteral("none"), QStringLiteral("max"), QStringLiteral("area")});
    m_derivative = new QComboBox;
    m_derivative->addItems({QStringLiteral("none"), QStringLiteral("1st"), QStringLiteral("2nd")});
    m_derivative->setToolTip(QStringLiteral("Savitzky–Golay derivative (after baseline correction)"));
    m_strength = new QSlider(Qt::Horizontal);
    m_strength->setRange(0, 100);
    m_strength->setValue(60);
    m_strength->setToolTip(QStringLiteral("Baseline stiffness, 0 (follows the spectrum) to 10 (nearly straight)"));
    m_strength->setMinimumWidth(60);       // laptop screens: the bar must not squeeze the slider away
    m_strength->setMaximumWidth(120);
    // the long method names (popup) must not widen the bar and push the right-hand panel off the window
    m_baseline->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_baseline->setMinimumContentsLength(6);   // (wider fonts: the strip must still fit 1229 px)
    {   // wider screens: up to the longest name
        int w = 0;
        for (int i = 0; i < m_baseline->count(); ++i)
            w = std::max(w, m_baseline->fontMetrics().horizontalAdvance(m_baseline->itemText(i)));
        m_baseline->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_baseline->setMaximumWidth(w + 40);
    }
    m_despike = new QCheckBox(QStringLiteral("remove cosmic rays"));
    m_despike->setChecked(true);
    m_despike->setToolTip(QStringLiteral("In a single scan this also lowers real bands with a FWHM of 2 pixels or less."));
    m_smoothing = new QCheckBox(QStringLiteral("smooth (Savitzky–Golay)"));
    m_intensity = new QCheckBox(QStringLiteral("intensity correction"));
    m_intensity->setToolTip(QStringLiteral("<p>Correct for the instrument's spectral sensitivity (Calibration page, tab "
                                           "<i>Intensity</i>)</p>"));
    m_show = new QComboBox;                            // what is drawn: the data as measured, corrected, or both
    m_show->setObjectName(QStringLiteral("showMode"));
    m_show->addItems({QStringLiteral("raw"), QStringLiteral("corrected"), QStringLiteral("both")});
    m_show->setCurrentIndex(2);
    m_show->setToolTip(QStringLiteral("raw: as measured; corrected: after the processing; both: the data with the "
                                      "baseline"));
    connect(m_show, &QComboBox::currentIndexChanged, this, &MeasurePage::redraw);
    connect(m_baseline, &QComboBox::currentIndexChanged, this, &MeasurePage::processingChanged);
    connect(m_strength, &QSlider::valueChanged, this, &MeasurePage::processingChanged);
    connect(m_despike, &QCheckBox::toggled, this, &MeasurePage::processingChanged);
    connect(m_smoothing, &QCheckBox::toggled, this, &MeasurePage::processingChanged);
    connect(m_intensity, &QCheckBox::toggled, this, &MeasurePage::processingChanged);
    connect(m_normalise, &QComboBox::currentIndexChanged, this, &MeasurePage::processingChanged);
    connect(m_derivative, &QComboBox::currentIndexChanged, this, &MeasurePage::processingChanged);
    m_plotBar->addWidget(new QLabel(QStringLiteral("<b>Baseline</b>")));
    m_plotBar->addWidget(m_baseline);
    m_plotBar->addSpacing(4);
    m_strengthLabel = new QLabel(QStringLiteral("strength"));
    m_plotBar->addWidget(m_strengthLabel);
    m_plotBar->addWidget(m_strength);
    // polynomial: the slider is the order (1–10; processing strength = order − 1)
    auto strengthMode = [this](bool reset) {
        const bool poly = m_baseline->currentData().toString() == QLatin1String("polynomial");
        const QSignalBlocker b(m_strength);
        if (poly && m_strength->maximum() != 9) {
            m_strength->setRange(0, 9);
            m_strength->setPageStep(1);
            if (reset) m_strength->setValue(0);
        } else if (!poly && m_strength->maximum() != 100) {
            m_strength->setRange(0, 100);
            m_strength->setPageStep(10);
            if (reset) m_strength->setValue(60);
        }
        m_strengthLabel->setText(poly ? QStringLiteral("order %1").arg(m_strength->value() + 1) : QStringLiteral("strength"));
        m_strength->setToolTip(poly ? QStringLiteral("Polynomial order: 1 = straight line; higher orders bend more")
                                    : QStringLiteral("Baseline stiffness, 0 (follows the spectrum) to 10 (nearly straight)"));
    };
    connect(m_baseline, &QComboBox::currentIndexChanged, this, [this, strengthMode] {
        strengthMode(true);
        processingChanged();                            // with the reset slider
    });
    connect(m_strength, &QSlider::valueChanged, this, [strengthMode] { strengthMode(false); });
    m_plotBar->addSpacing(6);
    m_plotBar->addWidget(new QLabel(QStringLiteral("Show")));
    m_plotBar->addWidget(m_show);
    m_plotBar->addSpacing(6);
    {   // which curves besides the newest spectrum (remembered)
        const QSettings st;
        m_showBaseline = new QCheckBox(QStringLiteral("baseline"));
        m_showBaseline->setChecked(st.value(QStringLiteral("measure/showBaseline"), true).toBool());
        m_showBaseline->setToolTip(QStringLiteral("Show the baseline (dashed) with the spectrum (display <i>both</i>)"));
        m_showEarlier = new QCheckBox(QStringLiteral("earlier spectra"));
        m_showEarlier->setChecked(st.value(QStringLiteral("measure/showEarlier"), true).toBool());
        m_showEarlier->setToolTip(QStringLiteral("Show the previous spectra of the same sample, faded, behind the newest"));
        for (auto [box, key] : {std::pair{m_showBaseline, "measure/showBaseline"}, {m_showEarlier, "measure/showEarlier"}}) {
            const QString k = QString::fromLatin1(key);
            connect(box, &QCheckBox::toggled, this, [this, k](bool on) {
                QSettings().setValue(k, on);
                redraw();
            });
            m_plotBar->addWidget(box);
        }
    }
    m_plotBar->addStretch();
    fl->addRow(m_despike);
    fl->addRow(m_smoothing);
    fl->addRow(m_intensity);
    fl->addRow(QStringLiteral("Normalise"), m_normalise);
    fl->addRow(QStringLiteral("Derivative"), m_derivative);
    v->addWidget(s);

    for (QGroupBox* gb : w->findChildren<QGroupBox*>()) {   // compact boxes
        if (QLayout* l = gb->layout()) {
            l->setContentsMargins(6, 4, 6, 6);
            l->setSpacing(3);
        }
    }
    v->addStretch();
    for (QComboBox* cb : w->findChildren<QComboBox*>()) {   // long entries must not force the panel wider
        cb->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        cb->setMinimumContentsLength(8);
    }
    for (QLineEdit* le : w->findChildren<QLineEdit*>())
        le->setMinimumWidth(60);
    m_intervalUnit->setMinimumContentsLength(3);
    m_channel->setMinimumContentsLength(6);         // "532 nm": room for Background in the same row
    m_background->setMinimumContentsLength(6);      // (the Spectrum box fits the column with wider fonts too)
    m_start->setMinimumContentsLength(6);
    updateEnabled();
    return outer;
}

// ============================================================================================ settings
bool MeasurePage::damageNoteVisible() const { return m_detForm->isRowVisible(m_lblDamage); }

bool MeasurePage::prepareMeasurement() {
    if (!confirmSampleName())
        return false;
    if (m_folderAuto)                                  // a new folder each day while the program runs
        m_folder = defaultFolder(), showFolder();
    return true;
}

void MeasurePage::openSnrDialog() {
    if (!m_snrDialog)
        m_snrDialog = new SnrDialog(m_ctl, this, this);
    m_snrDialog->show();
    m_snrDialog->raise();
    m_snrDialog->activateWindow();
}

void MeasurePage::openRepeatDialog() {
    if (!m_repeatDialog)
        m_repeatDialog = new RepeatDialog(m_ctl, this, this);
    m_repeatDialog->show();
    m_repeatDialog->raise();
    m_repeatDialog->activateWindow();
}

void MeasurePage::openFocus() {
    if (!m_focus)
        m_focus = new FocusWindow(m_ctl, [this] { return m_folder; }, [this] { return channel(); }, this);
    m_focus->show();
    m_focus->raise();
    m_focus->activateWindow();
}

namespace {
QString& userSlug() {
    static QString s;
    return s;
}
}  // namespace

QString MeasurePage::dataRoot() {
    const QString env = qEnvironmentVariable("LIBRERAMAN_DATA_ROOT");   // tests
    return env.isEmpty() ? QDir(QDir::homePath()).filePath(QStringLiteral("Documents/LibreRaman")) : env;
}

void MeasurePage::setUserSlug(const QString& slug) { userSlug() = slug; }
QString MeasurePage::currentUserSlug() { return userSlug(); }

QString MeasurePage::defaultFolder(const QDate& day) {
    const QString user = userSlug().isEmpty() ? QString() : userSlug() + QLatin1Char('/');
    return dataRoot() + QLatin1Char('/') + user + day.toString(QStringLiteral("yyyy-MM-dd"));
}

bool MeasurePage::toolsRunning() const {
    return (m_focus && m_focus->running()) || (m_snrDialog && m_snrDialog->running()) ||
           (m_repeatDialog && m_repeatDialog->running());
}

void MeasurePage::closeTools() {
    for (QWidget* w : std::initializer_list<QWidget*>{m_focus, m_snrDialog, m_repeatDialog})
        if (w) {
            w->close();
            w->deleteLater();
        }
    m_focus = nullptr;
    m_snrDialog = nullptr;
    m_repeatDialog = nullptr;
}

void MeasurePage::useDefaultFolder() {
    m_folder = defaultFolder();
    m_folderAuto = true;
    showFolder();
}

void MeasurePage::setFolder(const QString& path) {
    m_folder = path;
    m_folderAuto = false;
    showFolder();
}

void MeasurePage::showFolder() {
    const QString home = QDir::homePath();
    QString shown = QDir::toNativeSeparators(m_folder);
    if (m_folder.startsWith(home))
        shown = QStringLiteral("~") + QDir::toNativeSeparators(m_folder.mid(home.size()));
    m_folderLabel->setFullText(shown);
    m_folderLabel->setToolTip(QDir::toNativeSeparators(m_folder));
}

void MeasurePage::resizeEvent(QResizeEvent* e) {
    Page::resizeEvent(e);
    showFolder();
}

void MeasurePage::browse() {
    const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("Data folder"), m_folder);
    if (!d.isEmpty())
        setFolder(d);
}

int MeasurePage::channel() const {
    if (m_molly)
        return 0;                                      // both lasers: no channel to choose
    return m_channel->currentIndex() == 1 ? 1064 : 532;
}

MeasureSettings MeasurePage::measureSettings() const {
    MeasureSettings s;
    s.sample = m_sample->text().trimmed();
    if (s.sample.isEmpty())
        s.sample = QStringLiteral("sample");
    s.folder = m_folder;
    s.exposure_s = m_exposure->value();
    s.averages = m_averages->value();
    s.background = m_background->currentIndex() == 2 ? QStringLiteral("none") : QStringLiteral("each");
    s.prebleach_s = m_prebleach->value();
    s.channel = channel();
    if (const QString c = m_comment->text().simplified(); !c.isEmpty())
        s.meta.emplace_back(QStringLiteral("comment"), c);
    if (m_molly) {
        const bool automatic = m_mollyAuto->isChecked();
        s.exposure_s = automatic ? 0.0 : m_exposure->value();   // 0: the instrument chooses
        s.averages = automatic ? 0 : m_averages->value();
        s.background = QStringLiteral("each");                   // removed by the instrument
        s.prebleach_s = 0;
    }
    return s;
}

double MeasurePage::startDelay() const {
    switch (m_start->currentIndex()) {
    case 1: return 60;
    case 2: return 600;
    case 3: return 3600;
    case 4: {
        const QDateTime now = QDateTime::currentDateTime();
        QDateTime at(now.date(), m_startAt->time());
        if (at <= now)
            at = at.addDays(1);
        return double(now.msecsTo(at)) / 1000.0;
    }
    default: return 0;
    }
}

lr::SeriesSettings MeasurePage::seriesSettings() const {
    const MeasureSettings m = measureSettings();
    lr::SeriesSettings s;
    s.sample = m.sample;
    s.folder = m_folder;
    s.exposure_s = m.exposure_s;
    s.averages = m.averages;
    static const char* const bg[] = {"each", "once", "none"};
    s.background = m_molly ? QStringLiteral("each") : QString::fromLatin1(bg[std::clamp(m_background->currentIndex(), 0, 2)]);
    s.prebleach_s = m.prebleach_s;
    s.interval_s = m_interval->value() * unitSeconds(m_intervalUnit->currentText());
    s.stopByCount = m_stopBy->currentIndex() == 0;
    s.count = m_count->value();
    s.duration_s = m_duration->value() * 3600;
    s.start_delay_s = startDelay();
    s.laserStaysOn = m_fastest->isChecked() && !m_molly;
    s.meta = m.meta;                                   // the comment
    return s;
}

lr::processing::Settings MeasurePage::processingSettings() const {
    lr::processing::Settings s;
    s.baseline = m_baseline->currentData().toString();
    s.strength = s.baseline == QLatin1String("polynomial") ? std::min(m_strength->value(), 9)   // order − 1
                                                           : m_strength->value() / 10.0;
    s.despike = m_despike->isChecked();
    s.smooth = m_smoothing->isChecked();
    s.intensity = m_intensity->isChecked();
    s.normalize = m_normalise->currentText();
    s.derivative = m_derivative->currentIndex();
    return s;
}

double MeasurePage::minInterval() const {
    const double speed = m_ctl && m_ctl->simulated() && m_ctl->simulatorSpeed() > 1 ? m_ctl->simulatorSpeed() : 1.0;
    if (m_molly) {                                     // about 2 s + 11 × the integration time (six excitations)
        const double t = m_mollyAuto->isChecked() ? 0.75 : m_exposure->value() * m_averages->value();
        return speed > 1 ? std::max(0.5, (2.0 + 11.0 * t + 0.5) / speed) : 2.0 + 11.0 * t + 0.5;
    }
    const bool fast = m_fastest->isChecked();
    const bool bg = m_background->currentIndex() == 0 && !fast;
    const double settle = m_ctl ? m_ctl->laserSettleS() : 3.6;
    const int frames = m_averages->value() * (bg ? 2 : 1);
    const double bleach = fast ? 0.0 : m_prebleach->value();
    const double t = (fast ? 0.0 : settle) + bleach + frames * (m_exposure->value() + 0.02) + 0.5;
    // the simulator waits 1/speed of each time, so its series can run that much faster
    return speed > 1 ? std::max(0.5, t / speed) : t;
}

void MeasurePage::updateMinInterval() {
    const double mi = minInterval();
    const bool fast = m_fastest->isChecked() && !m_molly;
    const QString muted = QStringLiteral("color: %1; font-size: 9pt;").arg(theme::mutedText().name());
    updateEnabled();
    if (fast) {
        m_minLabel->setText(QStringLiteral("one spectrum about every %1 s").arg(mi, 0, 'f', 1));
        m_minLabel->setStyleSheet(muted);
        m_interval->setStyleSheet(QString());
        return;
    }
    const bool tooShort = m_interval->value() * unitSeconds(m_intervalUnit->currentText()) < mi;
    m_minLabel->setText(QStringLiteral("minimum ≈ %1 s per spectrum").arg(mi, 0, 'f', 1) +
                        (tooShort ? QStringLiteral("; interval too short") : QString()));
    m_minLabel->setStyleSheet(tooShort ? QStringLiteral("color: %1; font-size: 9pt;").arg(theme::warningText().name())
                                       : muted);
    m_interval->setStyleSheet(tooShort ? QStringLiteral("background: %1;").arg(theme::warningBackground().name())
                                       : QString());
}

void MeasurePage::updateEnabled() {
    const bool on = m_seriesOn->isChecked();
    const bool fast = m_fastest->isChecked() && !m_molly;
    if (m_mollyAuto) {                                 // Molly automatic: the instrument chooses
        const bool fixed = !m_molly || !m_mollyAuto->isChecked();
        for (QWidget* w : std::initializer_list<QWidget*>{m_exposure, m_averages, m_acq}) w->setEnabled(fixed);
    }
    m_fastest->setEnabled(on);
    m_interval->setEnabled(on && !fast);
    m_intervalUnit->setEnabled(on && !fast);
    m_minLabel->setEnabled(on);
    m_stopBy->setEnabled(on);
    m_count->setEnabled(on);
    m_duration->setEnabled(on);
    m_count->setVisible(m_stopBy->currentIndex() == 0);
    m_duration->setVisible(m_stopBy->currentIndex() == 1);
    m_start->setEnabled(on);
    m_startAt->setVisible(m_start->currentIndex() == 4);
    m_startAt->setEnabled(on);
    m_btnOnce->setEnabled(m_ready && !m_busy);
    m_btnSeries->setEnabled(m_ready && !m_busy && on);
    const bool series = m_busy && m_ctl && m_ctl->isSeriesRunning();
    m_btnPause->setEnabled(series);
    m_btnClear->setEnabled(!m_busy);
    m_addLibBtn->setEnabled(!m_history.empty());
    if (!series && m_btnPause->isChecked()) {
        const QSignalBlocker b(m_btnPause);
        m_btnPause->setChecked(false);
        m_btnPause->setText(QStringLiteral("❚❚  Pause"));
    }
}

// ============================================================================================ actions
bool MeasurePage::confirmSampleName() {
    const QString n = m_sample->text().trimmed();
    if (!n.isEmpty() && n != QLatin1String("sample")) {
        QSettings().setValue(QLatin1String(kSampleKey), n);
        return true;
    }
    if (!dialogsEnabled())
        return true;                                   // tests / self-test: falls back to "sample"
    bool ok = false;
    const QString t = QInputDialog::getText(this, QStringLiteral("Sample name"),
                                            QStringLiteral("Sample name (used in the file names):"),
                                            QLineEdit::Normal, n, &ok).trimmed();
    if (!ok)
        return false;
    if (!t.isEmpty()) {
        m_sample->setText(t);
        QSettings().setValue(QLatin1String(kSampleKey), t);
    }
    return true;
}

void MeasurePage::measureOnce() {
    if (!confirmSampleName())
        return;
    if (m_folderAuto)                                  // a new folder each day while the program runs
        m_folder = defaultFolder(), showFolder();
    if (m_ctl)
        m_ctl->measureOnce(measureSettings());
}

void MeasurePage::startSeries() {
    if (!m_ctl || !confirmSampleName())
        return;
    if (m_folderAuto)
        m_folder = defaultFolder(), showFolder();
    m_bandAuto = true;                                 // new series: pick the tallest band again
    lr::SeriesSettings s = seriesSettings();
    const double mi = minInterval();
    if (!s.laserStaysOn && s.interval_s < mi) {
        if (dialogsEnabled()) {
            const auto r = QMessageBox::question(
                this, QStringLiteral("Interval too short"),
                QStringLiteral("An interval of %2 s is too short: one spectrum takes at least %1 s.\n\n"
                               "Use %1 s?")
                    .arg(mi, 0, 'f', 1)
                    .arg(lr::py::g(s.interval_s)));
            if (r != QMessageBox::Yes)
                return;
        }
        m_intervalUnit->setCurrentText(QStringLiteral("s"));
        m_interval->setValue(std::round((mi + 0.05) * 10.0) / 10.0);
        s = seriesSettings();
    }
    m_history.clear();
    m_processed.clear();
    m_trend.clear();
    if (m_ctl->startSeries(s, channel()))
        onSeriesProgress({});
}

// ============================================================================================ results
double MeasurePage::trendTime(const lr::Spectrum& sp) const {
    bool ok = false;
    const double e = sp.metaValue(QStringLiteral("series_elapsed_s")).toDouble(&ok);
    if (ok)
        return e;
    if (m_history.empty())
        return 0.0;
    return double(m_history.front().t.msecsTo(sp.t)) / 1000.0;
}

void MeasurePage::addSpectrum(const lr::Spectrum& sp) {
    if (m_browser)
        m_browser->addRecorded(sp);
    const bool first = m_history.empty();
    m_history.push_back(sp);
    m_addLibBtn->setEnabled(true);
    const Vec& x = sp.shift;
    {
        auto [y, base] = processSafe(sp, processingSettings());
        m_processed.push_back({std::move(y), std::move(base), m_procStamp});
    }
    while (m_history.size() > 50) {
        m_history.pop_front();
        m_processed.pop_front();
    }
    const Vec& y = m_processed.back().y;
    m_lastPeaks = pickPeaks(x, y);
    if (first && m_bandAuto && !m_lastPeaks.empty()) {   // follow the tallest band by default
        double tall = m_lastPeaks.front(), best = -std::numeric_limits<double>::infinity();
        for (double p : m_lastPeaks) {
            const double v = y[nearestIndex(x, p)];
            if (v > best) {
                best = v;
                tall = p;
            }
        }
        setBand(tall, true);                           // recomputes the trend (includes this spectrum)
    } else {
        m_trend.emplace_back(trendTime(sp), bandValue(x, y));
    }
    const Vec& raw = sp.signal.empty() ? sp.intensity : sp.signal;
    const double rawMax = raw.empty() ? 0.0 : *std::max_element(raw.begin(), raw.end());
    const int pct = std::clamp(int(100 * rawMax / 65535), 0, 100);
    m_fill->setValue(pct);
    m_fillPct->setText(QStringLiteral("%1 %").arg(pct));
    double bgMean = 0;
    bool bgAny = false;
    for (double b : sp.background) {
        bgMean += b;
        bgAny = bgAny || b != 0;
    }
    m_lblDark->setText(bgAny ? QStringLiteral("%1 counts").arg(bgMean / double(sp.background.size()), 0, 'f', 0)
                             : QStringLiteral("—"));
    if (sp.metaValue(QStringLiteral("tip")).size() || sp.metaValue(QStringLiteral("ccd_overload")).size())   // Molly
        m_lblSat->setText(sp.metaValue(QStringLiteral("ccd_overload")) == QLatin1String("yes")
                              ? QStringLiteral("<b style='color:%1'>DETECTOR OVERLOADED. Shorten the integration time.</b>")
                                    .arg(theme::warningText().name())
                              : QStringLiteral("none"));
    else if (rawMax >= 65000)
        m_lblSat->setText(QStringLiteral("<b style='color:%1'>DETECTOR SATURATED. Shorten the exposure.</b>")
                              .arg(theme::warningText().name()));
    else
        m_lblSat->setText(rawMax > 55000 ? QStringLiteral("near: %1 % of max.").arg(int(100 * rawMax / 65535)) : QStringLiteral("none"));
    {
        double bg = 0;
        const double r = lr::processing::fluorescenceRatio(x, sp.intensity, &bg);
        const bool fluo = std::isfinite(r) && r >= lr::processing::kFluorescenceRatio
                          && bg > lr::processing::kFluorescenceCounts;
        m_lblFluor->setText(!std::isfinite(r) ? QStringLiteral("—")
                            : fluo ? QStringLiteral("%1× the strongest band").arg(r, 0, 'f', r < 10 ? 1 : 0)
                                   : QStringLiteral("low"));
        m_lblFluor->setToolTip(fluo ? QStringLiteral("<p>Fluorescence background / height of the strongest Raman band. Use the <i>arPLS</i> baseline.</p>")
                                    : QString());
    }
    {
        const bool dmg = sp.metaValue(QStringLiteral("laser_damage")) == QLatin1String("suspected");
        m_lblDamage->setText(dmg ? lr::acq::damageAdvice() : QString());
        m_lblDamage->setToolTip(dmg ? QStringLiteral("<p>The first and the last scans differ: %1. The sample may be changing "
                                                     "under the laser; the file is marked.</p>")
                                          .arg(sp.metaValue(QStringLiteral("laser_damage_check")).toHtmlEscaped())
                                    : QString());
        m_detForm->setRowVisible(m_lblDamage, dmg);
    }
    m_lblTime->setText(sp.t.toString(QStringLiteral("HH:mm:ss")));
    if (sp.metaValue(QStringLiteral("laser_nm")).startsWith(QLatin1String("785 + 852")))   // Molly
        m_lblSet->setText(QStringLiteral("%1 × %2 s · 785 + 852 nm%3")
                              .arg(sp.averages)
                              .arg(lr::py::g(sp.exposure_s))
                              .arg(sp.metaValue(QStringLiteral("settings")) == QLatin1String("automatic")
                                       ? QStringLiteral(" · automatic") : QString()));
    else
        m_lblSet->setText(QStringLiteral("%1 × %2 s · %3 nm").arg(sp.averages).arg(lr::py::g(sp.exposure_s)).arg(sp.channel));
    scheduleRedraw();
}

// Coalesces redraws: the first spectrum after a quiet period is drawn at once (next event-loop pass), later
// ones at most every kMinRedrawMs; nothing is drawn while the page is hidden (showEvent draws).
void MeasurePage::scheduleRedraw() {
    m_redrawPending = true;
    if (!isVisible() || m_redrawTimer->isActive())
        return;
    m_redrawTimer->start(int(std::max<qint64>(0, kMinRedrawMs - m_sinceRedraw.elapsed())));
}

void MeasurePage::flushRedraw() {
    m_redrawTimer->stop();
    if (!m_redrawPending)
        return;
    redraw();
    redrawTrend();
}

void MeasurePage::showEvent(QShowEvent* e) {
    Page::showEvent(e);
    // an intensity correction accepted or removed on the Calibration page: reprocess what is shown
    if (m_respRevision != lr::response::revision()) {
        m_respRevision = lr::response::revision();
        if (processingSettings().intensity) {
            processingChanged();
            return;
        }
    }
    if (m_redrawPending)
        scheduleRedraw();
}

void MeasurePage::processingChanged() {
    ++m_procStamp;
    redraw();
    if (m_trendMode->currentIndex() == 1)
        redrawTrend();
}

const MeasurePage::Processed& MeasurePage::processedAt(std::size_t i) {
    Processed& p = m_processed[i];
    if (p.stamp != m_procStamp) {
        const lr::Spectrum& sp = m_history[i];
        std::tie(p.y, p.base) = processSafe(sp, processingSettings());
        p.stamp = m_procStamp;
    }
    return p;
}

double MeasurePage::bandValue(const Vec& x, const Vec& y) const {
    if (x.empty() || y.empty())
        return 0.0;
    const std::size_t i = nearestIndex(x, m_band->value());
    const std::size_t lo = i >= 4 ? i - 4 : 0, hi = std::min(y.size(), i + 5);
    return *std::max_element(y.begin() + std::ptrdiff_t(lo), y.begin() + std::ptrdiff_t(hi));
}

void MeasurePage::setBand(double value, bool automatic) {
    m_bandAuto = automatic;
    {
        const QSignalBlocker b(m_band);
        m_band->setValue(int(std::lround(value)));
    }
    recomputeTrend();
}

void MeasurePage::recomputeTrend() {
    if (m_history.empty())
        return;
    m_trend.clear();
    for (std::size_t i = 0; i < m_history.size(); ++i)
        m_trend.emplace_back(trendTime(m_history[i]), bandValue(m_history[i].shift, processedAt(i).y));
    redrawTrend();
}

void MeasurePage::fillPeakMenu() {
    m_peakMenu->clear();
    if (m_lastPeaks.empty())
        m_peakMenu->addAction(QStringLiteral("(no peaks yet)"))->setEnabled(false);
    for (double p : m_lastPeaks)
        m_peakMenu->addAction(cm1(p), this, [this, p] { setBand(p); });
}

void MeasurePage::spectrumMenu(const QPointF& data, const QPoint& globalPos) {
    QMenu m(this);
    const double x = data.x();
    if (!m_lastPeaks.empty()) {
        double near = m_lastPeaks.front();
        for (double p : m_lastPeaks)
            if (std::abs(p - x) < std::abs(near - x))
                near = p;
        if (std::abs(near - x) < 25)
            m.addAction(QStringLiteral("Use peak %1 for the trend").arg(cm1(near)), this, [this, near] { setBand(near); });
    }
    m.addAction(QStringLiteral("Use %1 for the trend").arg(cm1(x)), this, [this, x] { setBand(x); });
    m.addSeparator();
    m.addAction(QStringLiteral("Full view"), m_plot, &PlotWidget::autoRange);
    addPlotActions(&m, m_plot);
    m.addSeparator();
    fillMoreMenu(&m);
    m.exec(globalPos);
}

void MeasurePage::fillMoreMenu(QMenu* m) {
    QAction* lib = m->addAction(QStringLiteral("Add to library…"), this, &MeasurePage::addLastToLibrary);
    lib->setEnabled(!m_history.empty());
    lib->setToolTip(QStringLiteral("Store the last spectrum in your spectral library (Library area)"));
    QAction* clr = m->addAction(QStringLiteral("Clear"), this, &MeasurePage::clearAll);
    clr->setEnabled(!m_history.empty() || !m_trend.empty());
    clr->setToolTip(QStringLiteral("Clear the plot, the trend and the panels below (saved files are kept)"));
}

void MeasurePage::addLastToLibrary() {
    if (!m_history.empty())
        emit addToLibraryRequested(m_history.back());
}

void MeasurePage::clearAll() {
    m_history.clear();
    m_addLibBtn->setEnabled(false);
    m_processed.clear();
    m_trend.clear();
    m_lastPeaks.clear();
    m_bandAuto = true;                                 // the next spectrum picks its tallest band again
    m_viewPending = true;
    m_redrawPending = false;
    m_redrawTimer->stop();
    m_curve->clearData();
    m_curve->setName({});
    m_baseCurve->clearData();
    m_baseCurve->setName({});
    for (Curve* c : m_oldCurves) {
        c->clearData();
        c->setName({});
    }
    m_peakLabels->setLabels({});
    for (QLabel* l : {m_lblN, m_lblNext, m_lblElapsed, m_lblEnd, m_lblDark, m_lblSat, m_lblFluor, m_lblTime, m_lblSet,
                      m_lblPeaks, m_fillPct})
        l->setText(QStringLiteral("—"));
    m_detForm->setRowVisible(m_lblDamage, false);
    m_bar->setValue(0);
    m_fill->setValue(0);
    m_plot->setXRange(150, 3500);
    m_plot->setAutoY(true);
    m_tplot->setAutoX(true);
    m_tplot->setAutoY(true);
    m_trendCurve = nullptr;
    m_tplot->clear();
    redrawTrend();
    m_plot->update();
}

void MeasurePage::redraw() {
    m_redrawPending = false;
    m_sinceRedraw.restart();
    ++m_redraws;
    if (m_history.empty()) {
        m_peakLabels->setLabels({});
        return;
    }
    const lr::processing::Settings ps = processingSettings();
    const lr::Spectrum& sp = m_history.back();
    const Vec& x = sp.shift;
    const Vec& raw = sp.intensity;
    const bool fresh = m_processed.back().stamp == m_procStamp;   // peaks of the newest are known
    const Processed& pr = processedAt(m_history.size() - 1);
    const Vec& y = pr.y;
    enum { Raw, Cor, Both } mode = m_show->currentIndex() == 0 ? Raw : (m_show->currentIndex() == 1 ? Cor : Both);
    Vec shown;
    if (mode == Raw) {
        shown = raw;
        m_baseCurve->clearData();
    } else if (mode == Cor) {
        shown = y;
        m_baseCurve->clearData();
    } else {                       // the data under the baseline: intensity-corrected, despiked, smoothed as ticked
        shown = ps.intensity
                    ? lr::response::corrected(x, raw, sp.metaValue(QLatin1String(lr::response::kSerialKey)), sp.channel)
                    : raw;
        try {
            if (ps.despike) shown = lr::processing::despike(shown);
            if (ps.smooth) shown = lr::processing::smooth(shown, ps.smoothWindow);   // as process() does
        } catch (const std::exception&) {              // too few points for the smoothing window: as measured
        }
        if (m_showBaseline->isChecked())
            m_baseCurve->setData(x, pr.base);
        else
            m_baseCurve->clearData();
    }
    m_curve->setData(x, shown);
    const QString sample = sp.metaValue(QStringLiteral("sample"));
    const QString idx = sp.metaValue(QStringLiteral("series_index"));
    m_curve->setName((sample.isEmpty() ? tr("spectrum") : sample) + QStringLiteral("  ") +
                     sp.t.toString(QStringLiteral("HH:mm:ss")) + (idx.isEmpty() ? QString() : QStringLiteral("  #") + idx));
    m_baseCurve->setName(mode == Both && ps.baseline != QLatin1String("none") && m_showBaseline->isChecked() ? tr("baseline")
                                                                                                    : QString());
    for (Curve* c : m_oldCurves) {
        c->clearData();
        c->setName({});
    }
    // Earlier spectra are drawn faded behind the newest only if they are of the same sample (repeats, a
    // series); different samples are compared in the Data area, where each spectrum has its name and colour.
    std::size_t same = 0;
    for (std::size_t k = m_history.size() - 1; k-- > 0;) {
        const lr::Spectrum& o = m_history[k];
        if (o.metaValue(QStringLiteral("sample")) != sample || o.channel != sp.channel) break;
        ++same;
    }
    const std::size_t nOld = m_showEarlier->isChecked() ? std::min<std::size_t>(std::size_t(kFaded), same) : 0;
    for (std::size_t k = 0; k < nOld; ++k) {            // the newest previous spectrum is the least faded
        const std::size_t i = m_history.size() - 1 - nOld + k;
        const lr::Spectrum& o = m_history[i];
        m_oldCurves[std::size_t(kFaded) - nOld + k]->setData(o.shift, mode == Cor ? processedAt(i).y : o.intensity);
    }
    if (nOld > 0)
        m_oldCurves[std::size_t(kFaded) - 1]->setName(
            tr("earlier %1 (%2)").arg(sample.isEmpty() ? tr("spectra") : sample).arg(same));
    if (!fresh)
        m_lastPeaks = pickPeaks(x, y);
    const Vec& peaks = m_lastPeaks;
    QStringList txt;
    for (double p : peaks)
        txt << QString::number(p, 'f', 1);
    m_lblPeaks->setText(txt.isEmpty() ? QStringLiteral("—") : txt.join(QStringLiteral("  ")));
    m_peakLabels->setPeaks(peaks, x, shown, 1);   // one decimal: calibration changes are often < 1 cm⁻¹
    if (m_viewPending) {                               // first spectrum (after connecting, Clear): default view
        m_viewPending = false;
        m_plot->setXRange(150, 3500);
        m_plot->setAutoY(true);
    }
    m_plot->rescaleY();
}

void MeasurePage::redrawTrend() {
    const PlotPalette& pal = m_tplot->plotPalette();
    if (m_trendMode->currentIndex() == 0) {
        const double span = m_trend.empty() ? 0.0 : m_trend.back().first;
        QString unit = QStringLiteral("s");
        double div = 1;
        if (span >= 3 * 3600)
            unit = QStringLiteral("h"), div = 3600;
        else if (span >= 180)
            unit = QStringLiteral("min"), div = 60;
        m_tplot->setLabel(Axis::Bottom, QStringLiteral("time (%1)").arg(unit));
        m_tplot->setLabel(Axis::Left, QString());   // too short for a title; the band is shown above
        if (m_trend.empty()) {
            m_tplot->clear();
            m_trendCurve = nullptr;
            return;
        }
        Vec t, v;
        t.reserve(m_trend.size());
        v.reserve(m_trend.size());
        for (const auto& [a, b] : m_trend) {
            t.push_back(a / div);
            v.push_back(b);
        }
        if (!m_trendCurve) {                           // first point (or after the waterfall): a new curve
            m_tplot->clear();
            m_trendCurve = m_tplot->addCurve(QPen(pal.main, 1.5));
            m_trendCurve->setMarker(Marker::Circle, 5, QBrush(pal.main));
        }
        const double t0 = t.front();
        const bool single = t.size() == 1;
        m_trendCurve->setData(std::move(t), std::move(v));   // in place: no new plot items per spectrum
        if (single)                                    // one point: time from 0, not -0.5..0.5
            m_tplot->setXRange(0, std::max(1.0, 2 * t0));
        else if (!m_tplot->autoX() && m_trend.size() == 2)
            m_tplot->setAutoX(true);                   // from the second point on: follow the data
        return;
    }
    m_tplot->clear();
    m_trendCurve = nullptr;
    m_tplot->setLabel(Axis::Bottom, QStringLiteral("Raman shift (cm⁻¹)"));
    m_tplot->setLabel(Axis::Left, QString());
    const std::size_t n = std::min<std::size_t>(15, m_history.size());
    if (n == 0)
        return;
    std::vector<Vec> ys;
    double off = 0;
    for (std::size_t k = 0; k < n; ++k) {
        const std::size_t i = m_history.size() - n + k;
        const lr::Spectrum& s = m_history[i];
        ys.push_back(processedAt(i).y);
        Vec sel;                                       // 99.5th percentile above the edge filter
        for (std::size_t j = 0; j < s.shift.size() && j < ys.back().size(); ++j)
            if (s.shift[j] > lr::processing::kBaselineFitMin)
                sel.push_back(ys.back()[j]);
        if (!sel.empty()) {
            std::sort(sel.begin(), sel.end());
            const double pos = 0.995 * double(sel.size() - 1);
            const std::size_t lo = std::size_t(pos);
            const double frac = pos - double(lo);
            const double q = sel[lo] + (lo + 1 < sel.size() ? frac * (sel[lo + 1] - sel[lo]) : 0.0);
            off = std::max(off, q);
        }
    }
    off *= 0.6;
    if (off == 0)
        off = 1;
    for (std::size_t k = 0; k < n; ++k) {
        const lr::Spectrum& s = m_history[m_history.size() - n + k];
        Vec y = std::move(ys[k]);
        for (double& v : y)
            v += double(k) * off;
        const QColor col = QColor::fromHsv(int(360.0 * double(k) / double(std::max<std::size_t>(n, 2))) % 360,
                                           255, 200);
        m_tplot->addCurve(s.shift, std::move(y), QPen(col, 1));
    }
}

// ============================================================================================ progress, state
QString MeasurePage::seriesText() const { return m_lblN->text(); }

void MeasurePage::onSeriesProgress(const lr::SeriesProgress& p) {
    QString n = QStringLiteral("%1 / %2").arg(p.n).arg(p.total);
    if (p.paused)
        n += (m_ctl && m_ctl->isPaused()) ? QStringLiteral("  (paused)") : QStringLiteral("  (paused: press ARM)");
    if (p.done)
        n += QStringLiteral("  done");
    m_lblN->setText(n);
    if (p.next_in_s >= 0 && !p.done) {
        const int s = int(std::max(0.0, p.next_in_s));
        m_lblNext->setText(QStringLiteral("%1:%2").arg(s / 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0')));
    } else {
        m_lblNext->setText(QStringLiteral("—"));
    }
    const int e = int(std::max(0.0, p.elapsed_s));
    m_lblElapsed->setText(e >= 3600 ? QStringLiteral("%1 h %2 min").arg(e / 3600).arg(e % 3600 / 60)
                                    : QStringLiteral("%1 min %2 s").arg(e / 60).arg(e % 60));
    if (p.end.isValid())
        m_lblEnd->setText(p.end.toString(QStringLiteral("~HH:mm")));
    m_bar->setValue(p.total ? int(100 * p.n / p.total) : 0);
}

void MeasurePage::setBusy(bool busy) {
    m_busy = busy;
    updateEnabled();
}

void MeasurePage::setReady(bool ready) {
    m_ready = ready;
    updateEnabled();
}

// ============================================================================================ all loaded
void MeasurePage::setBrowser(SpectrumBrowser* b) {
    m_browser = b;
    if (!b)
        return;
    b->setBaselineSource([this]() -> std::optional<lr::loaded::Operation> {
        const QString key = m_baseline->currentData().toString();
        if (key == QLatin1String("none"))
            return std::nullopt;
        const double strength = key == QLatin1String("polynomial") ? std::min(m_strength->value(), 9)
                                                                   : m_strength->value() / 10.0;
        return lr::loaded::baselineOp(key, strength, m_baseline->currentText());
    });
    b->setFolderSource([this] { return m_folder; });
    connect(b, &SpectrumBrowser::changed, this, [this] {
        if (m_tabs->currentIndex() == 1 && !m_allTimer->isActive())
            m_allTimer->start();
    });
}

void MeasurePage::redrawAll() {
    m_allTimer->stop();
    m_allPlot->clear();
    if (!m_browser)
        return;
    const lr::loaded::Set& set = m_browser->set();
    std::vector<int> rows;
    for (int i = 0; i < set.count(); ++i)
        if (set.at(i).shown)
            rows.push_back(i);
    constexpr std::size_t kMaxCurves = 40;            // the newest (a long series would only be a blur)
    const int cur = m_browser->currentRow();
    if (rows.size() > kMaxCurves) {
        const bool curShown = cur >= 0 && set.at(cur).shown;
        rows.erase(rows.begin(), rows.end() - std::ptrdiff_t(kMaxCurves));
        if (curShown && std::find(rows.begin(), rows.end(), cur) == rows.end())
            rows.front() = cur;                        // the selected one is always drawn
    }
    // Full view: 150-3500 cm⁻¹ as in Latest, narrowed to the shown spectra; spectra outside it: their own range
    double lo = INFINITY, hi = -INFINITY;
    for (int i : rows) {
        const auto& x = set.at(i).data.x;
        if (!x.empty()) {
            lo = std::min(lo, x.front());
            hi = std::max(hi, x.back());
        }
    }
    if (std::isfinite(lo) && hi > lo) {
        double from = std::max(lo, 150.0), to = std::min(hi, 3500.0);
        if (to - from < 1.0) {
            from = lo;
            to = hi;
        }
        hi = to;
        if (from != m_allHome.first || hi != m_allHome.second) {
            const bool atHome = std::abs(m_allPlot->xRange().lo - m_allHome.first) < 1e-6 &&
                                std::abs(m_allPlot->xRange().hi - m_allHome.second) < 1e-6;
            m_allHome = {from, hi};
            m_allPlot->setHomeXRange(from, hi);
            if (atHome)                                // not zoomed by the user: follow the data
                m_allPlot->setXRange(from, hi);
        }
    }
    const bool names = rows.size() <= 12;
    for (int i : rows) {
        const lr::loaded::Item& it = set.at(i);
        Curve* c = m_allPlot->addCurve(it.data.x, it.data.y, QPen(m_browser->colorOf(i), it.width),
                                       names ? it.name : QString());
        c->setZValue(i == cur ? 2 : 1);                // the selected spectrum on top
    }
    m_allPlot->rescaleY();
    m_allPlot->update();
}

void MeasurePage::allMenu(const QPointF&, const QPoint& globalPos) {
    QMenu m(this);
    m.addAction(QStringLiteral("Full view"), m_allPlot, &PlotWidget::autoRange);
    addPlotActions(&m, m_allPlot);
    if (m_browser && m_browser->currentRow() >= 0) {
        m.addSeparator();
        QMenu* sel = m.addMenu(QStringLiteral("Selected spectrum"));
        m_browser->fillMenu(*sel, m_browser->currentRow());
    }
    m.exec(globalPos);
}

void MeasurePage::addPlotActions(QMenu* m, PlotWidget* w) {
    m->addSeparator();
    m->addAction(QStringLiteral("Copy plot"), this, [w] { copyPlot(w); });
    m->addAction(QStringLiteral("Save plot…"), this, [this, w] {
        QDir().mkpath(m_folder);                       // (before the day's first measurement)
        QString filter;
        QString p = QFileDialog::getSaveFileName(this, QStringLiteral("Save plot"),
                                                 QDir(m_folder).filePath(QStringLiteral("spectrum.png")),
                                                 QStringLiteral("PNG image (*.png);;SVG drawing (*.svg)"), &filter);
        if (!p.isEmpty() && QFileInfo(p).suffix().isEmpty())
            p += filter.contains(QLatin1String("svg")) ? QStringLiteral(".svg") : QStringLiteral(".png");
        if (!p.isEmpty() && !savePlot(w, p))
            QMessageBox::warning(this, QStringLiteral("Save plot"), QStringLiteral("Could not write %1.").arg(p));
    });
}

void MeasurePage::copyPlot(PlotWidget* w) {
    const QSize size = w->width() > 200 ? w->size() : QSize(1000, 620);
    QApplication::clipboard()->setImage(w->renderImage(size, 2000.0 / size.width()));
}

bool MeasurePage::savePlot(PlotWidget* w, const QString& path) {
    const QSize size = w->width() > 200 ? w->size() : QSize(1000, 620);
    if (path.endsWith(QStringLiteral(".svg"), Qt::CaseInsensitive))
        return w->exportSvg(path, size);
    QString p = path;
    if (QFileInfo(p).suffix().isEmpty())
        p += QStringLiteral(".png");
    return w->exportPng(p, size, 2000.0 / size.width());   // 2000 px wide (article figures)
}

}  // namespace lr::gui
