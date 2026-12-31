#pragma once
// Main window (Python gui/app.py MainWindow): status strip with STOP, simulator bar, side bar with the
// areas (Measure, Data, Library, Analysis, Calibration; see page.h for plugging in pages), log view at the
// bottom, File, Instrument and Help menus (Help: quick start and manual, helpwindow.h).
//
// Closing: asks whether to stop a running measurement, and (real instrument) whether to shut the instrument
// down or leave it on, with "Remember my choice" (QSettings "instrument/onClose": ask | shutdown | leave;
// also selectable in Instrument > When closing). With dialogsEnabled() == false (tests, self-test) nothing
// is asked: a running measurement is stopped and the remembered choice is used ("ask" = leave on).
//
// Local API (apiserver.h): the window owns the ApiServer; main() starts it (startApi()) unless switched off
// (Instrument > Local API; QSettings "api/enabled", default on, "api/port", default 8765). Remote clients are
// read-only unless Instrument > Allow remote measurements is checked (QSettings "api/allowRemoteControl",
// default off). The REMOTE tile of the status strip shows off / read-only / control.
#include <QMainWindow>
#include <QString>
#include <functional>
#include <vector>

#include "controller.h"
#include "core/users.h"
#include "helpwindow.h"

#include <QDateTime>

class QAction;
class QComboBox;
class QDialog;
class QCheckBox;
class QPlainTextEdit;
class QLabel;
class QMenu;
class QPushButton;
class InstrumentMenu;
class QStackedWidget;
class QTimer;
class QToolButton;
class QAction;

namespace lr::gui {

class LoginPage;
class UsageRecorder;

class ApiServer;
class WindowCommands;
class MollyConnectDialog;
class MeasurePage;
class Page;
class SpectrumBrowser;
class StatusStrip;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    QString changeRefusal() const;
    QString quitQuestion() const;                    // what quitting now would stop ("": nothing)
    enum class OnClose { Ask, ShutDown, LeaveOn };

    explicit MainWindow(Controller* ctl, QWidget* parent = nullptr);
    ~MainWindow() override;

    Controller* controller() const { return m_ctl; }
    bool signedIn() const { return m_signedIn; }
    const lr::User& user() const { return m_user; }
    bool signInBySlug(const QString& slug);           // tests, --user
    LoginPage* loginPage() const { return m_login; }
    UsageRecorder* usageRecorder() const { return m_recorder; }
    MeasurePage* measurePage() const { return m_measure; }
    SpectrumBrowser* spectrumBrowser() const { return m_browser; }   // left of the Measure area
    Page* page(const QString& area) const;            // nullptr for unknown areas
    StatusStrip* statusStrip() const { return m_strip; }
    QWidget* simulatorBar() const { return m_simBar; }
    QComboBox* simulatorSample() const { return m_simSample; }
    QPlainTextEdit* logView() const { return m_log; }
    int currentArea() const;
    InstrumentInfo instrumentInfo() const { return m_info; }

    HelpWindow* helpWindow() const { return m_help; }  // nullptr until Help was used
    WindowCommands* commands() const { return m_commands; }   // everything the window can do, from outside
    QString instrumentText() const;                  // "Connected to …", "Not connected (…)", "Simulator: …"
    ApiServer* apiServer() const { return m_api; }
    QAction* apiAction() const { return m_apiAction; }
    QAction* remoteControlAction() const { return m_remoteAction; }
    QAction* shutDownAction() const { return m_shutDownAction; }
    QString apiError() const { return m_apiError; }   // why the local API is not running (empty: running/off)
    // Starts the local API on 127.0.0.1 (port < 0: QSettings "api/port"; apiFile empty: the default API file).
    bool startApi(int port = -1, const QString& apiFile = {});
    void stopApi();

    // Linux: ask once, when the window is first shown, whether to put an icon on the desktop (desktopentry.h).
    // Off by default (tests); main() switches it on except for --screenshot.
    void setOfferDesktopIcon(bool on) { m_offerDesktopIcon = on; }

    static OnClose onClosePolicy();
    static void setOnClosePolicy(OnClose p);

public slots:
    void showArea(int k);
    void addLog(const QString& msg);
    void connectInstrument(bool simulate);
    void repairDrivers();
    void loadFactoryCalibration();   // Instrument > Load factory calibration… (BS_Device_Settings.ini)                             // Windows: re-install the USB drivers, then reconnect
    void fitToScreen();
    // "Add to library…" from another page (Measure): the Library area stores it (Page::addToLibrary).
    Q_INVOKABLE bool addToLibrary(const lr::Spectrum& sp);   // invokable: DataPageHost calls it by name
    // "Match" on the Data page: the Library area matches the spectrum and is shown (Page::matchSpectrum).
    Q_INVOKABLE bool matchInLibrary(const lr::Spectrum& sp);
    // Instrument > Shut down instrument…: confirms (dialogsEnabled), stops a running measurement, then the
    // vendor power-down (real instrument) or a plain disconnect (simulator). Logs "Instrument shut down".
    void shutDownInstrument();
    void raiseWindow();                               // brought to the front (a second instance was started)
    void showHelp(lr::gui::HelpWindow::Doc d);         // Help > Quick start / Manual (one help window)
    void showNetworkHelp();                            // Help > Molly network set-up (section of the manual)

    // At the start without --sim: selects an instrument found on USB in the instrument menu (never connects).
    void detectInstrument();
    void setCoraDetector(std::function<bool()> f) { m_coraOnUsb = std::move(f); }   // (tests: instead of USB)
    // Instrument > Molly connection… (and when connecting to Molly finds no connection file): the window-modal
    // MollyConnectDialog; after it stored the connection, connects to Molly; its "Load connection file…" asks for
    // the file and imports it. nullptr when refused (busy).
    MollyConnectDialog* openMollyConnect();
    // "Load connection file…": checks the file (molly::readConnectionFile) and copies it to
    // molly::defaultConnectionPath() (owner-only); errors are shown and logged. Then reconnects to Molly.
    bool importMollyConnection(const QString& path);
    // Instrument > Molly address… (stored in the connection file; Ethernet dock: 10.10.0.1)
    bool setMollyAddress(const QString& host);
    void forgetMollyCertificate();                     // Instrument > Forget Molly's certificate
private slots:
    void onStatus(const lr::gui::StatusView& status);
    void onError(const QString& msg);
    void onConnected(const lr::gui::InstrumentInfo& info);
    void onConnectFailed(const QString& msg);
    void onSpectrum(const lr::Spectrum& sp);

protected:
    void closeEvent(QCloseEvent* e) override;
    void showEvent(QShowEvent* e) override;

private:
    void buildMenus();
    QWidget* buildSimulatorBar();
    static QString kindKey(Controller::Kind k);
    void leaveInstrument();
    bool onInstrumentChosen(const QString& to);
    void updateInstrument();                          // the instrument menu and Connect
    void leaveSimulator();                            // the instrument menu: back to the instrument chosen last, not connected
    void updateForKind();                             // menus, simulator bar, title of the instrument choice
    QString mollyFileRefusal() const;                 // why the connection file can't change now ("": it can)
    void reconnectMolly();                            // after a change of the connection file (real Molly)
    void mollyMessage(const QString& text, bool warning = false);
    void updateTitle(bool laserOn);
    void updateRemoteTile();

    // users (as in LibreUVVis): "Who is measuring?", per-user folders, auto sign-out, the usage log
    bool signInOn() const;                            // QSettings users/sign_in (default on)
    int autoSignOutMin() const;                       // QSettings users/auto_signout_min (default 15; 0 off)
    void applySignInSetting();
    void signIn(const lr::User& user);
    void signOut(const QString& how);
    void updateForUser();
    void idleTick();
    void autoSignOut();
    void reportProblem();
    void openUsageLog();
    bool eventFilter(QObject* o, QEvent* e) override;
    LoginPage* m_login = nullptr;
    QStackedWidget* m_top = nullptr;                  // the sign-in page or the program
    QWidget* m_main = nullptr;
    UsageRecorder* m_recorder = nullptr;
    lr::User m_user;
    bool m_signedIn = false;
    bool m_signOutPending = false;                    // a sign-out waits for a dialog to close
    QString m_resumeSlug, m_resumeFolder;   // signed out automatically: this user keeps their save folder
    bool m_closing = false;                           // closeEvent's questions are up: no auto sign-out
    QDateTime m_lastInput;
    QTimer* m_idleTimer = nullptr;
    QDialog* m_warn = nullptr;                  // "Signing out in 45 s" with I'm still here
    QLabel* m_warnText = nullptr;
    QToolButton* m_userChip = nullptr;
    QMenu* m_userMenu = nullptr;
    QAction* m_usageAction = nullptr;
    QAction* m_signInAction = nullptr;

    Controller* m_ctl;
    bool m_offerDesktopIcon = false;
    InstrumentInfo m_info;
    StatusStrip* m_strip;
    QWidget* m_simBar;
    QComboBox* m_simSample = nullptr;
    QCheckBox* m_simMollyArmed = nullptr;
    QComboBox* m_simMollyTip = nullptr;
    QStringList m_coraSamples;                        // simulator samples of each instrument
    std::vector<QWidget*> m_simCoraOnly;              // ARM, compartment, lid accessory
    std::function<bool()> m_coraOnUsb = &Controller::coraOnUsb;
    QCheckBox* m_simLidAccessory = nullptr;          // the simulator bar: lid-open accessory (simulated Cora)
    std::vector<QWidget*> m_simMollyOnly;             // laser armed, tip
    std::vector<QAction*> m_coraOnly, m_mollyOnly;    // Instrument menu entries of one instrument
    InstrumentMenu* m_instrument = nullptr;           // top left: Cora 5000, Molly
    WindowCommands* m_commands = nullptr;
    bool m_signedInFromOutside = false;
    QPushButton* m_connect = nullptr;
    QComboBox* m_simKind = nullptr;                   // the instrument the simulator plays
    QTimer* m_detect = nullptr;
    StatusView m_status;                              // the last status of the controller
    bool m_connectTried = false;                      // since the instrument was chosen
    QAction* m_snrAction = nullptr;
    QAction* m_mollyAddress = nullptr;
    QAction* m_mollyForget = nullptr;
    QStackedWidget* m_stack;
    MeasurePage* m_measure;
    SpectrumBrowser* m_browser = nullptr;
    QWidget* m_sideStretch = nullptr;
    std::vector<Page*> m_pages;                       // in pageAreas() order (m_pages[0] == m_measure)
    std::vector<QToolButton*> m_sideButtons;
    QPlainTextEdit* m_log;
    bool m_laserTitle = false;
    bool m_shutDown = false;
    ApiServer* m_api = nullptr;
    QAction* m_apiAction = nullptr;
    QAction* m_remoteAction = nullptr;
    QAction* m_shutDownAction = nullptr;
    QString m_apiError;
    HelpWindow* m_help = nullptr;
    void finishShutDown();
};

}  // namespace lr::gui
