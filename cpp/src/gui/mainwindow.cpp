#include "setcommand.h"
#include "core/calibration.h"
#include "mainwindow.h"
#include "datapage.h"
#include "datapagehost.h"

#include "acquiredialogs.h"
#include "apiserver.h"
#include "desktopentry.h"
#include "helpwindow.h"
#include "instrumentmenu.h"
#include "windowcommands.h"

#include "measurepage.h"
#include "spectrumbrowser.h"
#include "page.h"
#include "statusstrip.h"
#include "theme.h"
#include "loginpage.h"
#include "usagerecorder.h"
#include "usagewindow.h"

#include "core/apiclient.h"
#include "core/errors.h"
#include "core/molly.h"
#include "mollyconnect.h"
#include "mollytest.h"   // (temporary, a later release removes it)
#include "core/simulator.h"
#include "core/windrivers.h"

#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QUrl>
#include <QComboBox>
#include <QDateTime>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenuBar>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <memory>

namespace lr::gui {

namespace {
// The areas: the window needs room for the area shown, not for the widest of all (the Measure area has the spectrum
// browser beside it in the side column, the other areas do not).
class AreaStack : public QStackedWidget {
public:
    AreaStack() {
        connect(this, &QStackedWidget::currentChanged, this, [this] { updateGeometry(); });
    }
    QSize minimumSizeHint() const override {
        return currentWidget() ? currentWidget()->minimumSizeHint().expandedTo(currentWidget()->minimumSize())
                               : QStackedWidget::minimumSizeHint();
    }
    QSize sizeHint() const override { return currentWidget() ? currentWidget()->sizeHint() : QStackedWidget::sizeHint(); }
};

const char* const kOnCloseKey = "instrument/onClose";
const char* const kApiEnabledKey = "api/enabled";
const char* const kApiPortKey = "api/port";
const char* const kRemoteControlKey = "api/allowRemoteControl";
const QString kTitle = QStringLiteral("LibreRaman " LIBRERAMAN_VERSION);
}  // namespace

MainWindow::MainWindow(Controller* ctl, QWidget* parent) : QMainWindow(parent), m_ctl(ctl) {
    setWindowTitle(kTitle);
    setMinimumSize(1000, 640);
    fitToScreen();
    auto* central = new QWidget;
    auto* outer = new QVBoxLayout(central);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    m_strip = new StatusStrip;
    connect(m_strip, &StatusStrip::stopClicked, this, [this] {
        addLog(QStringLiteral("GUI: STOP"));
        m_ctl->stop();
    });
    outer->addWidget(m_strip);
    // at the top left, before the tiles: the instrument menu and, for an instrument, Connect
    m_instrument = new InstrumentMenu({{kindKey(Controller::Kind::Cora), Controller::kindName(Controller::Kind::Cora)},
                                       {kindKey(Controller::Kind::Molly), Controller::kindName(Controller::Kind::Molly)},
                                       {InstrumentMenu::simulatorKey(), QStringLiteral("Simulator")}});
    m_instrument->chosen = [this](const QString& to, const QString&) { return onInstrumentChosen(to); };
    m_instrument->remember = [](const QString& key) { QSettings().setValue(QStringLiteral("gui/instrument_menu"), key); };
    m_instrument->restore(QSettings().value(QStringLiteral("gui/instrument_menu")).toString());
    {                                                 // the kind follows what the menu shows
        const auto k = m_instrument->key() == kindKey(Controller::Kind::Molly) ? Controller::Kind::Molly : Controller::Kind::Cora;
        if (k != m_ctl->kind()) m_ctl->setKind(k);
    }
    m_connect = new QPushButton(QStringLiteral("Connect"));
    m_connect->setObjectName(QStringLiteral("connectBtn"));
    connect(m_connect, &QPushButton::clicked, this, [this] {
        if (m_ctl->connection() != Controller::Connection::Connected)
            connectInstrument(false);
        else if (const QString why = changeRefusal(); !why.isEmpty())
            onError(why);
        else
            leaveInstrument();
    });
    auto* choice = new QWidget;
    auto* cl = new QVBoxLayout(choice);
    cl->setContentsMargins(0, 0, 0, 0);
    cl->setSpacing(4);
    cl->addWidget(m_instrument);
    cl->addWidget(m_connect);
    m_strip->addFirst(choice);
    m_detect = new QTimer(this);                      // is a Cora on USB? (listing devices sends nothing to them)
    connect(m_detect, &QTimer::timeout, this, &MainWindow::detectInstrument);
    connect(m_ctl, &Controller::busyChanged, m_strip, [this](bool busy) {
        m_strip->setBusy(m_ctl->isMeasuring());
        if (!busy && !m_instrument->simulator()) {    // (the simulator left during its connection job: its kind now)
            const auto k = m_instrument->key() == kindKey(Controller::Kind::Molly) ? Controller::Kind::Molly : Controller::Kind::Cora;
            if (k != m_ctl->kind() && !m_ctl->instrument()) m_ctl->setKind(k);
        }
        updateInstrument();
    });
    m_simBar = buildSimulatorBar();
    m_simBar->hide();
    outer->addWidget(m_simBar);

    auto* body = new QHBoxLayout;
    body->setContentsMargins(0, 0, 0, 0);
    auto* side = new QVBoxLayout;
    side->setContentsMargins(6, 8, 0, 8);
    m_stack = new AreaStack;
    m_measure = new MeasurePage(ctl);
    PageContext ctx;
    ctx.controller = ctl;
    ctx.processing = [m = m_measure] { return m->processingSettings(); };
    ctx.window = this;
    const QStringList& areas = pageAreas();
    for (int i = 0; i < areas.size(); ++i) {
        Page* p = i == 0 ? m_measure : createPage(areas[i], ctx);
        m_pages.push_back(p);
        connect(p, &Page::logMessage, this, &MainWindow::addLog);
        auto* b = new QToolButton;
        b->setText(areas[i]);
        b->setCheckable(true);
        b->setToolButtonStyle(Qt::ToolButtonTextOnly);
        b->setFixedSize(104, 36);
        b->setStyleSheet(theme::sideBarButtonStyle());
        connect(b, &QToolButton::clicked, this, [this, i] { showArea(i); });
        side->addWidget(b);
        m_sideButtons.push_back(b);
        m_stack->addWidget(p);
    }
    // the loaded spectra and the selected one's details, under the area buttons (Measure area only)
    m_browser = new SpectrumBrowser;
    m_browser->setFixedWidth(200);
    m_measure->setBrowser(m_browser);
    connect(m_browser, &SpectrumBrowser::message, this, &MainWindow::addLog);
    side->addSpacing(4);
    side->addWidget(m_browser, 1);
    m_sideStretch = new QWidget;                      // other areas: the buttons at the top
    m_sideStretch->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    side->addWidget(m_sideStretch, 1);
    m_userChip = new QToolButton;                     // the signed-in user: My folder, Report a problem, Sign out
    m_userChip->setObjectName(QStringLiteral("userChip"));
    m_userChip->setPopupMode(QToolButton::InstantPopup);
    m_userChip->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_userChip->setFixedWidth(104);
    m_userChip->setToolTip(QStringLiteral("Signed in: your folder, report a problem, sign out"));
    m_userMenu = new QMenu(m_userChip);
    m_userChip->setMenu(m_userMenu);
    side->addWidget(m_userChip);
    body->addLayout(side);
    body->addWidget(m_stack, 1);
    outer->addLayout(body, 1);

    m_log = new QPlainTextEdit;
    m_log->setReadOnly(true);
    // compact on low screens (1080p at 125 %, laptops): the Measure page needs the height
    const QScreen* scr0 = QGuiApplication::primaryScreen();
    const bool low = scr0 && scr0->availableGeometry().height() < 1000;
    m_log->setMaximumHeight(low ? 46 : 64);
    m_log->setMaximumBlockCount(5000);
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setPointSize(9);
    m_log->setFont(mono);
    outer->addWidget(m_log);
    m_main = central;
    m_top = new QStackedWidget;
    m_login = new LoginPage;
    m_top->addWidget(m_main);
    m_top->addWidget(m_login);
    setCentralWidget(m_top);
    m_recorder = new UsageRecorder(ctl, this);
    connect(m_login, &LoginPage::signIn, this, &MainWindow::signIn);
    // auto sign-out: any input in the program counts as activity; a minute before, a warning with I'm still here
    qApp->installEventFilter(this);
    m_lastInput = QDateTime::currentDateTime();
    m_warn = new QDialog(this);
    m_warn->setWindowTitle(QStringLiteral("Still measuring?"));
    {
        auto* wv = new QVBoxLayout(m_warn);
        m_warnText = new QLabel;
        wv->addWidget(m_warnText);
        auto* here = new QPushButton(QStringLiteral("I'm still here"));
        here->setDefault(true);
        connect(here, &QPushButton::clicked, m_warn, &QDialog::accept);
        wv->addWidget(here);
        connect(m_warn, &QDialog::finished, this, [this] { m_lastInput = QDateTime::currentDateTime(); });
    }
    m_idleTimer = new QTimer(this);
    connect(m_idleTimer, &QTimer::timeout, this, &MainWindow::idleTick);
    m_idleTimer->start(1000);

    m_api = new ApiServer(ctl, this);
    m_api->setDataFolder([m = m_measure] { return m->folder(); });
    m_api->setMeasureRefusal([this] {
        return signInOn() && (!m_signedIn || m_signedInFromOutside) ? QStringLiteral("Nobody is signed in at LibreRaman: sign in at the instrument first.")
                                         : QString();
    });
    m_commands = new WindowCommands(this);
    m_commands->setPermission([this]() -> QString {
        if (!m_api->remoteControl()) return QStringLiteral("Remote measurements are not allowed. Switch on Instrument > Allow remote measurements at the instrument.");
        if (signInOn() && (!m_signedIn || m_signedInFromOutside)) return QStringLiteral("Nobody is signed in at LibreRaman: sign in at the instrument first.");
        return {};
    });
    m_api->addRoute("POST", QStringLiteral("/window"), [this](const ApiServer::Call& c, const lr::http::Reply& reply) {
        QJsonObject body;
        QString why;
        if (!c.request.jsonBody(&body, &why)) return reply(lr::http::Response::error(400, why));
        m_commands->run(body, [reply](const QJsonObject& o) { reply(lr::http::Response::json(200, o)); });
    });
    m_api->setProcessing([m = m_measure] { return m->processingSettings(); });
    m_api->setRemoteControl(QSettings().value(QLatin1String(kRemoteControlKey), false).toBool());
    connect(m_api, &ApiServer::logMessage, this, &MainWindow::addLog);
    connect(m_api, &ApiServer::runningChanged, this, &MainWindow::updateRemoteTile);
    connect(m_api, &ApiServer::remoteControlChanged, this, &MainWindow::updateRemoteTile);

    showArea(0);
    buildMenus();
    if (signInOn() && qEnvironmentVariableIsSet("LIBRERAMAN_USER")) {   // tests, screenshots: signed in at the start
        const QString name = qEnvironmentVariable("LIBRERAMAN_USER");
        lr::UserStore s(MeasurePage::dataRoot());
        s.load();
        lr::User u;
        if (const lr::User* found = s.findByName(name)) u = *found;
        else if (!s.add(name, {}, &u, nullptr)) u = lr::User();
        if (!u.slug.isEmpty()) signIn(u);
    }
    applySignInSetting();

    updateRemoteTile();
    updateForKind();
    updateInstrument();
    connect(ctl, &Controller::kindChanged, this, &MainWindow::updateForKind);

    connect(ctl, &Controller::status, this, &MainWindow::onStatus);
    {                                                  // the tiles from the start (before the first poll)
        StatusView v;
        v.connection = QStringLiteral("not found");
        v.molly = ctl->kind() == Controller::Kind::Molly;
        onStatus(v);
    }
    connect(ctl, &Controller::log, this, &MainWindow::addLog);
    connect(ctl, &Controller::error, this, &MainWindow::onError);
    connect(ctl, &Controller::spectrum, this, &MainWindow::onSpectrum);
    connect(ctl, &Controller::connected, this, &MainWindow::onConnected);
    connect(ctl, &Controller::connectFailed, this, &MainWindow::onConnectFailed);
    connect(m_measure, &MeasurePage::addToLibraryRequested, this, &MainWindow::addToLibrary);
    // the instrument tile's context menu: Shut down
    Tile* inst = m_strip->instrumentTile();
    inst->setContextMenuPolicy(Qt::ActionsContextMenu);
    inst->addAction(m_shutDownAction);
    setCommands("window", {{m_log, "log"}, {m_simKind, "simulator-instrument"}, {m_simSample, "simulator-sample"}, {m_simMollyTip, "simulator-optic"}, {m_simMollyArmed, "simulator-laser-armed"}});
}

bool MainWindow::addToLibrary(const lr::Spectrum& sp) {
    Page* lib = page(QStringLiteral("Library"));
    if (!lib) {
        addLog(QStringLiteral("Add to library: no Library area"));
        return false;
    }
    const bool ok = lib->addToLibrary(sp);
    if (ok)
        addLog(QStringLiteral("Added %1 to the library").arg(spectrumDisplayName(sp)));
    return ok;
}

bool MainWindow::matchInLibrary(const lr::Spectrum& sp) {
    Page* lib = page(QStringLiteral("Library"));
    if (!lib) {
        addLog(QStringLiteral("Match: no Library area"));
        return false;
    }
    showArea(int(pageAreas().indexOf(QStringLiteral("Library"))));
    return lib->matchSpectrum(sp);
}

void MainWindow::showEvent(QShowEvent* e) {
    QMainWindow::showEvent(e);
    if (m_offerDesktopIcon) {
        m_offerDesktopIcon = false;
        QTimer::singleShot(1000, this, [this] { desktop::offerOnce(this); });
    }
}

void MainWindow::raiseWindow() {
    if (isMinimized())
        showNormal();
    else
        show();
    raise();
    activateWindow();
}

void MainWindow::shutDownInstrument() {
    if (m_ctl->connection() != Controller::Connection::Connected || !m_ctl->instrument())
        return;
    const bool sim = m_ctl->simulated();
    if (dialogsEnabled()) {
        const QString text =
            m_ctl->isBusy()
                ? QStringLiteral("<b>A measurement is running.</b><p>Stop it and switch the Raman spectrometer off?</p>")
                : QStringLiteral("<b>Switch the Raman spectrometer off?</b>");
        QMessageBox q(this);
        q.setWindowTitle(QStringLiteral("Shut down instrument"));
        q.setIcon(QMessageBox::Question);
        q.setText(text);
        q.setInformativeText(sim ? QStringLiteral("The simulator is disconnected.")
                                 : QStringLiteral("The laser goes off and the instrument switches off. Switching it "
                                                  "on again takes about a minute."));
        QPushButton* down = q.addButton(QStringLiteral("Shut down"), QMessageBox::AcceptRole);
        q.addButton(QMessageBox::Cancel);
        q.setDefaultButton(QMessageBox::Cancel);
        q.exec();
        if (q.clickedButton() != down)
            return;
    }
    if (!m_ctl->isBusy()) {
        finishShutDown();
        return;
    }
    addLog(QStringLiteral("Stopping the measurement…"));
    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = connect(m_ctl, &Controller::busyChanged, this, [this, conn](bool busy) {
        if (busy)
            return;
        disconnect(*conn);
        finishShutDown();
    });
    m_ctl->stop();
}

void MainWindow::finishShutDown() {
    if (!m_ctl->instrument())
        return;
    const bool sim = m_ctl->simulated();
    m_measure->setReady(false);
    m_info = {};
    m_connectTried = false;
    m_ctl->disconnectInstrument(!sim);                // real instrument: vendor power-down sequence
    if (sim) leaveSimulator();
    addLog(sim ? QStringLiteral("Instrument shut down (simulator disconnected)") : QStringLiteral("Instrument shut down"));
    if (m_shutDownAction)
        m_shutDownAction->setEnabled(false);
}

QWidget* MainWindow::buildSimulatorBar() {
    auto* bar = new QWidget;
    auto* sl = new QHBoxLayout(bar);
    sl->setContentsMargins(10, 0, 10, 0);
    sl->addWidget(new QLabel(QStringLiteral("<b>Simulator:</b>")));
    m_simKind = new QComboBox;                        // which instrument it plays
    m_simKind->setObjectName(QStringLiteral("simKind"));
    for (const auto k : {Controller::Kind::Cora, Controller::Kind::Molly}) m_simKind->addItem(Controller::kindName(k), kindKey(k));
    connect(m_simKind, &QComboBox::activated, this, [this] {
        const auto k = m_simKind->currentData().toString() == kindKey(Controller::Kind::Molly) ? Controller::Kind::Molly
                                                                                               : Controller::Kind::Cora;
        if (k == m_ctl->kind()) return;
        if (const QString why = changeRefusal(); !why.isEmpty()) {
            onError(why);
            return updateForKind();                   // back to the one in use
        }
        m_ctl->setKind(k);
        connectInstrument(true);
    });
    sl->addWidget(m_simKind);
    sl->addWidget(new QLabel(QStringLiteral("sample")));
    m_simSample = new QComboBox;
    QStringList names;
    try {
        for (const auto& s : lr::simulatorData().samples)
            names << s.first;
    } catch (const lr::Error&) {
    }
    // Python order (ethanol first: the simulator's default sample)
    QStringList ordered;
    for (const char* n : {"ethanol", "chloroform", "carbon tetrachloride", "water", "zinc sulfide"})
        if (names.contains(QLatin1String(n)))
            ordered << QLatin1String(n);
    for (const QString& n : names)
        if (!ordered.contains(n))
            ordered << n;
    ordered << lr::simulatorDamageName();          // changes under the laser: damage check, until S/N (#9, #10)
    ordered << lr::simulatorReactionNames();       // spectra change with time: for trying time series
    m_coraSamples = ordered;
    m_simSample->addItems(ordered);
    connect(m_simSample, &QComboBox::currentTextChanged, m_ctl, &Controller::simSetSample);
    sl->addWidget(m_simSample);
    const std::pair<const char*, void (Controller::*)()> buttons[] = {
        {"Press ARM", &Controller::simPressArm},
        {"Open compartment", &Controller::simOpenCompartment},
        {"Close compartment", &Controller::simCloseCompartment}};
    for (const auto& [label, slot] : buttons) {
        auto* b = new QPushButton(QString::fromLatin1(label));
        connect(b, &QPushButton::clicked, m_ctl, slot);
        sl->addWidget(b);
        m_simCoraOnly.push_back(b);
    }
    auto* acc = new QCheckBox(QStringLiteral("Lid-open accessory"));
    acc->setObjectName(QStringLiteral("simLidAccessory"));
    m_simLidAccessory = acc;
    acc->setToolTip(QStringLiteral("Simulate the lid-open accessory (Focus)"));
    connect(acc, &QCheckBox::toggled, m_ctl, &Controller::simSetLidAccessory);
    sl->addWidget(acc);
    m_simCoraOnly.push_back(acc);
    // Molly: the laser armed and the tip on the device (the window learns both from the next measurement)
    auto* laser = new QCheckBox(QStringLiteral("Laser armed"));
    laser->setObjectName(QStringLiteral("simMollyArmed"));
    laser->setChecked(true);
    connect(laser, &QCheckBox::toggled, m_ctl, &Controller::simSetMollyArmed);
    m_simMollyArmed = laser;
    auto* tipLabel = new QLabel(QStringLiteral("tip"));
    auto* tip = new QComboBox;
    tip->setObjectName(QStringLiteral("simMollyTip"));
    tip->addItems({QStringLiteral("vial"), QStringLiteral("bag")});
    connect(tip, &QComboBox::currentTextChanged, m_ctl, &Controller::simSetMollyTip);
    m_simMollyTip = tip;
    for (QWidget* w : std::initializer_list<QWidget*>{tipLabel, tip, laser}) {
        sl->addWidget(w);
        m_simMollyOnly.push_back(w);
    }
    sl->addStretch();
    return bar;
}

void MainWindow::buildMenus() {
    QMenu* m = menuBar()->addMenu(QStringLiteral("&File"));
    QAction* open = m->addAction(QStringLiteral("Open…"), this, [this] {   // every file LibreRaman writes
        showArea(0);
        m_browser->openFilesDialog();
    });
    open->setObjectName(QStringLiteral("openFiles"));
    open->setShortcut(QKeySequence::Open);
    open->setToolTip(QStringLiteral("Open spectra and series (CSV, SPC, JCAMP-DX) into the Measure area"));
    m->addSeparator();
    m_usageAction = m->addAction(QStringLiteral("Usage log…"), this, &MainWindow::openUsageLog);
    m_usageAction->setObjectName(QStringLiteral("usageLog"));
    m_usageAction->setToolTip(QStringLiteral("Who used the instrument and when, one log per sign-in"));
    m->addSeparator();
    QAction* a = m->addAction(QStringLiteral("Quit"), this, &QWidget::close);
    a->setShortcut(QKeySequence::Quit);
    a->setMenuRole(QAction::QuitRole);
    if (desktop::supported()) {
        auto* d = new QAction(QStringLiteral("Put an icon on the desktop"), m);
        m->insertAction(a, d);
        d->setToolTip(QStringLiteral("A LibreRaman launcher in the desktop folder"));
        connect(d, &QAction::triggered, this, [this] {
            const QString err = desktop::createLauncher();
            if (err.isEmpty())
                addLog(QStringLiteral("Desktop icon: %1").arg(desktop::launcherPath()));
            else if (dialogsEnabled())
                QMessageBox::warning(this, QStringLiteral("Desktop icon"), QStringLiteral("No desktop icon: %1").arg(err));
            else
                addLog(QStringLiteral("No desktop icon: %1").arg(err));
        });
        m->insertSeparator(a);
    }

    // niche acquisition modes in their own windows (the Measure page stays as it is)
    m = menuBar()->addMenu(QStringLiteral("&Measure"));
    QAction* snr = m->addAction(QStringLiteral("Acquire until S/N…"), m_measure, &MeasurePage::openSnrDialog);
    snr->setObjectName(QStringLiteral("acquireUntilSnr"));
    m_snrAction = snr;
    snr->setToolTip(QStringLiteral("Add up short frames until a band reaches a target signal-to-noise ratio"));
    QAction* rep = m->addAction(QStringLiteral("Repeated measurements…"), m_measure, &MeasurePage::openRepeatDialog);
    rep->setObjectName(QStringLiteral("repeatedMeasurements"));
    rep->setToolTip(QStringLiteral("Several spectra of one vial, shaken or rotated in between: mean ± sd"));
    m->setToolTipsVisible(true);

    m = menuBar()->addMenu(QStringLiteral("&Instrument"));
    QMenu* instMenu = m;
    QAction* fac = m->addAction(QStringLiteral("Load factory calibration…"), this, &MainWindow::loadFactoryCalibration);
    fac->setToolTip(QStringLiteral("Load the wavelength calibration from BS_Device_Settings.ini (BS_System folder)"));
    m_shutDownAction = m->addAction(QStringLiteral("Shut down instrument…"), this, &MainWindow::shutDownInstrument);
    m_shutDownAction->setToolTip(QStringLiteral("Laser off, then switch the instrument off"));
    m_shutDownAction->setEnabled(false);
    {
        QAction* file = m->addAction(QStringLiteral("Molly connection…"), this, &MainWindow::openMollyConnect);
        file->setObjectName(QStringLiteral("mollyConnection"));
        file->setToolTip(QStringLiteral("Address and login of Molly, or its connection file"));
        m_mollyAddress = m->addAction(QStringLiteral("Molly address…"), this, [this] {
            QString host = QStringLiteral("10.10.0.1");
            try {
                host = lr::molly::readConnectionFile(lr::molly::defaultConnectionPath()).host;
            } catch (const std::exception&) {
            }
            bool ok = false;
            const QString h = QInputDialog::getText(this, QStringLiteral("Molly address"),
                                                    QStringLiteral("Address (dock: 10.10.0.1)"), QLineEdit::Normal,
                                                    host, &ok);
            if (ok)
                setMollyAddress(h);
        });
        m_mollyAddress->setObjectName(QStringLiteral("mollyAddress"));
        m_mollyForget = m->addAction(QStringLiteral("Forget Molly's certificate"), this, &MainWindow::forgetMollyCertificate);
        m_mollyForget->setObjectName(QStringLiteral("mollyForgetCertificate"));
        m_mollyForget->setToolTip(QStringLiteral("The next connection accepts and remembers Molly's certificate"));
        m_mollyOnly = {file, m_mollyAddress, m_mollyForget};
        connect(instMenu, &QMenu::aboutToShow, this, [this] {   // need the connection file
            QString cert;
            bool have = false;
            try {
                const auto c = lr::molly::readConnectionFile(lr::molly::defaultConnectionPath());
                have = true;
                cert = QString::fromLatin1(c.certSha256);
            } catch (const std::exception&) {
            }
            const bool locked = !mollyFileRefusal().isEmpty();   // not while measuring or connecting
            m_mollyOnly[0]->setEnabled(!locked);
            m_mollyAddress->setEnabled(have && !locked);
            m_mollyForget->setEnabled(have && !cert.isEmpty() && !locked);
        });
    }
    m->addSeparator();
    QMenu* onClose = m->addMenu(QStringLiteral("When closing LibreRaman"));
    m_coraOnly = {fac, m_shutDownAction, onClose->menuAction()};
    auto* grp = new QActionGroup(onClose);
    const std::pair<const char*, OnClose> choices[] = {{"Ask", OnClose::Ask},
                                                       {"Shut the instrument down", OnClose::ShutDown},
                                                       {"Leave the instrument on", OnClose::LeaveOn}};
    for (const auto& [label, policy] : choices) {
        QAction* c = onClose->addAction(QString::fromLatin1(label));
        c->setCheckable(true);
        grp->addAction(c);
        const OnClose p = policy;
        connect(c, &QAction::triggered, this, [p] { setOnClosePolicy(p); });
    }
    connect(onClose, &QMenu::aboutToShow, this, [grp] {      // reflect "Remember my choice"
        grp->actions().at(int(onClosePolicy()))->setChecked(true);
    });
    m->addSeparator();
    m_apiAction = m->addAction(QStringLiteral("Local API (command line, scripts, AI agents)"));
    m_apiAction->setCheckable(true);
    m_apiAction->setChecked(m_api->isRunning());
    m_apiAction->setToolTip(QStringLiteral("Let the command line, scripts and AI agents on this computer use LibreRaman"));
    connect(m_apiAction, &QAction::triggered, this, [this](bool on) {
        QSettings().setValue(QLatin1String(kApiEnabledKey), on);
        if (on)
            startApi();
        else
            stopApi();
    });
    m_remoteAction = m->addAction(QStringLiteral("Allow remote measurements"));
    m_remoteAction->setCheckable(true);
    m_remoteAction->setChecked(m_api->remoteControl());
    m_remoteAction->setToolTip(QStringLiteral("Let the command line, scripts and AI agents start measurements (laser on). ARM on the instrument is still required."));
    connect(m_remoteAction, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QLatin1String(kRemoteControlKey), on);
        m_api->setRemoteControl(on);
    });
#if defined(Q_OS_WIN)
    m->addSeparator();
    m->addAction(QStringLiteral("Repair USB drivers…"), this, &MainWindow::repairDrivers);
#endif

    m = menuBar()->addMenu(QStringLiteral("&Tools"));
    QAction* carbonAct = m->addAction(QStringLiteral("Carbon D/G analysis…"), this, [this] {
        auto* host = qobject_cast<DataPageHost*>(page(QStringLiteral("Data")));
        if (!host) return;
        showArea(int(pageAreas().indexOf(QStringLiteral("Data"))));
        host->dataPage()->carbonDialog();
    });
    carbonAct->setObjectName(QStringLiteral("carbonAction"));
    carbonAct->setToolTip(QStringLiteral("D/G bands of carbons (current spectrum of the Data area): I_D/I_G, L_a "
                                         "(532 nm), D′, 2D band"));
    m->addSeparator();
    m_signInAction = m->addAction(QStringLiteral("Ask who is measuring"));
    m_signInAction->setObjectName(QStringLiteral("signInSetting"));
    m_signInAction->setCheckable(true);
    m_signInAction->setChecked(signInOn());
    m_signInAction->setToolTip(QStringLiteral("Sign-in at the start, a folder per user and the usage log"));
    connect(m_signInAction, &QAction::toggled, this, [this](bool on) {
        if (m_ctl->isMeasuring() || m_measure->toolsRunning()) {
            const QSignalBlocker b(m_signInAction);
            m_signInAction->setChecked(!on);
            addLog(QStringLiteral("Wait until the measurement has finished, or press Stop."));
            return;
        }
        QSettings().setValue(QStringLiteral("users/sign_in"), on);
        applySignInSetting();
    });
    QMenu* autoOut = m->addMenu(QStringLiteral("Sign out when idle"));
    auto* outGroup = new QActionGroup(autoOut);
    for (int min : {0, 15, 30, 60, 120}) {
        QAction* c = autoOut->addAction(min ? QStringLiteral("After %1 min").arg(min) : QStringLiteral("Never"));
        c->setCheckable(true);
        outGroup->addAction(c);
        connect(c, &QAction::triggered, this, [min] { QSettings().setValue(QStringLiteral("users/auto_signout_min"), min); });
    }
    connect(autoOut, &QMenu::aboutToShow, this, [this, outGroup] {
        const QList<int> v{0, 15, 30, 60, 120};
        const int i = int(v.indexOf(autoSignOutMin()));
        for (QAction* c : outGroup->actions()) c->setChecked(false);
        if (i >= 0) outGroup->actions().at(i)->setChecked(true);
    });

    m = menuBar()->addMenu(QStringLiteral("&Help"));
    QAction* qs = m->addAction(QStringLiteral("Quick start"), this, [this] { showHelp(HelpWindow::Doc::QuickStart); });
    qs->setShortcut(QKeySequence::HelpContents);
    m->addAction(QStringLiteral("Manual"), this, [this] { showHelp(HelpWindow::Doc::Manual); });
    m->addAction(QStringLiteral("Methods and references"), this, [this] { showHelp(HelpWindow::Doc::Methods); })
        ->setObjectName(QStringLiteral("methodsHelp"));
    m->addAction(QStringLiteral("Molly network set-up"), this, &MainWindow::showNetworkHelp)
        ->setObjectName(QStringLiteral("networkHelp"));
    // mollytest: temporary (removed in a later release with gui/mollytest.*)
    m->addAction(QStringLiteral("Molly connection test…"), this, [this] {
         auto* d = new MollyTestDialog(this);
         d->setAttribute(Qt::WA_DeleteOnClose);
         d->open();
     })->setObjectName(QStringLiteral("mollyConnectionTest"));
    m->addSeparator();
    m->addAction(QStringLiteral("About LibreRaman"), this, [this] {
        QMessageBox::about(this, QStringLiteral("About LibreRaman"),
                           QStringLiteral("<h3>LibreRaman %1</h3>"
                                          "<p>Measurement, calibration and analysis of Raman spectra "
                                          "(Anton Paar Cora 5000).</p>"
                                          "<p>C. André Ohlin, Umeå University</p>"
                                          "<p>MIT licence</p>"
                                          "<p>Tested with: Cora 5000 at 532 nm (Windows 11, macOS 12, Linux).</p>")
                               .arg(QStringLiteral(LIBRERAMAN_VERSION)));
    });
}

void MainWindow::showHelp(HelpWindow::Doc d) {
    if (!m_help)
        m_help = new HelpWindow(this);
    m_help->showDoc(d);
    m_help->show();
    m_help->raise();
    m_help->activateWindow();
}

void MainWindow::showNetworkHelp() {
    showHelp(HelpWindow::Doc::Manual);
    m_help->showSection(HelpWindow::Doc::Manual, QStringLiteral("Network set-up (Molly)"));
}

void MainWindow::updateForKind() {
    const bool molly = m_ctl->kind() == Controller::Kind::Molly;
    if (m_simKind) {
        const QSignalBlocker b(m_simKind);
        m_simKind->setCurrentIndex(m_simKind->findData(kindKey(m_ctl->kind())));
    }
    for (QAction* a : m_coraOnly) a->setVisible(!molly);
    for (QAction* a : m_mollyOnly) a->setVisible(molly);
    if (m_snrAction) m_snrAction->setVisible(!molly);   // needs a laser-off background
    for (QWidget* w : m_simCoraOnly) w->setVisible(!molly);
    for (QWidget* w : m_simMollyOnly) w->setVisible(molly);
    if (m_simSample) {
        const QStringList names = molly ? lr::molly::SimDevice::sampleNames() : m_coraSamples;
        QStringList have;
        for (int i = 0; i < m_simSample->count(); ++i) have << m_simSample->itemText(i);
        if (have != names) {
            const QSignalBlocker b(m_simSample);
            m_simSample->clear();
            m_simSample->addItems(names);
        }
    }
}

QString MainWindow::kindKey(Controller::Kind k) {
    return k == Controller::Kind::Molly ? QStringLiteral("molly") : QStringLiteral("cora");
}

// why the instrument can't be changed now ("": it can)
QString MainWindow::changeRefusal() const {
    if (m_ctl->isBusy())
        return QStringLiteral("Busy: stop the current measurement first.");
    if (const RepeatDialog* r = m_measure->repeatDialog(); r && r->running())   // one group, one instrument
        return QStringLiteral("Finish the repeated measurements first.");
    if (const lr::Instrument* i = m_ctl->instrument(); i && i->laserOn())
        return QStringLiteral("The laser is on: press STOP first.");
    return {};
}

// What quitting now would stop, as a question ("": nothing runs).
QString MainWindow::quitQuestion() const {
    const bool sim = m_instrument->simulator();
    if (m_ctl->isBusy() && !m_ctl->isMeasuring())     // a connection job
        return sim ? QStringLiteral("The simulator is starting. Stop it and quit?")
                   : QStringLiteral("The instrument is being connected. Stop and quit?");
    if (const RepeatDialog* r = m_measure->repeatDialog(); r && r->running())   // (also waiting for the next vial)
        return sim ? QStringLiteral("Simulated repeated measurements are not finished. Stop them and quit?")
                   : QStringLiteral("Repeated measurements are not finished. Stop them and quit?");
    if (m_ctl->isBusy() || m_measure->toolsRunning())
        return sim ? QStringLiteral("A simulated measurement is running. Stop it and quit?")
                   : QStringLiteral("A measurement is running. Stop it and quit?");
    return {};
}

// The instrument menu leaves the simulator (not connected): the instrument chosen last again, and its kind.
void MainWindow::leaveSimulator() {
    if (!m_instrument->simulator()) return;
    m_instrument->leaveSimulator();
    const auto k = m_instrument->key() == kindKey(Controller::Kind::Molly) ? Controller::Kind::Molly : Controller::Kind::Cora;
    if (k != m_ctl->kind() && !m_ctl->isBusy()) m_ctl->setKind(k);   // (busy: once its job has ended, busyChanged)
    updateInstrument();
}

// The connection there is ends (laser off); a Cora stays switched on (Instrument > Shut down switches it off).
void MainWindow::leaveInstrument() {
    m_measure->setReady(false);
    m_info = {};
    m_connectTried = false;
    if (m_ctl->instrument()) {
        addLog(m_ctl->simulated() ? QStringLiteral("Simulator disconnected") : QStringLiteral("Instrument disconnected"));
        m_ctl->disconnectInstrument();
    }
    onStatus(m_status);
}

// The instrument menu: another instrument ends the connection there is (Connect connects); the simulator (it plays the
// instrument chosen last, its bar changes that) starts at once.
bool MainWindow::onInstrumentChosen(const QString& to) {
    if (const QString why = changeRefusal(); !why.isEmpty()) {
        QTimer::singleShot(0, this, [this, why] { onError(why); });   // (a dialog: once the menu shows the old one again)
        return false;
    }
    leaveInstrument();
    if (to == InstrumentMenu::simulatorKey()) {
        addLog(QStringLiteral("Instrument: Simulator"));
        connectInstrument(true);
        updateInstrument();
        return true;
    }
    {
        const auto k = to == kindKey(Controller::Kind::Molly) ? Controller::Kind::Molly : Controller::Kind::Cora;
        if (k != m_ctl->kind()) m_ctl->setKind(k);
        addLog(QStringLiteral("Instrument: %1").arg(Controller::kindName(k)));
    }
    updateInstrument();
    return true;
}

void MainWindow::detectInstrument() {
    if (!m_instrument->following()) return m_detect->stop();
    if (!m_detect->isActive()) m_detect->start(3000);
    if (!m_instrument->setDetected(m_coraOnUsb() ? kindKey(Controller::Kind::Cora) : QString())) return;
    m_ctl->setKind(m_instrument->key() == kindKey(Controller::Kind::Molly) ? Controller::Kind::Molly : Controller::Kind::Cora);
    onStatus(m_status);
}

QString MainWindow::instrumentText() const {
    const QString name = Controller::kindName(m_ctl->kind());
    if (m_ctl->connection() != Controller::Connection::Connected || !m_ctl->instrument()) return QStringLiteral("Not connected (%1)").arg(name);
    return m_ctl->simulated() ? QStringLiteral("Simulator: simulated %1").arg(name) : QStringLiteral("Connected to %1 S/N %2").arg(name, m_info.serial);
}

void MainWindow::updateInstrument() {
    const bool instrument = !m_instrument->simulator();
    m_instrument->setEnabled(!m_ctl->isBusy());
    m_connect->setVisible(instrument);                // the simulator has nothing to connect
    m_connect->setEnabled(!m_ctl->isBusy());
    if (m_simKind) m_simKind->setEnabled(!m_ctl->isBusy());
    m_connect->setText(m_ctl->connection() == Controller::Connection::Connected && m_ctl->instrument() ? QStringLiteral("Disconnect")
                                                                                                       : QStringLiteral("Connect"));
}

void MainWindow::mollyMessage(const QString& text, bool warning) {
    addLog(text);
    if (!dialogsEnabled())
        return;
    if (warning)
        QMessageBox::warning(this, QStringLiteral("Molly"), text);
}

QString MainWindow::mollyFileRefusal() const {
    if (m_ctl->isBusy())
        return QStringLiteral("Busy: stop the current measurement first.");
    if (const RepeatDialog* r = m_measure->repeatDialog(); r && r->running())
        return QStringLiteral("Finish the repeated measurements first.");
    return {};
}

void MainWindow::reconnectMolly() {
    if (!m_instrument->simulator() && m_instrument->key() == kindKey(Controller::Kind::Molly) && m_connectTried && !m_ctl->isBusy())   // (never the first connection)
        connectInstrument(false);
}

MollyConnectDialog* MainWindow::openMollyConnect() {
    if (auto* open = findChild<MollyConnectDialog*>(); open && open->isVisible()) {
        open->raise();
        return open;
    }
    if (const QString why = mollyFileRefusal(); !why.isEmpty()) {
        mollyMessage(QStringLiteral("Molly connection not changed: ") + why, true);
        return nullptr;
    }
    auto* d = new MollyConnectDialog(this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    connect(d, &MollyConnectDialog::stored, this, [this](const QString& ns) {
        addLog(ns == lr::molly::kPlaceholderNs ? QStringLiteral("Molly connection stored")
                                               : QStringLiteral("Molly connection stored (namespace from the device)"));
        if (!m_ctl->isBusy() && !m_instrument->simulator() && m_instrument->key() == kindKey(Controller::Kind::Molly)) connectInstrument(false);
    });
    connect(d, &QDialog::finished, this, [this](int r) {
        if (r != MollyConnectDialog::kLoadFile)
            return;
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Molly connection file"), QString(),
                                                          QStringLiteral("Connection file (*.conf *.ini);;All files (*)"));
        if (!path.isEmpty())
            importMollyConnection(path);
    });
    d->open();
    return d;
}

bool MainWindow::importMollyConnection(const QString& path) {
    if (const QString why = mollyFileRefusal(); !why.isEmpty()) {
        mollyMessage(QStringLiteral("Molly connection file not used: ") + why, true);
        return false;
    }
    try {   // owner-only (holds the login); a file without a certificate keeps the remembered one
        lr::molly::importConnectionFile(path, lr::molly::defaultConnectionPath());
    } catch (const std::exception& e) {
        mollyMessage(QStringLiteral("Molly connection file not used: ") + QString::fromUtf8(e.what()), true);
        return false;
    }
    mollyMessage(QStringLiteral("Molly connection file stored"));
    reconnectMolly();
    return true;
}

bool MainWindow::setMollyAddress(const QString& host) {
    const QString h = host.trimmed();
    if (const QString why = mollyFileRefusal(); !why.isEmpty()) {
        mollyMessage(QStringLiteral("Molly address not changed: ") + why, true);
        return false;
    }
    if (!lr::molly::isValidHost(h)) {
        mollyMessage(QStringLiteral("Molly address not changed: \"%1\" is not an address (e.g. 10.10.0.1)").arg(h), true);
        return false;
    }
    const QString path = lr::molly::defaultConnectionPath();
    try {
        if (lr::molly::readConnectionFile(path).host == h)
            return true;
        lr::molly::updateConnectionFile(path, [&h](lr::molly::Connection& c) { c.host = h; });
    } catch (const std::exception& e) {
        mollyMessage(QStringLiteral("Molly address not changed: ") + QString::fromUtf8(e.what()), true);
        return false;
    }
    mollyMessage(QStringLiteral("Molly address: %1").arg(h));
    reconnectMolly();
    return true;
}

void MainWindow::forgetMollyCertificate() {
    if (const QString why = mollyFileRefusal(); !why.isEmpty()) {
        mollyMessage(why, true);
        return;
    }
    const QString path = lr::molly::defaultConnectionPath();
    try {
        lr::molly::updateConnectionFile(path, [](lr::molly::Connection& c) { c.certSha256.clear(); });
    } catch (const std::exception& e) {
        mollyMessage(QString::fromUtf8(e.what()), true);
        return;
    }
    mollyMessage(QStringLiteral("Molly's certificate forgotten"));
    reconnectMolly();
}

void MainWindow::fitToScreen() {
    // at most the available screen area (macOS: without menu bar and Dock)
    QScreen* scr = QGuiApplication::primaryScreen();
    if (!scr) {
        resize(1440, 900);
        return;
    }
    const QRect a = scr->availableGeometry();
    // large enough for the Measure page without scrolling (1080p at 100 % and 125 %, 1920×1200, Mac laptops)
    const int w = std::min(1680, int(a.width() * 0.94)), h = std::min(1000, int(a.height() * 0.94));
    resize(w, h);
    move(a.x() + (a.width() - w) / 2, a.y() + (a.height() - h) / 2);
}

Page* MainWindow::page(const QString& area) const {
    const int i = int(pageAreas().indexOf(area));
    return i >= 0 && i < int(m_pages.size()) ? m_pages[std::size_t(i)] : nullptr;
}

int MainWindow::currentArea() const { return m_stack->currentIndex(); }

void MainWindow::showArea(int k) {
    m_stack->setCurrentIndex(k);
    m_browser->setVisible(k == 0);
    m_sideStretch->setVisible(k != 0);
    for (std::size_t i = 0; i < m_sideButtons.size(); ++i)
        m_sideButtons[i]->setChecked(int(i) == k);
    if (k >= 0 && k < int(m_pages.size()))
        m_pages[std::size_t(k)]->activated();
}

void MainWindow::addLog(const QString& msg) {
    m_log->appendPlainText(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss  ")) + msg);
    if (m_api)
        m_api->recordLog(msg);
}

bool MainWindow::startApi(int port, const QString& apiFile) {
    const int p = port >= 0 ? port : QSettings().value(QLatin1String(kApiPortKey), int(lr::api::kDefaultPort)).toInt();
    QString err;
    const bool ok = m_api->start(quint16(p), apiFile.isEmpty() ? lr::api::defaultApiFile() : apiFile, &err);
    m_apiError = ok ? QString() : err;
    if (!ok)
        addLog(QStringLiteral("Local API not started (port %1): %2").arg(p).arg(err));
    updateRemoteTile();
    if (m_apiAction)
        m_apiAction->setChecked(ok);
    return ok;
}

void MainWindow::stopApi() {
    m_apiError.clear();
    if (m_api->isRunning()) {
        m_api->stop();
        addLog(QStringLiteral("Local API stopped"));
    }
    if (m_apiAction)
        m_apiAction->setChecked(false);
    updateRemoteTile();
}

void MainWindow::updateRemoteTile() {
    if (!m_api->isRunning() && !m_apiError.isEmpty()) {     // e.g. another LibreRaman owns the port
        m_strip->setRemote(StatusStrip::Remote::Off, QStringLiteral("not started"));
        m_strip->remoteTile()->setToolTip(QStringLiteral("Local API not started: ") + m_apiError);
    } else if (!m_api->isRunning()) {
        m_strip->setRemote(StatusStrip::Remote::Off, QStringLiteral("local API off"));
        m_strip->remoteTile()->setToolTip({});
    }
    if (m_api->isRunning()) {
        m_strip->remoteTile()->setToolTip({});
        m_strip->setRemote(m_api->remoteControl() ? StatusStrip::Remote::Control : StatusStrip::Remote::ReadOnly,
                           QStringLiteral("127.0.0.1:%1").arg(m_api->port()));
    }
    if (m_remoteAction && m_remoteAction->isChecked() != m_api->remoteControl())
        m_remoteAction->setChecked(m_api->remoteControl());
}

void MainWindow::onError(const QString& msg) {
    addLog(QStringLiteral("ERROR: ") + msg.section(QLatin1Char('\n'), 0, 0));
    if (dialogsEnabled())
        QMessageBox::warning(this, QStringLiteral("LibreRaman"), msg);
}

void MainWindow::updateTitle(bool laserOn) {
    if (laserOn == m_laserTitle)
        return;
    m_laserTitle = laserOn;
    setWindowTitle((laserOn ? QStringLiteral("● LASER ON – ") : QString()) + kTitle);
}

void MainWindow::onStatus(const StatusView& status) {
    m_status = status;
    StatusView st = status;
    if (!m_ctl->instrument() && !m_ctl->isBusy()) {   // nothing connected, and nothing being looked for
        if (!m_connectTried) st.connection = QStringLiteral("not connected");
    }
    m_strip->update(st);
    updateInstrument();
    if (st.connection != QLatin1String("connected"))
        m_measure->setReady(false);
    updateTitle(st.laserOn);
    m_simBar->setVisible(st.simulated);
    if (m_shutDownAction)
        m_shutDownAction->setEnabled(st.connection == QLatin1String("connected") && m_ctl->instrument());
}

void MainWindow::onConnected(const InstrumentInfo& info) {
    m_info = info;
    m_instrument->select(info.simulated ? InstrumentMenu::simulatorKey() : kindKey(m_ctl->kind()));   // also connected another way
    m_connectTried = true;
    m_measure->setReady(true);
    if (info.simulated && m_simSample)
        m_ctl->simSetSample(m_simSample->currentText());
    if (info.simulated && m_simLidAccessory && !m_ctl->connectedToMolly())   // a new simulated Cora: as the bar shows
        m_ctl->simSetLidAccessory(m_simLidAccessory->isChecked());
    if (info.simulated && m_simMollyArmed && m_ctl->connectedToMolly()) {   // a new simulated device: as the bar shows
        m_ctl->simSetMollyArmed(m_simMollyArmed->isChecked());
        m_ctl->simSetMollyTip(m_simMollyTip->currentText());
    }
    addLog(QStringLiteral("Instrument ready: %1 S/N %2, calibration %3").arg(info.model, info.serial, info.calibration));
}

void MainWindow::onConnectFailed(const QString& msg) {
    addLog(QStringLiteral("No instrument: ") + msg.section(QLatin1Char('\n'), 0, 0));
    if (m_instrument->simulator()) {                  // nothing to connect again
        leaveSimulator();
        m_connectTried = false;
        updateInstrument();
        if (dialogsEnabled())
            QTimer::singleShot(0, this, [this, msg] { QMessageBox::warning(this, QStringLiteral("Simulator"), msg); });
        return;
    }
    updateInstrument();
    if (!dialogsEnabled())
        return;
    // after the other receivers (main(): show this window and close the splash screen)
    const bool molly = m_ctl->kind() == Controller::Kind::Molly;
    if (molly && !m_ctl->simulated() && !QFileInfo::exists(lr::molly::defaultConnectionPath())) {
        QTimer::singleShot(0, this, [this] { openMollyConnect(); });   // first connection: address and login
        return;
    }
    QTimer::singleShot(0, this, [this, msg, molly] {
        QMessageBox r(this);
        r.setWindowTitle(QStringLiteral("No Raman spectrometer found"));
        r.setIcon(QMessageBox::Warning);
        r.setText(QStringLiteral("<b>No Raman spectrometer found.</b>"));
        r.setInformativeText((molly ? QStringLiteral("Check that Molly is switched on and in its dock, the network cable, "
                                                     "and this computer's fixed address (Help > Molly network set-up).<br><br>")
                                    : QStringLiteral("Check the USB cable, switch the instrument on and press <i>On</i> "
                                            "(wait until its screen is ready), and close any other program that uses the instrument."
                                            "<br><br>")) +
                             msg.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")));
        QPushButton* retry = r.addButton(QStringLiteral("Try again"), QMessageBox::AcceptRole);
        r.addButton(QMessageBox::Close);
        r.setDefaultButton(retry);
        r.exec();
        if (r.clickedButton() == retry)
            connectInstrument(false);
    });
}

void MainWindow::onSpectrum(const lr::Spectrum& sp) {
    for (Page* p : m_pages)                           // Measure page: plot; Data page: add_to_data
        p->addSpectrum(sp);
}

void MainWindow::connectInstrument(bool simulate) {
    if (!m_ctl->isBusy()) {                           // (busy: the controller says so)
        m_instrument->select(simulate ? InstrumentMenu::simulatorKey() : kindKey(m_ctl->kind()));
        m_connectTried = true;
        m_measure->setReady(false);
        m_info = {};
    }
    m_ctl->connectInstrument(simulate);
}

void MainWindow::loadFactoryCalibration() {
    if (m_ctl->isBusy()) {
        if (dialogsEnabled())
            QMessageBox::information(this, QStringLiteral("Factory calibration"),
                                     QStringLiteral("Stop the measurement first."));
        return;
    }
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Factory calibration of the instrument (BS_Device_Settings.ini)"), QString(),
        QStringLiteral("Instrument settings (BS_Device_Settings.ini *.ini);;All files (*)"));
    if (path.isEmpty())
        return;
    try {
        const Calibration cal = importFactoryIni(path);
        addLog(QStringLiteral("Factory calibration of S/N %1 stored: %2").arg(cal.serial, cal.source));
        const bool connected = !m_info.serial.isEmpty() && !m_ctl->simulated();
        if (connected && m_info.serial != cal.serial) {
            if (dialogsEnabled())
                QMessageBox::warning(this, QStringLiteral("Factory calibration"),
                                     QStringLiteral("The file is for S/N %1, not the connected S/N %2. "
                                                    "It is stored for S/N %1.")
                                         .arg(cal.serial, m_info.serial));
            return;
        }
        if (connected)
            connectInstrument(false);             // reconnect: the stored factory calibration is selected on connect
        else if (dialogsEnabled())
            QMessageBox::information(this, QStringLiteral("Factory calibration"),
                                     QStringLiteral("Stored for S/N %1; it is used when that instrument is connected.")
                                         .arg(cal.serial));
    } catch (const std::exception& e) {
        if (dialogsEnabled())
            QMessageBox::warning(this, QStringLiteral("Factory calibration"), QString::fromUtf8(e.what()));
        addLog(QStringLiteral("Factory calibration: ") + QString::fromUtf8(e.what()));
    }
}

void MainWindow::repairDrivers() {
    if (m_ctl->isBusy()) {
        if (dialogsEnabled())
            QMessageBox::information(this, QStringLiteral("LibreRaman"), QStringLiteral("Stop the running measurement first."));
        return;
    }
    // connected again afterwards only when the Cora was connected, or Connect had failed for want of the driver
    const auto coraWanted = [this] { return !m_instrument->simulator() && m_instrument->key() == kindKey(Controller::Kind::Cora) && m_connectTried; };
    const bool again = coraWanted();
    if (m_ctl->instrument() && !m_ctl->simulated() && !m_ctl->connectedToMolly()) {   // (Molly: the network, no USB driver)
        m_measure->setReady(false);
        m_info = {};
        m_ctl->disconnectInstrument();                // release the USB devices while their driver changes
    }
    std::shared_ptr<lr::windrivers::ElevatedProcess> proc;
    try {
        proc = lr::windrivers::repair();
    } catch (const lr::Error& e) {
        addLog(QStringLiteral("Driver repair: ") + QString::fromUtf8(e.what()));
        if (dialogsEnabled())
            QMessageBox::warning(this, QStringLiteral("LibreRaman"), QString::fromUtf8(e.what()));
        return;
    }
    addLog(QStringLiteral("Installing USB drivers…"));
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this, timer, proc, again, coraWanted] {
        const std::optional<int> code = proc->poll();
        if (!code)
            return;
        timer->stop();
        timer->deleteLater();
        addLog(QStringLiteral("USB driver set-up finished (code %1)").arg(*code));
        if (!again) return;
        QTimer::singleShot(3000, this, [this, coraWanted] {
            if (coraWanted() && !m_ctl->instrument() && !m_ctl->isBusy()) connectInstrument(false);
        });   // let Windows re-enumerate
    });
    timer->start(500);
}

MainWindow::OnClose MainWindow::onClosePolicy() {
    const QString v = QSettings().value(QLatin1String(kOnCloseKey), QStringLiteral("ask")).toString();
    if (v == QLatin1String("shutdown"))
        return OnClose::ShutDown;
    if (v == QLatin1String("leave"))
        return OnClose::LeaveOn;
    return OnClose::Ask;
}

void MainWindow::setOnClosePolicy(OnClose p) {
    QSettings().setValue(QLatin1String(kOnCloseKey), p == OnClose::ShutDown  ? QStringLiteral("shutdown")
                                                     : p == OnClose::LeaveOn ? QStringLiteral("leave")
                                                                             : QStringLiteral("ask"));
}

void MainWindow::closeEvent(QCloseEvent* e) {
    m_closing = true;
    struct Reset {
        bool& b;
        ~Reset() { b = false; }
    } reset{m_closing};
    if (m_shutDown) {
        e->accept();
        return;
    }
    if (!m_browser->confirmClose()) {                // processed spectra not saved
        e->ignore();
        return;
    }
    if (const QString q = quitQuestion(); !q.isEmpty() && dialogsEnabled() &&
        QMessageBox::question(this, QStringLiteral("Quit"), q) != QMessageBox::Yes) {
        e->ignore();
        return;
    }
    bool powerDown = false;
    const bool real = m_ctl->instrument() && !m_ctl->simulated() && !m_ctl->connectedToMolly() &&
                      m_ctl->connection() == Controller::Connection::Connected;
    if (real) {
        const OnClose policy = onClosePolicy();
        if (policy == OnClose::ShutDown) {
            powerDown = true;
        } else if (policy == OnClose::Ask && dialogsEnabled()) {
            QMessageBox q(this);
            q.setWindowTitle(QStringLiteral("Quit"));
            q.setIcon(QMessageBox::Question);
            q.setText(QStringLiteral("<b>Switch the Raman spectrometer off?</b>"));
            q.setInformativeText(QStringLiteral(
                "<p><b>Shut down</b>: switching on again takes about a minute.</p><p><b>Leave on</b>: ready for the "
                "next start.</p><p>The laser goes off either way.</p>"));
            QPushButton* down = q.addButton(QStringLiteral("Shut down"), QMessageBox::AcceptRole);
            QPushButton* leave = q.addButton(QStringLiteral("Leave on"), QMessageBox::RejectRole);
            q.addButton(QMessageBox::Cancel);
            q.setDefaultButton(leave);
            auto* remember = new QCheckBox(QStringLiteral("Remember my choice (Instrument > When closing LibreRaman)"));
            q.setCheckBox(remember);
            q.exec();
            if (q.clickedButton() != down && q.clickedButton() != leave) {
                e->ignore();
                return;
            }
            powerDown = q.clickedButton() == down;
            if (remember->isChecked())
                setOnClosePolicy(powerDown ? OnClose::ShutDown : OnClose::LeaveOn);
        }
    }
    if (m_ctl->isBusy())
        addLog(QStringLiteral("Stopping the measurement…"));
    m_api->stop();
    m_ctl->shutdown(powerDown);
    if (m_signedIn) m_recorder->signOut(QStringLiteral("program closed"));
    m_signedIn = false;
    m_idleTimer->stop();
    MeasurePage::setUserSlug({});
    m_shutDown = true;
    e->accept();
}

MainWindow::~MainWindow() {
    qApp->removeEventFilter(this);
    if (m_idleTimer) m_idleTimer->stop();
    if (m_signedIn) m_recorder->signOut(QStringLiteral("program closed"));
    MeasurePage::setUserSlug({});
}

// ---------------------------------------------------------------- users (as in LibreUVVis)

bool MainWindow::signInOn() const { return QSettings().value(QStringLiteral("users/sign_in"), true).toBool(); }

int MainWindow::autoSignOutMin() const {
    return std::max(0, QSettings().value(QStringLiteral("users/auto_signout_min"), 15).toInt());
}

void MainWindow::applySignInSetting() {
    if (signInOn()) {
        if (!m_signedIn) {
            m_top->setCurrentWidget(m_login);
            m_login->reload(MeasurePage::dataRoot(), m_ctl->kind() == Controller::Kind::Molly ? QStringLiteral("Molly")
                                                                                             : QStringLiteral("Cora 5000"));
        }
    } else {
        const bool was = m_signedIn;
        if (m_signedIn) {
            m_measure->closeTools();
            m_recorder->signOut(QStringLiteral("signed out"));
            m_signedIn = false;
            m_user = lr::User();
        }
        m_warn->hide();
        MeasurePage::setUserSlug({});
        if (was) m_measure->useDefaultFolder();       // the user's folder (chosen or per day) is theirs
        m_top->setCurrentWidget(m_main);
    }
    updateForUser();
}

void MainWindow::signIn(const lr::User& user) {
    if (m_signedIn) signOut(QStringLiteral("signed out"));
    if (m_signedIn) return;
    if (m_ctl->isMeasuring()) {                       // a measurement from the local API: not this user's
        const QString why = QStringLiteral("A measurement is running. Sign in when it has finished.");
        if (dialogsEnabled()) QMessageBox::information(this, QStringLiteral("Sign in"), why);
        else addLog(why);
        return;
    }
    m_user = user;
    m_signedIn = true;
    m_signedInFromOutside = m_commands && m_commands->running();   // may not measure: nobody is at the instrument
    MeasurePage::setUserSlug(user.slug);
    const bool resumed = !m_resumeSlug.isEmpty() && m_resumeSlug == user.slug;
    if (resumed && !m_resumeFolder.isEmpty() && QDir(m_resumeFolder).exists()) m_measure->setFolder(m_resumeFolder);
    else m_measure->useDefaultFolder();
    m_resumeSlug.clear();
    m_resumeFolder.clear();
    QString e;
    if (!m_recorder->signIn(MeasurePage::dataRoot(), user.name, user.slug, user.group, &e)) {
        if (dialogsEnabled()) QMessageBox::warning(this, QStringLiteral("Usage log"), e);
        else addLog(QStringLiteral("Usage log: ") + e);
    }
    m_lastInput = QDateTime::currentDateTime();
    m_top->setCurrentWidget(m_main);
    addLog((resumed ? QStringLiteral("Signed in again: ") : QStringLiteral("Signed in: ")) + user.name);
    updateForUser();
}

bool MainWindow::signInBySlug(const QString& slug) {
    lr::UserStore s(MeasurePage::dataRoot());
    s.load();
    const lr::User* u = s.find(slug);
    if (!u) return false;
    signIn(*u);
    return true;
}

void MainWindow::signOut(const QString& how) {
    if (!m_signedIn) return;
    if (m_ctl->isMeasuring() || m_measure->toolsRunning()) {   // never during a measurement (also Focus, S/N, repeats)
        if (how == QLatin1String("signed out")) addLog(QStringLiteral("Wait until the measurement has finished, or press Stop."));
        return;
    }
    if (QApplication::activeModalWidget() && QApplication::activeModalWidget() != m_warn) {   // a dialog is closing
        if (!m_signOutPending) {
            m_signOutPending = true;
            QTimer::singleShot(200, this, [this, how] {
                m_signOutPending = false;
                if (how == QLatin1String("auto sign-out") && m_lastInput.secsTo(QDateTime::currentDateTime()) < 5)
                    return;                           // back at work
                signOut(how);
            });
        }
        return;
    }
    m_warn->hide();
    m_measure->closeTools();                          // the next user starts without the last one's windows
    // after an automatic sign-out the same user signing in again keeps their save folder
    const bool keep = how == QLatin1String("auto sign-out") && m_user.slug != QLatin1String("guest");   // Guest is shared
    m_resumeSlug = keep ? m_user.slug : QString();
    m_resumeFolder = keep && !m_measure->folderIsAuto() ? m_measure->folder() : QString();
    m_recorder->signOut(how);
    addLog(QStringLiteral("Signed out: ") + m_user.name);
    m_signedIn = false;
    m_user = lr::User();
    MeasurePage::setUserSlug({});
    m_measure->useDefaultFolder();
    if (signInOn()) {
        m_top->setCurrentWidget(m_login);
        m_login->reload(MeasurePage::dataRoot(), m_ctl->kind() == Controller::Kind::Molly ? QStringLiteral("Molly")
                                                                                         : QStringLiteral("Cora 5000"));
    }
    updateForUser();
}

void MainWindow::updateForUser() {
    const bool on = signInOn();
    const bool page = on && !m_signedIn;              // the sign-in page is shown
    for (QAction* a : menuBar()->actions())
        if (a->text() != QLatin1String("&Help")) a->setVisible(!page);
    if (m_usageAction) m_usageAction->setVisible(on);
    if (m_signInAction) {
        const QSignalBlocker b(m_signInAction);
        m_signInAction->setChecked(on);
    }
    m_userChip->setVisible(on && m_signedIn);
    const QString name = m_signedIn ? m_user.name : QString();
    m_userChip->setText(QFontMetrics(m_userChip->font()).elidedText(name, Qt::ElideRight, 80));
    m_userMenu->clear();
    m_userMenu->addAction(QStringLiteral("My folder"), this, [] {
        const QString f = MeasurePage::defaultFolder().section(QLatin1Char('/'), 0, -2);
        QDir().mkpath(f);
        QDesktopServices::openUrl(QUrl::fromLocalFile(f));
    });
    m_userMenu->addAction(QStringLiteral("Report a problem…"), this, &MainWindow::reportProblem);
    m_userMenu->addSeparator();
    m_userMenu->addAction(QStringLiteral("Sign out"), this, [this] { signOut(QStringLiteral("signed out")); })
        ->setObjectName(QStringLiteral("signOut"));
}

void MainWindow::reportProblem() {
    bool ok = false;
    const QString note = QInputDialog::getMultiLineText(this, QStringLiteral("Report a problem"),
                                                        QStringLiteral("What went wrong? (kept in the usage log and shown "
                                                                       "to the next user)"),
                                                        {}, &ok);
    if (!ok || note.trimmed().isEmpty()) return;
    m_recorder->problem(note);
    addLog(QStringLiteral("Problem noted in the usage log."));
}

void MainWindow::openUsageLog() {
    UsageWindow w(MeasurePage::dataRoot(), m_recorder->active() ? m_recorder->row().log : QString(), this);
    w.exec();
}

bool MainWindow::eventFilter(QObject* o, QEvent* e) {
    switch (e->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::KeyPress:
    case QEvent::Wheel:
    case QEvent::MouseMove:
        if (m_warn && m_recorder) {                   // any input counts (also in a dialog), and ends the warning
            const QDateTime now = QDateTime::currentDateTime();
            if (m_lastInput.msecsTo(now) > 1000) {
                m_lastInput = now;
                m_recorder->activity();
                if (m_warn->isVisible() && e->type() != QEvent::MouseMove) m_warn->hide();
            }
        }
        break;
    default:
        break;
    }
    return QMainWindow::eventFilter(o, e);
}

void MainWindow::idleTick() {
    if (!m_signedIn || m_closing || m_signOutPending) return;
    const QDateTime now = QDateTime::currentDateTime();
    int limit = autoSignOutMin() * 60;
    if (qEnvironmentVariableIsSet("LIBRERAMAN_AUTO_SIGNOUT_S")) limit = qEnvironmentVariableIntValue("LIBRERAMAN_AUTO_SIGNOUT_S");
    const bool measuring = m_ctl->isBusy() || m_measure->toolsRunning();   // measuring: activity
    if (measuring) {
        m_lastInput = now;
        m_recorder->activity();
    }
    if (limit <= 0 || measuring) {
        if (m_warn->isVisible()) m_warn->hide();
        return;
    }
    const qint64 idle = m_lastInput.secsTo(now);
    if (idle >= limit) {
        autoSignOut();
    } else if (idle >= limit - 60) {
        m_warnText->setText(QStringLiteral("Signing out in %1 s").arg(limit - idle));
        if (!m_warn->isVisible() && dialogsEnabled()) m_warn->show();
    } else if (m_warn->isVisible()) {
        m_warn->hide();
    }
}

void MainWindow::autoSignOut() {
    m_warn->hide();
    if (QWidget* p = QApplication::activePopupWidget()) p->close();
    for (int k = 0; k < 10; ++k) {                    // dialogs left open are cancelled
        QWidget* w = QApplication::activeModalWidget();
        if (!w) break;
        if (auto* d = qobject_cast<QDialog*>(w)) d->reject();
        else w->close();
    }
    QTimer::singleShot(0, this, [this] { signOut(QStringLiteral("auto sign-out")); });
}

}  // namespace lr::gui
