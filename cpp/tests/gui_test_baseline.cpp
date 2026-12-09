// Baseline goldens for the window, the local API and the MCP server (tests/baseline_util.h): what a user or
// an agent sees now, so that adding another instrument cannot change it unnoticed. No geometry (fonts differ).
#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QProcess>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QDir>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <chrono>
#include <future>

#include "baseline_util.h"
#include "core/apiclient.h"
#include "gui/apiserver.h"
#include "gui/controller.h"
#include "gui/desktopentry.h"
#include "gui/mainwindow.h"
#include "gui/measurepage.h"
#include "gui/page.h"
#include "gui/statusstrip.h"
#include "gui/theme.h"

using namespace lr::gui;

namespace {

QString clean(QString s) { return s.replace('\n', "\\n").replace('&', ""); }

// One line per control with visible text: class, object name, text, and for lists their items.
void inventory(QWidget* root, QByteArray* out, int depth = 0) {
    for (QObject* o : root->children()) {
        auto* w = qobject_cast<QWidget*>(o);
        if (!w || w->isWindow()) continue;
        QString line;
        if (auto* b = qobject_cast<QAbstractButton*>(w))
            line = QStringLiteral("button \"%1\"%2").arg(clean(b->text()), b->isCheckable() ? " checkable" : "");
        else if (auto* e = qobject_cast<ElidedLabel*>(w); e && !e->fullText().isEmpty())   // (not as elided: font)
            line = QStringLiteral("label \"%1\"").arg(clean(e->fullText()));
        else if (auto* l = qobject_cast<QLabel*>(w); l && !l->text().isEmpty() && l->pixmap().isNull())
            line = QStringLiteral("label \"%1\"").arg(clean(l->text()));
        else if (auto* g = qobject_cast<QGroupBox*>(w))
            line = QStringLiteral("group \"%1\"").arg(clean(g->title()));
        else if (auto* c = qobject_cast<QComboBox*>(w)) {
            QStringList items;
            for (int i = 0; i < c->count(); ++i) items << clean(c->itemText(i));
            line = QStringLiteral("combo [%1]").arg(items.join(" | "));
        } else if (auto* t = qobject_cast<QTabWidget*>(w)) {
            QStringList tabs;
            for (int i = 0; i < t->count(); ++i) tabs << clean(t->tabText(i));
            line = QStringLiteral("tabs [%1]").arg(tabs.join(" | "));
        } else if (auto* s = qobject_cast<QAbstractSpinBox*>(w)) {
            line = QStringLiteral("spin %1").arg(QString::fromLatin1(w->metaObject()->className()));
            if (auto* d = qobject_cast<QDoubleSpinBox*>(s))
                line += QStringLiteral(" %1..%2 %3").arg(d->minimum()).arg(d->maximum()).arg(clean(d->suffix()));
            else if (auto* i = qobject_cast<QSpinBox*>(s))
                line += QStringLiteral(" %1..%2 %3").arg(i->minimum()).arg(i->maximum()).arg(clean(i->suffix()));
        } else if (auto* e = qobject_cast<QLineEdit*>(w); e && !e->placeholderText().isEmpty())
            line = QStringLiteral("edit placeholder \"%1\"").arg(clean(e->placeholderText()));
        if (!line.isEmpty()) {
            if (!w->objectName().isEmpty() && !w->objectName().startsWith("qt_")) line += " #" + w->objectName();
            *out += QByteArray(depth * 2, ' ') + line.toUtf8() + "\n";
        }
        if (!qobject_cast<QComboBox*>(w) && !qobject_cast<QAbstractSpinBox*>(w)) inventory(w, out, line.isEmpty() ? depth : depth + 1);
    }
}

void menus(const QList<QAction*>& actions, QByteArray* out, int depth) {
    for (QAction* a : actions) {
        if (a->isSeparator()) { *out += QByteArray(depth * 2, ' ') + "----\n"; continue; }
        *out += QByteArray(depth * 2, ' ') + clean(a->text()).toUtf8() +
                (a->shortcut().isEmpty() ? QByteArray() : "  [" + a->shortcut().toString().toUtf8() + "]") +
                (a->isCheckable() ? " checkable" : "") + "\n";
        if (a->menu()) menus(a->menu()->actions(), out, depth + 1);
    }
}

// Keys and value types of a JSON value (values that vary per run are not compared)
QJsonValue shape(const QJsonValue& v) {
    if (v.isObject()) {
        QJsonObject o;
        const QJsonObject in = v.toObject();
        for (auto it = in.begin(); it != in.end(); ++it) o.insert(it.key(), shape(it.value()));
        return o;
    }
    if (v.isArray()) return QJsonArray{v.toArray().isEmpty() ? QJsonValue("empty") : shape(v.toArray().at(0))};
    if (v.isString()) return "string";
    if (v.isDouble()) return "number";
    if (v.isBool()) return "bool";
    return "null";
}

QByteArray pretty(const QJsonValue& v) {
    return v.isObject() ? QJsonDocument(v.toObject()).toJson() : QJsonDocument(v.toArray()).toJson();
}

}  // namespace

class GuiTestBaseline : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void cleanupTestCase();
    void windowControls();
    void apiInfo();
    void mcpTools();

private:
    lr::api::Reply call(const QByteArray& method, const QString& path);
    QTemporaryDir m_tmp, m_settingsDir, m_cfg;
    Controller* m_ctl = nullptr;
    MainWindow* m_win = nullptr;
};

void GuiTestBaseline::initTestCase() {
    QStandardPaths::setTestModeEnabled(true);          // no calibration or log of this machine
    qputenv("XDG_CONFIG_HOME", m_cfg.path().toUtf8());   // calibrations are kept there
    QCoreApplication::setOrganizationName(QStringLiteral("LibreRamanTest"));
    QCoreApplication::setApplicationName(QStringLiteral("gui_test_baseline"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    qputenv("LIBRERAMAN_API_FILE", m_tmp.filePath(QStringLiteral("api.json")).toUtf8());
    theme::apply(*qApp, theme::Mode::Light);
    setDialogsEnabled(false);
    m_ctl = new Controller;
    m_ctl->setSimulatorSpeed(50);
    m_ctl->setPollInterval(50);
    m_win = new MainWindow(m_ctl);
    m_win->resize(1440, 900);
    m_win->show();
    m_win->measurePage()->setFolder(m_tmp.filePath(QStringLiteral("data")));
    QVERIFY(m_win->startApi(0));
}

void GuiTestBaseline::cleanupTestCase() {
    m_win->close();                                 // as the user closes it (dialogs off): stops and disconnects
    QTest::qWait(200);
    delete m_win;
    delete m_ctl;
}

lr::api::Reply GuiTestBaseline::call(const QByteArray& method, const QString& path) {
    lr::api::Endpoint ep;
    ep.port = m_win->apiServer()->port();
    ep.token = m_win->apiServer()->token();
    auto f = std::async(std::launch::async, [=] { return lr::api::request(ep, method, path, QJsonValue(), 10000, "test"); });
    while (f.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    return f.get();
}

void GuiTestBaseline::windowControls() {
    QByteArray out = "== menus\n";
    QByteArray menuText;
    menus(m_win->menuBar()->actions(), &menuText, 0);
    // the golden holds the menus every platform has; the platform-only entries are checked here
    const QByteArray desktopIcon = "  Put an icon on the desktop\n  ----\n", repairUsb = "  ----\n  Repair USB drivers…\n";
    QCOMPARE(menuText.contains(desktopIcon), desktop::supported());
#if defined(Q_OS_WIN)
    QVERIFY(menuText.contains(repairUsb));
#else
    QVERIFY(!menuText.contains(repairUsb));
#endif
    out += menuText.replace(desktopIcon, "").replace(repairUsb, "");
    out += "== window before connecting\n";
    QByteArray before;
    inventory(m_win, &before);
    out += before;
    QSignalSpy connected(m_ctl, &Controller::connected);
    m_win->connectInstrument(true);
    QVERIFY(connected.wait(10000));
    for (const QString& area : pageAreas()) {
        Page* p = m_win->page(area);
        out += "== page " + area.toUtf8() + "\n";
        if (p) inventory(p, &out);
    }
    out += "== window connected (simulator)\n";
    QByteArray after;
    inventory(m_win, &after);
    out += after;
    out.replace(":" + QByteArray::number(m_win->apiServer()->port()), ":<port>");
    out.replace(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation).toUtf8(), "<config>");
    out.replace(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation).toUtf8(), "<config>");
    out.replace(m_tmp.path().toUtf8(), "<tmp>");
    out.replace(m_cfg.path().toUtf8(), "<config>");
#if defined(Q_OS_WIN)   // paths shown with native separators
    for (const QString& p : {QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation),
                             QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation), m_cfg.path()})
        out.replace(QDir::toNativeSeparators(p).toUtf8(), "<config>");
    out.replace(QDir::toNativeSeparators(m_tmp.path()).toUtf8(), "<tmp>");
    if (const QString home = QDir::homePath(); m_tmp.path().startsWith(home + '/'))   // (shown as ~\...)
        out.replace(QDir::toNativeSeparators("~" + m_tmp.path().mid(home.size())).toUtf8(), "<tmp>");
    {   // and the rest of such a path with '/'
        QString t = QString::fromUtf8(out);
        static const QRegularExpression path(QStringLiteral("<(config|tmp)>[^\\s\"]*"));
        for (qsizetype i = 0; (i = t.indexOf(path, i)) >= 0;) {
            const QRegularExpressionMatch m = path.match(t, i);
            t.replace(i, m.capturedLength(), m.captured().replace(QLatin1Char('\\'), QLatin1Char('/')));
            i += m.capturedLength();
        }
        out = t.toUtf8();
    }
#endif
    BASELINE("gui/window.txt", out);
}

void GuiTestBaseline::apiInfo() {
    QJsonObject info = call("GET", "/info").json.toObject();
    QByteArray out = "endpoints:\n";
    for (const QJsonValue& e : info.value("endpoints").toArray()) out += "  " + e.toString().toUtf8() + "\n";
    out += "limits:\n" + pretty(info.value("limits"));
    info.remove("endpoints");
    info.remove("limits");
    out += "info shape:\n" + pretty(shape(info));
    out += "status shape:\n" + pretty(shape(call("GET", "/status").json));
    BASELINE("gui/api.txt", out);
}

void GuiTestBaseline::mcpTools() {
    QProcess mcp;
    mcp.start(QStringLiteral(MCP_PATH), {});
    QVERIFY(mcp.waitForStarted());
    auto rpc = [&](int id, const QString& method, const QJsonObject& params) {
        mcp.write(QJsonDocument(QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}})
                      .toJson(QJsonDocument::Compact) + "\n");
        QElapsedTimer t;
        t.start();
        while (!mcp.canReadLine() && t.elapsed() < 30000) QTest::qWait(10);
        return QJsonDocument::fromJson(mcp.readLine()).object();
    };
    rpc(1, "initialize", {{"protocolVersion", "2025-06-18"}, {"capabilities", QJsonObject{}},
                          {"clientInfo", QJsonObject{{"name", "test"}, {"version", "1"}}}});
    mcp.write(R"({"jsonrpc":"2.0","method":"notifications/initialized"})" "\n");
    const QJsonArray tools = rpc(2, "tools/list", {}).value("result").toObject().value("tools").toArray();
    QVERIFY(!tools.isEmpty());
    BASELINE("gui/mcp-tools.json", pretty(tools));
    mcp.closeWriteChannel();
    if (!mcp.waitForFinished(5000)) mcp.kill();
}

QTEST_MAIN(GuiTestBaseline)
#include "gui_test_baseline.moc"
