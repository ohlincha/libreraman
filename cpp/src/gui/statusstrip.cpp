#include "statusstrip.h"

#include <QHBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QVBoxLayout>

#include "core/errors.h"

namespace lr::gui {

using theme::Tone;

// ============================================================================================ Tile
Tile::Tile(const QString& title, QWidget* parent) : QFrame(parent) {
    setObjectName(QStringLiteral("tile"));
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(12, 6, 12, 6);
    lay->setSpacing(0);
    const QString caption = QStringLiteral("color: rgba(255,255,255,0.85); font-size: 9pt;");
    m_head = new QLabel(title, this);
    m_head->setStyleSheet(caption);
    m_main = new QLabel(QStringLiteral("—"), this);
    m_main->setFont(theme::tileValueFont());
    m_sub = new QLabel(this);
    m_sub->setStyleSheet(caption);
    for (QLabel* l : {m_head, m_main, m_sub}) {
        l->setTextInteractionFlags(Qt::NoTextInteraction);
        lay->addWidget(l);
    }
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    set(Tone::Grey, QStringLiteral("—"));
}

void Tile::set(Tone tone, const QString& main, const QString& sub, bool alarm) {
    m_tone = tone;
    m_alarm = alarm;
    // alarm: the one state that must be impossible to miss (whole tile filled)
    m_main->setStyleSheet(QStringLiteral("color: %1;").arg(alarm ? QStringLiteral("white")
                                                                 : theme::toneColor(tone).name()));
    m_main->setText(main);
    m_sub->setText(sub);
    QFrame::update();
}

void Tile::paintEvent(QPaintEvent*) {
    // Python: "#tile { background: …; border-radius: 6px; border-left: 6px solid accent }", drawn by hand
    // so that the accent bar follows the rounded corners
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath path;
    path.addRoundedRect(QRectF(rect()), 6, 6);
    const QColor accent = theme::toneColor(m_tone);
    p.fillPath(path, m_alarm ? accent : theme::tileBackground());
    if (!m_alarm) {
        p.setClipPath(path);
        p.fillRect(QRectF(0, 0, 6, height()), accent);
    }
}

QString Tile::title() const { return m_head->text(); }
void Tile::setTitle(const QString& t) { m_head->setText(t); }
QString Tile::mainText() const { return m_main->text(); }
QString Tile::subText() const { return m_sub->text(); }

// ============================================================================================ StatusStrip
StatusStrip::StatusStrip(QWidget* parent) : QWidget(parent) {
    auto* lay = new QHBoxLayout(this);
    lay->setContentsMargins(8, 8, 8, 4);
    m_conn = new Tile(QStringLiteral("INSTRUMENT"), this);
    m_laser = new Tile(QStringLiteral("LASER"), this);
    m_comp = new Tile(QStringLiteral("COMPARTMENT"), this);
    m_chan = new Tile(QStringLiteral("CHANNEL"), this);
    lay->addWidget(m_conn, 3);
    lay->addWidget(m_laser, 3);
    lay->addWidget(m_comp, 2);
    lay->addWidget(m_chan, 1);
    m_remote = new Tile(QStringLiteral("REMOTE"), this);
    m_remote->setToolTip(QStringLiteral("Local API for the command line, scripts and AI agents (Instrument menu)"));
    lay->addWidget(m_remote, 2);
    setRemote(Remote::Off);
    m_stop = new QPushButton(QStringLiteral("■  STOP"), this);
    m_stop->setMinimumSize(120, 48);
    m_stop->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    m_stop->setStyleSheet(theme::stopButtonStyle());
    m_stop->setToolTip(QStringLiteral("Stop the measurement and switch the laser off"));
    connect(m_stop, &QPushButton::clicked, this, &StatusStrip::stopClicked);
    lay->addWidget(m_stop);
    update(StatusView{});
}

void StatusStrip::addFirst(QWidget* w) { qobject_cast<QHBoxLayout*>(layout())->insertWidget(0, w); }

void StatusStrip::setBusy(bool busy) {
    m_busy = busy;
    styleStop();
}

// red only when there is something to stop; it always works (the laser goes off)
void StatusStrip::styleStop() {
    const bool live = m_busy || m_status.laserOn;
    const QString style = live ? theme::stopButtonStyle() : theme::stopIdleStyle();
    if (m_stop->styleSheet() != style) m_stop->setStyleSheet(style);
}

void StatusStrip::update(const StatusView& st) {
    m_status = st;
    styleStop();
    m_comp->setTitle(st.molly ? QStringLiteral("TIP") : QStringLiteral("COMPARTMENT"));
    const QString& c = st.connection;
    QString name;
    if (!st.model.isEmpty() || !st.serial.isEmpty())
        name = QStringLiteral("%1 · S/N %2")
                   .arg(st.model.isEmpty() ? QStringLiteral("Cora 5000") : st.model,
                        st.serial.isEmpty() ? QStringLiteral("?") : st.serial);
    if (st.simulated && c == QLatin1String("connected"))
        m_conn->set(Tone::Blue, QStringLiteral("● SIMULATOR"), QStringLiteral("example spectra, no instrument"));
    else if (c == QLatin1String("connected"))
        m_conn->set(Tone::Green, QStringLiteral("● CONNECTED"), name);
    else if (c == QLatin1String("initialising"))
        m_conn->set(Tone::Yellow, QStringLiteral("◐ INITIALISING…"),
                    QStringLiteral("switching on spectrometers and cooling"));
    else if (c == QLatin1String("lost"))
        m_conn->set(Tone::Red, QStringLiteral("✖ CONNECTION LOST"),
                    st.molly ? QStringLiteral("check the network cable") : QStringLiteral("check the USB cable"), true);
    else if (c == QLatin1String("not found"))
        m_conn->set(Tone::Grey, QStringLiteral("○ NOT FOUND"), QStringLiteral("no instrument"));
    else if (c == QLatin1String("files only"))
        m_conn->set(Tone::Grey, QStringLiteral("○ FILES ONLY"), QString());
    else if (c == QLatin1String("not connected"))
        m_conn->set(Tone::Grey, QStringLiteral("○ NOT CONNECTED"), QString());
    else
        m_conn->set(Tone::Grey, QStringLiteral("○ SEARCHING…"), QString());
    if (c != QLatin1String("connected")) {
        for (Tile* t : {m_laser, m_comp, m_chan})
            t->set(Tone::Grey, QStringLiteral("—"));
        if (st.molly && st.laserOn)       // lost while Molly may still measure: the alarm stays
            m_laser->set(Tone::Red, QStringLiteral("✹ LASER ON"), QStringLiteral("785 + 852 nm, state unknown"), true);
        return;
    }
    if (st.molly) {                       // both lasers, switched by the instrument while it measures
        // armed as the last measurement showed (Molly cannot be asked); before the first one: off, not armed
        if (st.laserOn)
            m_laser->set(Tone::Red, QStringLiteral("✹ LASER ON"), QStringLiteral("785 + 852 nm emitting"), true);
        else if (!st.armKnown)
            m_laser->set(Tone::Grey, QStringLiteral("○ OFF"), QString::fromLatin1(lr::kArmHintMolly));
        else if (st.armed)
            m_laser->set(Tone::Orange, QStringLiteral("▲ ARMED"), QStringLiteral("at the last spectrum"));
        else
            m_laser->set(Tone::Grey, QStringLiteral("○ NOT ARMED"), QString::fromLatin1(lr::kArmHintMolly));
        // Molly does not report its tip between measurements: the tip of the last spectrum, marked as such
        m_comp->set(Tone::Grey, st.tip.isEmpty() ? QStringLiteral("—") : st.tip,
                    st.tip.isEmpty() ? QStringLiteral("shown after a spectrum") : QStringLiteral("at the last spectrum"));
        m_chan->set(Tone::Green, QStringLiteral("785 + 852 nm"));
        return;
    }
    const QString ch = st.channel ? QString::number(st.channel) : QStringLiteral("—");
    if (st.laserOn)
        m_laser->set(Tone::Red, QStringLiteral("✹ LASER ON"), QStringLiteral("%1 nm emitting").arg(ch), true);
    else if (st.armed)
        m_laser->set(Tone::Orange, QStringLiteral("▲ ARMED"), QStringLiteral("laser can be switched on"));
    else
        m_laser->set(Tone::Grey, QStringLiteral("○ NOT ARMED"), QString::fromLatin1(lr::kArmHintCora));
    if (st.compartmentOpen && st.laserOn)
        m_comp->set(Tone::Red, QStringLiteral("▢ OPEN"), QStringLiteral("laser on: lid open"), true);
    else if (st.compartmentOpen)
        m_comp->set(Tone::Yellow, QStringLiteral("▢ OPEN"), QStringLiteral("laser disabled"));
    else
        m_comp->set(Tone::Green, QStringLiteral("■ CLOSED"));
    m_chan->set(Tone::Green, QStringLiteral("%1 nm").arg(ch));
}

void StatusStrip::setRemote(Remote state, const QString& sub) {
    switch (state) {
    case Remote::Off: m_remote->set(Tone::Grey, QStringLiteral("○ OFF"), sub); break;
    case Remote::ReadOnly: m_remote->set(Tone::Green, QStringLiteral("READ-ONLY"), sub); break;
    case Remote::Control: m_remote->set(Tone::Orange, QStringLiteral("▲ CONTROL"), sub); break;
    }
}

// ============================================================================================ ElidedLabel
ElidedLabel::ElidedLabel(const QString& text, QWidget* parent) : QLabel(parent) {
    setMinimumWidth(40);
    setFullText(text);
}

void ElidedLabel::setFullText(const QString& text) {
    m_full = text;
    setToolTip(text);
    refresh();
}

void ElidedLabel::setElideMode(Qt::TextElideMode m) {
    m_mode = m;
    refresh();
}

QSize ElidedLabel::minimumSizeHint() const {
    const QSize s = QLabel::minimumSizeHint();
    return {40, s.height()};        // never forces the layout wider
}

void ElidedLabel::resizeEvent(QResizeEvent* e) {
    QLabel::resizeEvent(e);
    refresh();
}

void ElidedLabel::refresh() {
    QLabel::setText(fontMetrics().elidedText(m_full, m_mode, std::max(20, width() - 2)));
}

}  // namespace lr::gui
