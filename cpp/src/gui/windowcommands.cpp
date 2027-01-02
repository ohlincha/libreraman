#include "windowcommands.h"
#include "spectrumbrowser.h"

#include <QAbstractButton>
#include <QPointer>
#include <QAbstractItemView>
#include <QAbstractSlider>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QRegularExpression>
#include <QSet>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTextDocumentFragment>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <cmath>
#include <optional>

#include "acquiredialogs.h"
#include "controller.h"
#include "focuswindow.h"
#include "instrumentmenu.h"
#include "mainwindow.h"
#include "page.h"
#include "plotwidget.h"

namespace lr::gui {
namespace {

QString u(const char* t) { return QString::fromUtf8(t); }
QJsonObject ok(QJsonObject o = {}) { o["ok"] = true; return o; }
QJsonObject no(const QString& why, const QStringList& choices = {}) {
    QJsonObject o{{"ok", false}, {"error", why}};
    if (!choices.isEmpty()) o["choices"] = QJsonArray::fromStringList(choices);
    return o;
}
QString plain(const QString& t) { return (Qt::mightBeRichText(t) ? QTextDocumentFragment::fromHtml(t).toPlainText() : t).trimmed(); }
QString caption(QString t) { return plain(t.remove(QRegularExpression("&(?!&)"))); }
QString slug(const QString& t) {
    QString s = caption(t).remove(QRegularExpression("['’]")).remove(QRegularExpression("(of )?S/N [0-9]\\S*")).normalized(QString::NormalizationForm_KD).toLower();
    s.replace(u("σ"), "sigma").replace(u("λ"), "wavelength").replace(u("→"), " to ").replace(u("+"), " plus ").replace(u("−"), " minus ");
    s.remove(QRegularExpression("[\\x{0300}-\\x{036f}]")).replace(QRegularExpression("[^a-z0-9]+"), "-").remove(QRegularExpression("^-+|-+$"));
    if (s.size() > 40) s = s.left(s.lastIndexOf('-', 40) > 8 ? s.lastIndexOf('-', 40) : 40);
    return s;
}
int choice(const QStringList& names, const QString& what) {   // the whole text first, then the only one that begins so
    for (int i = 0; i < names.size(); ++i) if (!names[i].compare(what, Qt::CaseInsensitive)) return i;
    int hit = -1, whole = -1, wholes = 0;   // whole: begins so and the text ends at a word ("NIST SRM 2242", not "... 2242a")
    bool many = false;
    for (int i = 0; i < names.size(); ++i)
        if (!what.isEmpty() && names[i].startsWith(what, Qt::CaseInsensitive)) {
            many = hit >= 0, hit = i;
            if (names[i].size() == what.size() || !names[i][what.size()].isLetterOrNumber()) whole = i, ++wholes;
        }
    return !many ? hit : wholes == 1 ? whole : -1;
}
bool number(QString t, double* v) {
    bool good = false;
    *v = t.replace(',', '.').toDouble(&good);
    return good && std::isfinite(*v);
}
// the caption beside or above a field
QString labelOf(const QWidget* w) {
    const QWidget* p = w->parentWidget();
    if (!p) return {};
    for (const QLabel* l : p->window()->findChildren<QLabel*>()) if (l->buddy() == w) return l->text();
    QLayout* in = nullptr;
    for (QLayout* l : p->findChildren<QLayout*>()) if (l->indexOf(const_cast<QWidget*>(w)) >= 0) in = l;
    int at = in ? in->indexOf(const_cast<QWidget*>(w)) : -1;
    QString after;                                      // "from [..] to [..]": the second field of a caption
    while (in) {
        if (auto* f = qobject_cast<QFormLayout*>(in)) {
            int row = -1;
            QFormLayout::ItemRole role;
            f->getItemPosition(at, &row, &role);
            if (auto* i = row >= 0 ? f->itemAt(row, QFormLayout::LabelRole) : nullptr) if (auto* l = qobject_cast<QLabel*>(i->widget())) return l->text() + after;
        } else
            for (int k = at - 1; k >= 0; --k) {
                QWidget* x = in->itemAt(k)->widget();
                if (auto* l = qobject_cast<QLabel*>(x); l && !slug(l->text()).isEmpty()) return l->text() + after;
                if (auto* b = qobject_cast<QAbstractButton*>(x); b && b->isCheckable() && !slug(b->text()).isEmpty()) return b->text() + after;
                if (x && !qobject_cast<QLabel*>(x)) after = u(" second value");
            }
        auto* up = qobject_cast<QLayout*>(in->parent());
        at = up ? up->indexOf(in) : -1;
        in = at >= 0 ? up : nullptr;
    }
    return {};
}
bool isControl(const QWidget* w) {
    if (!(qobject_cast<const QAbstractButton*>(w) || qobject_cast<const QComboBox*>(w) || qobject_cast<const QAbstractSpinBox*>(w) ||
          qobject_cast<const QLineEdit*>(w) || qobject_cast<const QPlainTextEdit*>(w) || qobject_cast<const QTextEdit*>(w) ||
          qobject_cast<const QAbstractSlider*>(w) || qobject_cast<const QTabBar*>(w) || qobject_cast<const QAbstractItemView*>(w) ||
          qobject_cast<const PlotWidget*>(w) || (qobject_cast<const QGroupBox*>(w) && static_cast<const QGroupBox*>(w)->isCheckable())))
        return false;
    if (w->objectName().startsWith("qt_") && !qobject_cast<const QTabBar*>(w)) return false;   // the parts Qt makes itself
    if (w->window()->windowType() == Qt::Popup) return false;   // the open list of a box
    if (w->inherits("QLineEditIconButton") || qobject_cast<const QScrollBar*>(w) || qobject_cast<const QHeaderView*>(w)) return false;
    for (const QWidget* p = w->parentWidget(); p; p = p->parentWidget()) {
        if (qobject_cast<const QComboBox*>(p) || qobject_cast<const QAbstractSpinBox*>(p) || qobject_cast<const QHeaderView*>(p) ||
            qobject_cast<const QFileDialog*>(p) || qobject_cast<const QMessageBox*>(p) || qobject_cast<const QInputDialog*>(p)) return false;
        if (qobject_cast<const QAbstractButton*>(w) && (qobject_cast<const QTabBar*>(p) || (qobject_cast<const QAbstractItemView*>(p) && w->parentWidget() == p))) return false;
        if (p->isWindow()) break;
    }
    return true;
}
// what the control is called in the window; *made: not by its own caption, a name nobody would guess (uncovered() reports it)
QString own(const QWidget* w, bool* made = nullptr) {
    QString t;
    if (auto* b = qobject_cast<const QAbstractButton*>(w)) t = slug(b->text());
    else if (auto* g = qobject_cast<const QGroupBox*>(w)) t = slug(g->title());
    if (t.isEmpty()) t = slug(w->accessibleName());
    if (t.isEmpty() && !qobject_cast<const QAbstractButton*>(w)) { const QString l = labelOf(w); t = slug(l); if (made && l.endsWith(" second value")) *made = true; }
    if (made && t.isEmpty()) *made = true;
    if (t.isEmpty() && !w->objectName().startsWith("qt_")) t = slug(QString(w->objectName()).replace(QRegularExpression("([a-z])([A-Z])"), "\\1-\\2"));
    if (t.isEmpty()) if (auto* e = qobject_cast<const QLineEdit*>(w)) t = slug(e->placeholderText());
    if (t.isEmpty()) t = slug(caption(w->toolTip()).section(QRegularExpression("[.:;,(\\n]"), 0, 0));
    if (t.isEmpty()) t = qobject_cast<const PlotWidget*>(w) ? "plot" : qobject_cast<const QTabBar*>(w) ? "tab" : qobject_cast<const QAbstractItemView*>(w) ? "table"
                       : qobject_cast<const QTextEdit*>(w) || qobject_cast<const QPlainTextEdit*>(w) ? "text" : qobject_cast<const QComboBox*>(w) ? "choice" : qobject_cast<const QAbstractSpinBox*>(w) ? "number" : qobject_cast<const QAbstractButton*>(w) ? "switch" : QString();
    return t;
}
QStringList columns(const QAbstractItemModel* m) {
    QStringList c;
    for (int i = 0; i < m->columnCount(); ++i) c << caption(m->headerData(i, Qt::Horizontal).toString()).simplified();
    return c;
}
const QStringList kGeneral{"commands", "state", "page", "open", "answer", "wait", "picture", "simulator", "quit"};
const QStringList kHelp{
    "commands [TEXT]: all commands of the window (or those with TEXT in the name), with their values and choices",
    "state: page shown, instrument, measurement, open question, latest log lines",
    "page NAME: shows a page",
    "open FILE... [--laser-nm N]: opens files (File > Open); --laser-nm: the laser line for files with absolute x values that do not give it",
    "answer CHOICE | FILE | TEXT | close: answers the open question or dialog",
    "wait [SECONDS]: answers when nothing is being measured (at most SECONDS, 60 without)",
    "picture FILE.png [--replace]: picture of the window or of the dialog that is open",
    "simulator on|off: the instrument menu: Simulator, or the instrument chosen last",
    "quit: closes the program"};
}  // namespace

WindowCommands::WindowCommands(MainWindow* w) : QObject(w), m_w(w), m_timer(new QTimer(this)) {
    m_timer->setInterval(15);
    connect(m_timer, &QTimer::timeout, this, &WindowCommands::watch);
    w->controller()->setStartGuard([this] { return m_running && m_permission ? m_permission() : QString(); });
}

QString WindowCommands::path(const QString& p) const { return QDir::cleanPath(QDir(m_cwd.isEmpty() ? QDir::currentPath() : m_cwd).absoluteFilePath(p)); }

QList<QObject*> WindowCommands::controls() {
    QList<QObject*> out;
    const std::function<void(QMenu*)> menu = [&](QMenu* m) {
        for (QAction* a : m->actions()) { if (a->menu()) menu(a->menu()); else if (!a->isSeparator()) out << a; }
    };
    for (QAction* a : m_w->menuBar()->actions()) if (a->menu()) menu(a->menu());
    QWidgetList tops{m_w};
    for (QWidget* t : QApplication::topLevelWidgets()) if (t != m_w && !qobject_cast<QMenu*>(t) && t->isVisible()) tops << t;
    for (QWidget* t : m_w->findChildren<QWidget*>()) if (t->isWindow() && !tops.contains(t) && !qobject_cast<QMenu*>(t)) tops << t;
    QSet<QWidget*> seen;
    for (QWidget* t : tops)
        for (QWidget* w : t->findChildren<QWidget*>()) {
            if (seen.contains(w) || w->window() != t) continue;
            seen << w;
            if (isControl(w)) out << w;
            if (w->objectName().startsWith("qt_")) continue;   // (the menu bar's own "more" button)
            if (auto* b = qobject_cast<QToolButton*>(w); b && b->menu()) menu(b->menu());
            else if (auto* q = qobject_cast<QPushButton*>(w); q && q->menu()) menu(q->menu());
        }
    return out;
}

void WindowCommands::bind() {
    const QList<QObject*> all = controls();
    QSet<QString> used(kGeneral.cbegin(), kGeneral.cend());
    for (QObject* o : all) used << o->property("command").toString();
    QMap<QString, QList<QObject*>> fresh;               // same short name: told apart by the box or tab they are in
    const auto pageOf = [this](const QWidget* w) {
        if (w->window() != m_w) return slug(w->window()->windowTitle().isEmpty() ? QString::fromLatin1(w->window()->metaObject()->className()).section(':', -1) : w->window()->windowTitle().remove(QString::fromUtf8(" – LibreRaman")));
        for (const QString& a : pageAreas()) if (const QWidget* p = m_w->page(a); p && (p == w || p->isAncestorOf(w))) return slug(a);
        return u("window");
    };
    for (QObject* o : all) {
        if (!o->property("command").toString().isEmpty()) continue;
        QString n;
        if (auto* a = qobject_cast<QAction*>(o)) {
            n = slug(a->text());
            for (QObject* m = a->parent(); m; m = m->parent()) {
                if (auto* mm = qobject_cast<QMenu*>(m); mm && !slug(mm->title()).isEmpty()) n = slug(mm->title()) + '.' + n;
                else if (auto* b = qobject_cast<QWidget*>(m); b && !mm) {
                    const QString c = b->property("command").toString();
                    if (isControl(b)) n = (c.isEmpty() ? pageOf(b) + '.' + own(b) : c) + '.' + n;
                    else if (!n.contains('.')) n = pageOf(b) + '.' + n;
                    break;
                }
            }
        } else {
            auto* w = static_cast<QWidget*>(o);
            bool made = false;
            const QString t = own(w, &made);
            if (made) w->setProperty("commandMade", true);
            if (t.isEmpty()) continue;                  // uncovered() reports it
            n = pageOf(w) + '.' + t;
        }
        fresh[n] << o;
    }
    for (auto it = fresh.cbegin(); it != fresh.cend(); ++it)
        for (QObject* o : it.value()) {
            QString n = it.key();
            if (it.value().size() > 1 || used.contains(n))
                if (auto* w = qobject_cast<QWidget*>(o)) {
                    QString box;
                    for (QWidget *c = w, *p = w->parentWidget(); p && box.isEmpty() && !c->isWindow(); c = p, p = p->parentWidget()) {
                        if (auto* g = qobject_cast<QGroupBox*>(p)) box = slug(g->title());
                        else if (auto* s = qobject_cast<QStackedWidget*>(p))
                            if (auto* t = qobject_cast<QTabWidget*>(s->parentWidget())) box = slug(t->tabText(t->indexOf(c)));
                    }
                    if (box.isEmpty() && !w->objectName().startsWith("qt_")) box = slug(w->objectName());
                    if (box.isEmpty()) box = slug(caption(w->toolTip()).section(QRegularExpression("[.:;,(\\n]"), 0, 0));
                    w->setProperty("commandMade", true);
                    if (!box.isEmpty()) n = n.section('.', 0, 0) + '.' + box + '.' + n.section('.', 1);
                }
            const QString base = n;
            if (used.contains(n)) o->setProperty("commandMade", true);
            for (int k = 2; used.contains(n); ++k) n = base + '-' + QString::number(k);
            used << n;
            o->setProperty("command", n);
        }
}

QObject* WindowCommands::find(const QString& name) {
    QObject* hit = nullptr;
    for (QObject* o : controls()) if (o->property("command").toString() == name) hit = o;
    return hit;
}
QStringList WindowCommands::names() {
    bind();
    QStringList n;
    for (QObject* o : controls()) if (const QString c = o->property("command").toString(); !c.isEmpty()) n << c;
    n.sort();
    return kGeneral + n;
}
QStringList WindowCommands::uncovered() {
    bind();
    QStringList out;
    QSet<QString> seen;
    for (QObject* o : controls()) {
        const QString c = o->property("command").toString();
        if (c.isEmpty()) {
            auto* w = qobject_cast<QWidget*>(o);
            out << QString::fromLatin1(o->metaObject()->className()) + " without command in " + (w && w->parentWidget() ? QString::fromLatin1(w->parentWidget()->metaObject()->className()) + ' ' + w->window()->windowTitle() : QString());
        } else if (seen.contains(c)) out << "two controls: " + c;
        else if (o->property("commandMade").toBool()) {
            auto* w = qobject_cast<QWidget*>(o);
            out << "give it a name with setCommand(): " + c + " (" + o->metaObject()->className() + (w && w->parentWidget() ? QString(" in ") + w->parentWidget()->metaObject()->className() + ' ' + w->window()->windowTitle() + ", " + caption(w->toolTip()).left(50) + ", " + caption(labelOf(w)) : QString()) + ')';
        }
        seen << c;
        if (describe(o).value("kind").toString().isEmpty()) out << "cannot be used: " + c;
    }
    return out;
}

// what a control is, its value with unit, limits and choices
QJsonObject WindowCommands::describe(QObject* o) const {
    QJsonObject d{{"command", o->property("command").toString()}};
    const auto lines = [](const QStringList& l) { return QJsonArray::fromStringList(l); };
    if (auto* a = qobject_cast<QAction*>(o)) {
        d["text"] = caption(a->text());
        d["kind"] = a->isCheckable() ? "on|off" : "press";
        if (a->isCheckable()) d["value"] = a->isChecked() ? "on" : "off";
        d["available"] = a->isEnabled() && a->isVisible();
        return d;
    }
    auto* w = static_cast<QWidget*>(o);
    d["available"] = refusal(o).isEmpty();
    if (const QString l = caption(labelOf(w)); !l.isEmpty()) d["label"] = l;
    if (const QString t = plain(w->toolTip()); !t.isEmpty()) d["help"] = t;
    if (auto* b = qobject_cast<QAbstractButton*>(w)) {
        d["text"] = caption(b->text());
        d["kind"] = b->isCheckable() ? "on|off" : "press";
        if (b->isCheckable()) d["value"] = b->isChecked() ? "on" : "off";
    } else if (auto* g = qobject_cast<QGroupBox*>(w)) d["kind"] = "on|off", d["value"] = g->isChecked() ? "on" : "off";
    else if (auto* c = qobject_cast<QComboBox*>(w)) {
        QStringList l;
        for (int i = 0; i < c->count(); ++i) l << c->itemText(i);
        d["kind"] = c->isEditable() ? "choice or text" : "choice", d["value"] = c->currentText(), d["choices"] = lines(l);
    } else if (auto* s = qobject_cast<QDoubleSpinBox*>(w))
        d["kind"] = "number", d["value"] = s->value(), d["minimum"] = s->minimum(), d["maximum"] = s->maximum(), d["decimals"] = s->decimals(), d["unit"] = s->suffix().trimmed(), d["shown"] = s->text();
    else if (auto* i = qobject_cast<QSpinBox*>(w))
        d["kind"] = "number", d["value"] = i->value(), d["minimum"] = i->minimum(), d["maximum"] = i->maximum(), d["decimals"] = 0, d["unit"] = i->suffix().trimmed(), d["shown"] = i->text();
    else if (auto* dt = qobject_cast<QDateTimeEdit*>(w)) d["kind"] = "time", d["value"] = dt->dateTime().toString(Qt::ISODate);
    else if (auto* sl = qobject_cast<QAbstractSlider*>(w)) d["kind"] = "number", d["value"] = sl->value(), d["minimum"] = sl->minimum(), d["maximum"] = sl->maximum(), d["decimals"] = 0;
    else if (auto* e = qobject_cast<QLineEdit*>(w)) d["kind"] = e->isReadOnly() ? "shows text" : "text", d["value"] = e->echoMode() == QLineEdit::Normal ? e->text() : QString();
    else if (auto* p = qobject_cast<QPlainTextEdit*>(w)) d["kind"] = p->isReadOnly() ? "shows text" : "text", d["value"] = p->toPlainText().right(20000);
    else if (auto* x = qobject_cast<QTextEdit*>(w)) d["kind"] = x->isReadOnly() ? "shows text" : "text", d["value"] = x->toPlainText().right(20000);
    else if (auto* t = qobject_cast<QTabBar*>(w)) {
        QStringList l;
        for (int k = 0; k < t->count(); ++k) l << caption(t->tabText(k));
        d["kind"] = "choice", d["value"] = l.value(t->currentIndex()), d["choices"] = lines(l);
    } else if (auto* v = qobject_cast<QAbstractItemView*>(w)) {
        d["kind"] = "table", d["rows"] = v->model() ? v->model()->rowCount() : 0;
        d["choices"] = lines({"(nothing): the rows", "select ROW...", "open ROW", "check ROW on|off", "set ROW COLUMN TEXT", "menu ROW"});
    } else if (auto* pl = qobject_cast<PlotWidget*>(w)) {
        d["kind"] = "plot", d["x_axis"] = plain(pl->label(Axis::Bottom)), d["y_axis"] = plain(pl->label(Axis::Left));
        d["x_from"] = pl->xRange().lo, d["x_to"] = pl->xRange().hi, d["y_from"] = pl->yRange().lo, d["y_to"] = pl->yRange().hi;
        d["choices"] = lines({"zoom FROM TO", "height FROM TO", "all", "click X [Y]", "menu X [Y]", "save FILE.png|FILE.svg [--replace]"});
    }
    return d;
}

QString WindowCommands::refusal(QObject* o) const {
    if (auto* a = qobject_cast<QAction*>(o)) return a->isEnabled() && a->isVisible() ? QString() : u("Not available now.");
    auto* w = static_cast<QWidget*>(o);
    for (QWidget* p = w; p && !p->isWindow(); p = p->parentWidget()) {
        auto* s = qobject_cast<QStackedWidget*>(p->parentWidget());
        bool page = s && qobject_cast<QTabWidget*>(s->parentWidget());
        for (const QString& a : pageAreas()) page = page || m_w->page(a) == p;
        if (!page && p->isHidden()) return u("Not shown now: another setting or page part hides it.");
    }
    if (!w->isEnabled() && !qobject_cast<QAbstractItemView*>(w)) return u("Not available now.") + (w->toolTip().isEmpty() ? QString() : ' ' + plain(w->toolTip()));
    return {};
}
void WindowCommands::show(QWidget* w) {
    const QStringList areas = pageAreas();
    for (int i = 0; i < areas.size(); ++i) if (QWidget* p = m_w->page(areas[i]); p && p->isAncestorOf(w) && m_w->currentArea() != i) m_w->showArea(i);
    for (QWidget *c = w, *p = w->parentWidget(); p && !c->isWindow(); c = p, p = p->parentWidget())
        if (auto* s = qobject_cast<QStackedWidget*>(p)) if (auto* t = qobject_cast<QTabWidget*>(s->parentWidget())) t->setCurrentWidget(c);
}

QJsonObject WindowCommands::state() {
    QJsonObject s;
    s["page"] = pageAreas().value(m_w->currentArea());
    QJsonArray p;
    for (const QString& a : pageAreas()) p << a;
    s["pages"] = p;
    const Controller* c = m_w->controller();
    s["instrument"] = m_w->instrumentText();
    s["simulator"] = c->simulated() && c->instrument();
    s["measuring"] = c->isMeasuring(), s["series_running"] = c->isSeriesRunning(), s["paused"] = c->isPaused();
    s["measuring_from_outside"] = !m_permission || m_permission().isEmpty() ? u("allowed") : m_permission();
    const QStringList log = m_w->logView()->toPlainText().split('\n', Qt::SkipEmptyParts);
    s["log"] = QJsonArray::fromStringList(log.mid(qMax<qsizetype>(0, log.size() - 5)));
    if (const QJsonObject q = question(); !q.isEmpty()) s["question"] = q;
    return s;
}

QJsonObject WindowCommands::question() const {
    if (auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
        QStringList l;
        for (QAction* a : m->actions()) if (!a->isSeparator() && a->isEnabled()) l << caption(a->text());
        return {{"title", "Menu"}, {"choices", QJsonArray::fromStringList(l << "close")}};
    }
    QWidget* w = QApplication::activeModalWidget();
    if (!w) return {};
    QJsonObject q{{"title", w->windowTitle()}};
    QStringList l;
    if (auto* m = qobject_cast<QMessageBox*>(w)) {
        q["text"] = plain(m->text() + (m->informativeText().isEmpty() ? QString() : "<br>" + m->informativeText()));
        for (QAbstractButton* b : m->buttons()) l << caption(b->text());
    } else if (auto* f = qobject_cast<QFileDialog*>(w)) {
        q["text"] = f->fileMode() == QFileDialog::Directory ? u("Which folder?") : u("Which file?");
        l << (f->fileMode() == QFileDialog::Directory ? u("FOLDER") : f->nameFilters().join("; ")) << "close";
    } else if (auto* i = qobject_cast<QInputDialog*>(w)) {
        q["text"] = plain(i->labelText());
        l = i->comboBoxItems().isEmpty() ? QStringList{"TEXT"} : i->comboBoxItems();
        l << "close";
    } else {
        for (QWidget* c : w->findChildren<QWidget*>()) if (isControl(c) && !c->property("command").toString().isEmpty()) l << c->property("command").toString();
        l << "close";
    }
    q["choices"] = QJsonArray::fromStringList(l);
    return q;
}

QJsonObject WindowCommands::answer(const QString& a) {
    const auto choices = [this] { QStringList l; for (const auto& v : question()["choices"].toArray()) l << v.toString(); return l; };
    if (auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
        if (a == "close") { m->close(); return {}; }
        QList<QAction*> acts;
        QStringList l;
        for (QAction* x : m->actions()) if (!x->isSeparator() && x->isEnabled()) acts << x, l << caption(x->text());
        const int k = choice(l, a);
        if (k < 0) return no(u("Which entry?"), l << "close");
        m->setActiveAction(acts[k]);
        if (acts[k]->menu()) return {};
        QPointer<QMenu> menu = m;
        QTimer::singleShot(0, m, [menu] { QKeyEvent e(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier); if (menu) QApplication::sendEvent(menu, &e); });
        m_answered = m;
        return {};
    }
    QWidget* w = QApplication::activeModalWidget();
    if (!w) return no(u("No question is open."), {"state"});
    const auto closing = [this, w](std::function<void()> f) { m_answered = w; QTimer::singleShot(0, w, std::move(f)); };
    if (auto* m = qobject_cast<QMessageBox*>(w)) {
        QStringList l;
        for (QAbstractButton* b : m->buttons()) l << caption(b->text());
        const int k = choice(l, a);
        if (k < 0) return no(u("Which answer?"), l);
        closing([b = m->buttons().at(k)] { b->click(); });
        return {};
    }
    if (a == "close") { closing([w] { w->close(); }); return {}; }
    if (auto* f = qobject_cast<QFileDialog*>(w)) {
        QStringList files;
        for (const QString& p : a.split('\n', Qt::SkipEmptyParts)) files << path(p);
        const bool folder = f->fileMode() == QFileDialog::Directory, save = f->acceptMode() == QFileDialog::AcceptSave;
        if (files.isEmpty()) return no(folder ? u("Which folder?") : u("Which file?"), choices());
        for (const QString& p : files) {
            const QFileInfo i(p);
            if (!save && !i.exists()) return no((folder ? u("No such folder: ") : u("No such file: ")) + p, choices());
            if (folder != i.isDir() && i.exists()) return no((folder ? u("Not a folder: ") : u("This is a folder: ")) + p, choices());
            if (save && i.suffix().isEmpty()) return no(u("Give the file name with its ending: ") + p, choices());
            if (save && i.exists() && !m_replace) return no(p + u(" exists. Replace it?"), {"the same with --replace", "another file"});
            if (folder && !m_replace && f->windowTitle().contains(QRegularExpression("export|sav", QRegularExpression::CaseInsensitiveOption)) && !QDir(p).isEmpty())
                return no(p + u(" is not empty. Files with the same names are replaced."), {"the same with --replace", "another folder"});
        }
        closing([f, files, save] {
            f->setOption(QFileDialog::DontConfirmOverwrite, true);
            f->setDirectory(QFileInfo(files[0]).absolutePath());
            if (save) for (const QString& n : f->nameFilters()) if (n.contains("*." + QFileInfo(files[0]).suffix(), Qt::CaseInsensitive)) { f->selectNameFilter(n); break; }
            QStringList quoted;
            for (const QString& p : files) quoted << '"' + p + '"';
            if (auto* e = f->findChild<QLineEdit*>("fileNameEdit")) e->setText(files.size() > 1 ? quoted.join(' ') : files[0]);
            QMetaObject::invokeMethod(f, "accept");
        });
        return {};
    }
    if (auto* i = qobject_cast<QInputDialog*>(w)) {
        QString t = a;
        if (QStringList l = i->comboBoxItems(); !l.isEmpty()) { const int k = choice(l, a); if (k < 0) return no(u("Which one?"), l << "close"); t = l[k]; }
        closing([i, t] { i->setTextValue(t); i->accept(); });
        return {};
    }
    for (auto* b : w->findChildren<QAbstractButton*>()) if (isControl(b) && !b->isCheckable() && b->isVisible() && b->isEnabled() && !caption(b->text()).compare(a, Qt::CaseInsensitive)) { closing([b] { b->click(); }); return {}; }
    return no(u("Which answer?"), choices());
}

// sets a control; what may open a question or take time goes into *later. An answer means: nothing was done, or only told.
QJsonObject WindowCommands::use(QObject* o, QStringList args, std::function<void()>* later) {
    const QString name = o->property("command").toString();
    QJsonObject d = describe(o);
    const QString kind = d["kind"].toString();
    const bool telling = args.isEmpty() && kind != "press";
    if (telling && kind != "table") return ok(d);
    if (const QString why = refusal(o); !why.isEmpty() && !telling) return no(why);
    auto* action = qobject_cast<QAction*>(o);
    auto* w = qobject_cast<QWidget*>(o);
    if (action && action == m_w->remoteControlAction() && args.value(0) == "on")
        return no(u("Only at the instrument: Instrument > Allow remote measurements."));
    if (action && action == m_w->apiAction() && args.value(0) == "off") return no(u("Only in the window: it would end this connection."));
    // repeated measurements start the laser again later, connecting and shutting down concern the instrument itself
    const bool needs = action == m_w->shutDownAction() || (w && kind == "press" && (qobject_cast<RepeatDialog*>(w->window()) || qobject_cast<SnrDialog*>(w->window()) || w->objectName() == "connectBtn"));
    if (needs && action == nullptr ? true : action && action == m_w->shutDownAction())
        if (const QString why = m_permission ? m_permission() : QString(); !why.isEmpty()) return no(why);
    if (w && !telling) show(w);
    const QString text = args.join(' ');
    if (kind == "press") {
        if (!args.isEmpty()) return no(u("No arguments here. An answer to its question: --answer CHOICE"), {name});
        *later = [o = QPointer<QObject>(o)] { if (auto* a = qobject_cast<QAction*>(o)) a->trigger(); else if (auto* b = qobject_cast<QAbstractButton*>(o)) b->click(); };
        return {};
    }
    if (kind == "on|off") {
        if (text != "on" && text != "off") return no(u("On or off?"), {"on", "off"});
        if (d["value"] == text) return ok(d);
        *later = [o = QPointer<QObject>(o), on = text == "on"] {
            if (auto* a = qobject_cast<QAction*>(o)) a->trigger();
            else if (auto* b = qobject_cast<QAbstractButton*>(o)) b->click();
            else if (auto* g = qobject_cast<QGroupBox*>(o)) g->setChecked(on);
        };
        return {};
    }
    if (auto* c = qobject_cast<QComboBox*>(w)) {
        QStringList l;
        for (int i = 0; i < c->count(); ++i) l << c->itemText(i);
        const int k = choice(l, text);
        if (k < 0 && !c->isEditable()) return no(u("Which one?"), l);
        *later = [c = QPointer<QComboBox>(c), k, text] { if (k >= 0) { c->setCurrentIndex(k); if (c) emit c->activated(k); } else { c->setEditText(text); if (c->lineEdit()) emit c->lineEdit()->editingFinished(); } };
        return {};
    }
    if (kind == "number") {
        double v = 0;
        const double lo = d["minimum"].toDouble(), hi = d["maximum"].toDouble();
        if (args.size() != 1 || !number(args[0], &v) || v < lo || v > hi || (!d["decimals"].toInt() && v != std::floor(v)))
            return no(u("Give one number from %1 to %2%3.").arg(lo).arg(hi).arg(d["unit"].toString().isEmpty() ? QString() : ' ' + d["unit"].toString()));
        *later = [w = QPointer<QWidget>(w), v] {
            if (auto* s = qobject_cast<QDoubleSpinBox*>(w)) s->setValue(v);
            else if (auto* i = qobject_cast<QSpinBox*>(w)) i->setValue(int(v));
            else if (auto* l = qobject_cast<QAbstractSlider*>(w)) l->setValue(int(v));
            if (auto* b = qobject_cast<QAbstractSpinBox*>(w)) emit b->editingFinished();
        };
        return {};
    }
    if (auto* dt = qobject_cast<QDateTimeEdit*>(w)) {
        const QDateTime t = QDateTime::fromString(text, Qt::ISODate);
        if (!t.isValid()) return no(u("Which date and time? 2026-01-31T14:30:00"));
        *later = [dt = QPointer<QDateTimeEdit>(dt), t] { dt->setDateTime(t); };
        return {};
    }
    if (kind == "shows text") return no(u("This text cannot be changed."), {name});
    if (kind == "text") {
        *later = [w = QPointer<QWidget>(w), text] {
            if (auto* e = qobject_cast<QLineEdit*>(w)) { e->setText(text); emit e->textEdited(text); emit e->editingFinished(); }
            else if (auto* p = qobject_cast<QPlainTextEdit*>(w)) p->setPlainText(text);
            else if (auto* x = qobject_cast<QTextEdit*>(w)) x->setPlainText(text);
        };
        return {};
    }
    if (auto* t = qobject_cast<QTabBar*>(w)) {
        QStringList l;
        for (int i = 0; i < t->count(); ++i) l << caption(t->tabText(i));
        const int k = choice(l, text);
        if (k < 0) return no(u("Which one?"), l);
        *later = [t = QPointer<QTabBar>(t), k] { t->setCurrentIndex(k); };
        return {};
    }
    if (auto* v = qobject_cast<QAbstractItemView*>(w)) {
        QAbstractItemModel* m = v->model();
        auto* list = qobject_cast<QListView*>(v);
        const int firstColumn = list ? list->modelColumn() : 0;
        if (args.isEmpty()) {
            QJsonArray rows;
            for (int r = 0; r < qMin(m->rowCount(), 2000); ++r) {
                QJsonArray cells;
                for (int c = 0; c < m->columnCount(); ++c) {
                    QString t = m->index(r, c).data().toString();
                    if (QWidget* x = t.isEmpty() ? v->indexWidget(m->index(r, c)) : nullptr) if (auto* q = qobject_cast<QLabel*>(x)) t = plain(q->text());
                    cells << t;
                }
                QJsonObject row{{"row", r + 1}, {"cells", cells}, {"selected", v->selectionModel() && v->selectionModel()->isSelected(m->index(r, firstColumn))}};
                if (const QVariant c = m->index(r, 0).data(Qt::CheckStateRole); c.isValid()) row["checked"] = c.toInt() == Qt::Checked;
                if (list ? list->isRowHidden(r) : false) row["hidden"] = true;
                rows << row;
            }
            d["columns"] = QJsonArray::fromStringList(columns(m)), d["table"] = rows;
            return ok(d);
        }
        QList<int> rows;
        for (const QString& t : args.mid(1)) { bool good = false; const int r = t.toInt(&good); if (!good) break; rows << r - 1; }
        const QString verb = args[0];
        if (!QStringList{"select", "open", "check", "set", "menu"}.contains(verb)) return no(u("What with the table?"), {"select ROW...", "open ROW", "check ROW on|off", "set ROW COLUMN TEXT", "menu ROW"});
        if (rows.isEmpty() && verb != "select") return no(u("Which row? 1 to %1.").arg(m->rowCount()));
        for (int r : rows.mid(0, verb == "set" ? 1 : -1)) if (r < 0 || r >= m->rowCount()) return no(u("No row %1. There are %2.").arg(r + 1).arg(m->rowCount()));
        const QModelIndex at = rows.isEmpty() ? QModelIndex() : m->index(rows[0], firstColumn);
        if (verb == "select") {
            if (rows.size() + 1 != args.size()) return no(u("Give row numbers."));
            *later = [v = QPointer<QAbstractItemView>(v), rows, m, firstColumn] {
                v->clearSelection();
                for (int r : rows) v->selectionModel()->select(m->index(r, firstColumn), QItemSelectionModel::Select | (v->selectionBehavior() == QAbstractItemView::SelectRows ? QItemSelectionModel::Rows : QItemSelectionModel::NoUpdate));
                if (!rows.isEmpty()) v->selectionModel()->setCurrentIndex(m->index(rows[0], firstColumn), QItemSelectionModel::NoUpdate);
            };
        } else if (verb == "open") *later = [v = QPointer<QAbstractItemView>(v), at] { v->setCurrentIndex(at); emit v->clicked(at); if (v) emit v->doubleClicked(at); };
        else if (verb == "check") {
            if (args.size() != 3 || (args[2] != "on" && args[2] != "off")) return no(u("On or off?"), {"on", "off"});
            if (!(m->flags(m->index(rows[0], 0)) & Qt::ItemIsUserCheckable)) return no(u("This row has no box to tick."));
            *later = [m, r = rows[0], on = args[2] == "on"] { m->setData(m->index(r, 0), on ? Qt::Checked : Qt::Unchecked, Qt::CheckStateRole); };
        } else if (verb == "set") {
            const QStringList cols = columns(m);
            const int c = m->columnCount() == 1 ? 0 : qMax(choice(cols, args.value(2)), args.value(2).toInt() - 1);
            if (c < 0 || c >= m->columnCount() || args.size() < 4) return no(u("Which column, which text?"), cols);
            const QModelIndex cell = m->index(rows[0], c);
            if (!(m->flags(cell) & Qt::ItemIsEditable) || v->editTriggers() == QAbstractItemView::NoEditTriggers) return no(u("This cell cannot be changed."));
            *later = [m, cell, t = args.mid(3).join(' ')] { m->setData(cell, t); };
        } else {
            if (v->contextMenuPolicy() != Qt::CustomContextMenu) return no(u("No menu here."));
            *later = [v = QPointer<QAbstractItemView>(v), at] { v->setCurrentIndex(at); v->scrollTo(at); emit v->customContextMenuRequested(v->visualRect(at).center()); };
        }
        return {};
    }
    auto* p = static_cast<PlotWidget*>(w);
    double x = 0, y = 0;
    const bool two = args.size() == 3 && number(args[1], &x) && number(args[2], &y), one = args.size() == 2 && number(args[1], &x);
    if ((args[0] == "zoom" || args[0] == "height") && two && x < y) {
        *later = [p = QPointer<PlotWidget>(p), x, y, z = args[0] == "zoom"] { if (z) p->setXRange(x, y); else p->setAutoY(false), p->setYRange(x, y); };
    } else if (args[0] == "all" && args.size() == 1) *later = [p = QPointer<PlotWidget>(p)] { p->autoRange(); };
    else if ((args[0] == "click" || args[0] == "menu") && (one || two)) {
        const QPointF at(x, two ? y : (p->yRange().lo + p->yRange().hi) / 2);
        *later = [p = QPointer<PlotWidget>(p), at, click = args[0] == "click"] { if (click) emit p->clicked(at, Qt::LeftButton, Qt::NoModifier); else emit p->rightClicked(at, p->mapToGlobal(p->mapFromData(at).toPoint())); };
    } else if (args[0] == "save" && args.size() == 2) {
        const QString f = path(args[1]);
        const bool svg = f.endsWith(".svg", Qt::CaseInsensitive);
        if (!svg && !f.endsWith(".png", Qt::CaseInsensitive)) return no(u("Give a name ending in .png or .svg."));
        if (QFileInfo::exists(f) && !m_replace) return no(f + u(" exists. Replace it?"), {name + " save FILE --replace"});
        return (svg ? p->exportSvg(f) : p->exportPng(f)) ? ok({{"file", f}}) : no(u("Not saved: ") + f);
    } else return no(u("What with the plot? FROM is smaller than TO."), {"zoom FROM TO", "height FROM TO", "all", "click X [Y]", "menu X [Y]", "save FILE.png|FILE.svg [--replace]"});
    return {};
}

void WindowCommands::begin(std::function<void()> f) {
    m_running = true;
    const bool native = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);   // dialogs that can be answered from outside
    QTimer::singleShot(0, this, [this, f = std::move(f), native] {
        f();                                            // (returns when its dialogs are closed)
        m_running = false;
        if (!native) QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false);
    });
    m_timer->start();
}
void WindowCommands::finish(QJsonObject o) {
    m_timer->stop();
    if (!m_messages.isEmpty()) {
        o["message"] = m_messages.join('\n');
        if (m_messageBad) o["ok"] = false, o["error"] = m_messages.join('\n');
    }
    m_answers.clear(), m_messages.clear(), m_messageBad = false, m_replace = false;
    if (const Reply r = std::exchange(m_reply, nullptr)) r(o);
}
void WindowCommands::watch() {
    QWidget* w = QApplication::activePopupWidget() ? QApplication::activePopupWidget() : QApplication::activeModalWidget();
    if (w && w == m_answered) return;                   // closing
    m_answered = nullptr;
    if (w) {
        if (auto* m = qobject_cast<QMessageBox*>(w); m && m->buttons().size() == 1) {   // only told: into the answer
            m_messages << question()["text"].toString();
            m_messageBad = m_messageBad || m->icon() == QMessageBox::Warning || m->icon() == QMessageBox::Critical;
            m_answered = m;
            QTimer::singleShot(0, m, [m] { m->buttons().at(0)->click(); });
            return;
        }
        bind();
        if (!m_answers.isEmpty()) {
            const QJsonObject o = answer(m_answers.takeFirst());
            if (o.isEmpty()) return;
            if (qobject_cast<QFileDialog*>(w) || qobject_cast<QInputDialog*>(w)) QTimer::singleShot(0, w, [w] { w->close(); });   // the command is to be given again
            return finish(o);
        }
        QJsonObject o{{"ok", false}, {"error", u("A question is open. Answer it.")}, {"question", question()}, {"next", "answer CHOICE"}};
        o["choices"] = question()["choices"];
        return finish(o);
    }
    if (m_running) return;
    bind();
    if (QObject* o = find(m_name)) return finish(ok(describe(o)));
    finish(ok(state()));
}

void WindowCommands::run(const QJsonObject& q, const Reply& reply) {
    if (m_reply) return reply(no(u("Another command is at work."), {"state"}));
    bind();
    m_reply = reply;
    m_cwd = q["cwd"].toString(), m_name = q["command"].toString();
    QStringList args;
    const QJsonArray given = q["args"].toArray();
    for (int i = 0; i < given.size(); ++i) {
        const QString a = given[i].toVariant().toString();
        if (a == "--replace") m_replace = true;
        else if (a == "--answer") { if (i + 1 < given.size()) m_answers << given[++i].toVariant().toString(); else return finish(no(u("--answer: which answer?"))); }
        else args << a;
    }
    const QString text = args.join(' ');
    QWidget *modal = QApplication::activeModalWidget(), *popup = QApplication::activePopupWidget();
    if (m_name == "commands") {
        QJsonArray all;
        for (const QString& h : kHelp) if (text.isEmpty() || h.section(':', 0, 0).contains(text)) all << QJsonObject{{"command", h.section(' ', 0, 0).remove(':')}, {"help", h}};
        for (QObject* o : controls()) if (o->property("command").toString().contains(text)) { QJsonObject d = describe(o); if (d["kind"] == "shows text") d.remove("value"); all << d; }
        return finish(all.isEmpty() ? no(u("No command with ") + text.left(60)) : ok({{"commands", all}}));
    }
    if (m_name == "state") return finish(ok(state()));
    if (m_name == "wait") {
        double s = 60;
        if (!args.isEmpty() && (!number(args[0], &s) || s < 0 || s > 86400)) return finish(no(u("How many seconds?"), {"wait 60"}));
        auto* t = new QTimer(this);
        const auto until = QDateTime::currentDateTime().addMSecs(qint64(s * 1000));
        connect(t, &QTimer::timeout, this, [this, t, until, reply] {
            const bool busy = m_w->controller()->isBusy();
            if (busy && QDateTime::currentDateTime() < until) return;
            t->deleteLater();
            QJsonObject o = state();
            o["ok"] = !busy;
            if (busy) o["error"] = u("Still at work.");
            reply(o);
        });
        t->start(50);
        m_reply = nullptr;                              // other commands (stop, state) go on meanwhile
        return;
    }
    if (m_name == "picture") {
        const QString f = path(text);
        if (!f.endsWith(".png", Qt::CaseInsensitive)) return finish(no(u("Which file? FILE.png")));
        if (QFileInfo::exists(f) && !m_replace) return finish(no(f + u(" exists. Replace it?"), {"picture FILE.png --replace"}));
        return finish((modal ? modal : static_cast<QWidget*>(m_w))->grab().save(f) ? ok({{"file", f}}) : no(u("Not saved: ") + f));
    }
    if (m_name == "answer") {
        const QJsonObject o = answer(m_name == "answer" ? args.join('\n') : text);
        if (!o.isEmpty()) return finish(o);
        m_timer->start();
        return;
    }
    if (m_name == "quit") { finish(ok()); QTimer::singleShot(100, m_w, &QWidget::close); return; }
    QObject* o = nullptr;
    std::function<void()> later;
    std::optional<double> openLaser;                    // open --laser-nm: belongs to this one call
    if (m_name == "page") {
        const int k = choice(pageAreas(), text);
        if (k < 0) return finish(no(u("Which page?"), pageAreas()));
        if (!modal && !popup) { m_w->showArea(k); return finish(ok(state())); }
    } else if (m_name == "open") {
        // --laser-nm N: the laser line for files with absolute x values and none given (SPC); without it such a
        // file is refused with the reason instead of asking
        double laser = -1;
        for (int k = 0; k < args.size(); ++k)   // --laser-nm=532 as --laser-nm 532
            if (args[k].startsWith(u("--laser-nm="))) {
                const QString v = args[k].mid(11);
                args[k] = u("--laser-nm");
                args.insert(k + 1, v);
                break;
            }
        if (const int k = int(args.indexOf(u("--laser-nm"))); k >= 0) {
            bool okNum = false;
            laser = args.value(k + 1).toDouble(&okNum);
            if (!okNum || !(laser >= 200 && laser <= 1100)) return finish(no(u("Laser wavelength in nm (200-1100)?"), {"open FILE... --laser-nm 532"}));
            args.remove(k, 2);
        }
        if (args.isEmpty()) return finish(no(u("Which files?"), {"open FILE...", "open FILE... --laser-nm 532"}));
        openLaser = laser;                              // given to the window only when the open goes ahead (below)
        m_answers.prepend(args.join('\n')), args.clear();
        o = find("file.open");
    } else if (m_name == "simulator") {   // the instrument menu, as if chosen there
        if (text != "on" && text != "off") return finish(no(u("On or off?"), {"simulator on", "simulator off"}));
        auto* menu = static_cast<InstrumentMenu*>(m_w->findChild<QComboBox*>(u("instrumentMenu")));
        if (menu->simulator() == (text == "on")) return finish(ok(state()));
        if (const QString why = m_w->changeRefusal(); !why.isEmpty()) return finish(no(why));
        o = menu;
        args = QStringList{text == "on" ? u("Simulator") : menu->itemText(menu->findData(menu->kept()))};
    } else o = find(m_name);
    if (!o && m_name != "page") return finish(no(u("No command ") + (m_name.size() > 60 ? m_name.left(60) + u("…") : m_name) + u("."), names()));
    auto* w = qobject_cast<QWidget*>(o);
    if (popup || (modal && !(w && w->window() == modal))) {
        QJsonObject e = no(u("A question is open. Answer it first."));
        e["question"] = question(), e["choices"] = question()["choices"], e["next"] = "answer CHOICE";
        return finish(e);
    }
    const QJsonObject e = use(o, args, &later);
    if (!e.isEmpty()) return finish(e);
    if (openLaser)                                      // the laser answer holds for this open only, never a later one
        if (QPointer<SpectrumBrowser> b = m_w->findChild<SpectrumBrowser*>()) {
            b->setLaserForNextOpen(*openLaser);
            later = [later = std::move(later), b] {
                if (later) later();
                if (b) b->setLaserForNextOpen(0);
            };
        }
    emit m_w->controller()->log(u("From outside: ") + m_name + (text.isEmpty() || (w && qobject_cast<QLineEdit*>(w) && static_cast<QLineEdit*>(w)->echoMode() != QLineEdit::Normal) ? QString() : ' ' + text.left(80)));
    begin(std::move(later));
}

}  // namespace lr::gui
