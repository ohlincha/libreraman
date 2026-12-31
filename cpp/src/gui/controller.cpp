#include "controller.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QSettings>
#include <QStringList>
#include <algorithm>
#include <cmath>
#include <utility>

#include "core/calibration.h"
#include "core/errors.h"
#include "core/molly.h"
#include "core/simulator.h"
#include "core/hw/discovery.h"
#include "core/hw/usb.h"
#include "core/watchdog.h"

namespace lr::gui {

namespace {
QString what(const std::exception& e) { return QString::fromUtf8(e.what()); }
const char* const kKindKey = "instrument/kind";
}  // namespace

Controller::Controller(QObject* parent) : QObject(parent) {
    qRegisterMetaType<lr::Spectrum>();
    qRegisterMetaType<lr::SeriesProgress>();
    qRegisterMetaType<lr::acq::SnrProgress>();
    qRegisterMetaType<lr::SeriesSettings>();
    qRegisterMetaType<lr::gui::InstrumentInfo>();
    qRegisterMetaType<lr::gui::MeasureSettings>();
    qRegisterMetaType<lr::gui::StatusView>();
    connect(&m_timer, &QTimer::timeout, this, &Controller::poll);
    m_timer.start(500);
    if (QSettings().value(QLatin1String(kKindKey)).toString() == QLatin1String("molly"))
        m_kind = Kind::Molly;
}

void Controller::setKind(Kind k) {
    if (m_busy && k != m_kind) {                       // (a connection attempt is a job too)
        emit error(QStringLiteral("Busy: stop the current measurement first."));
        return;
    }
    QSettings().setValue(QLatin1String(kKindKey), k == Kind::Molly ? QStringLiteral("molly") : QStringLiteral("cora"));
    if (k == m_kind)
        return;
    m_kind = k;
    emit kindChanged();
    poll();
}

QString Controller::kindName(Kind k) { return k == Kind::Molly ? QStringLiteral("Molly") : QStringLiteral("Cora 5000"); }

bool Controller::connectedToMolly() const { return dynamic_cast<lr::MollyInstrument*>(m_inst.get()) != nullptr; }

Controller::~Controller() { shutdown(false); }

QString Controller::connectionName(Connection c) {
    switch (c) {
    case Connection::Searching: return QStringLiteral("searching");
    case Connection::Initialising: return QStringLiteral("initialising");
    case Connection::Connected: return QStringLiteral("connected");
    case Connection::Lost: return QStringLiteral("lost");
    case Connection::NotFound: return QStringLiteral("not found");
    }
    return QStringLiteral("searching");
}

lr::SimControls* Controller::simControls() const {
    return m_simulated ? dynamic_cast<lr::SimControls*>(m_inst.get()) : nullptr;
}

double Controller::laserSettleS() const { return m_inst ? m_inst->laserSettleS() : 3.6; }

bool Controller::watchdogRunning() const { return m_watchdog && m_watchdog->running(); }

void Controller::setSimulatorSpeed(double speed) {
    m_simSpeed = speed > 0 ? speed : 1.0;
    if (auto* s = simControls())
        s->setSpeed(m_simSpeed);
}

void Controller::setPollInterval(int ms) { m_timer.start(ms); }

QString Controller::savePath(const QString& folder, const QString& sample, const QDateTime& t) {
    const QString base = lr::safeName(sample) + t.toString(QStringLiteral("_yyyyMMdd_HHmmss"));
    QString path = QDir(folder).filePath(base + QStringLiteral(".csv"));
    for (int k = 2; QFileInfo::exists(path); ++k)       // two spectra in the same second: don't overwrite
        path = QDir(folder).filePath(base + QStringLiteral("_%1.csv").arg(k));
    return path;
}

// ------------------------------------------------------------------------------------------------ jobs
bool Controller::run(Job job, bool series) {
    if (m_busy) {
        emit error(QStringLiteral("Busy: stop the current measurement first."));
        return false;
    }
    if (m_worker.joinable())
        m_worker.join();
    m_busy = true;
    m_series = series;
    m_stop = false;
    m_pause = false;
    emit busyChanged(true);
    m_worker = std::thread([this, job = std::move(job)] {
        try {
            job();
        } catch (const lr::Stopped&) {
            emit log(QStringLiteral("Stopped"));
        } catch (const lr::Error& e) {                  // NotArmed, HardwareError, CoraError: user-readable
            emit error(what(e));
        } catch (const std::exception& e) {
            emit error(QStringLiteral("Unexpected error: ") + what(e));
        } catch (...) {
            emit error(QStringLiteral("Unexpected error"));
        }
        QMetaObject::invokeMethod(this, [this] { jobFinished(); }, Qt::QueuedConnection);
    });
    return true;
}

bool Controller::startRefused() {
    const QString why = m_startGuard ? m_startGuard() : QString();
    if (!why.isEmpty()) emit error(why);
    return !why.isEmpty();
}

void Controller::jobFinished() {
    if (deliveryPending()) {                           // results still on their way: finish after them
        QMetaObject::invokeMethod(this, [this] { jobFinished(); }, Qt::QueuedConnection);
        return;
    }
    if (m_worker.joinable())
        m_worker.join();
    if (!m_busy)
        return;                                        // shutdown() was first
    m_busy = false;
    m_connectJob = false;
    m_series = false;
    m_pause = false;
    emit busyChanged(false);
}

void Controller::selectChannel(int ch) {
    if (ch && m_inst && ch != m_inst->channel() && !connectedToMolly()) {   // Molly: both lasers, no choice
        emit log(QStringLiteral("Switching to %1 nm").arg(ch));
        m_inst->selectChannel(ch);
    }
}

// ------------------------------------------------------------------------------------------------ connection
InstrumentInfo Controller::makeInfo(const QString& serial) const {
    InstrumentInfo i;
    i.simulated = m_simulated;
    i.serial = serial;
    if (connectedToMolly()) {
        i.model = kindName(Kind::Molly);
        i.calibration = QStringLiteral("device");      // the device calibrates itself
        return i;
    }
    QStringList cal;
    for (const auto& kv : m_inst->userCalibration())
        cal << QStringLiteral("%1 nm: %2").arg(kv.first).arg(kv.second.date);
    i.calibration = cal.isEmpty() ? QStringLiteral("factory") : cal.join(QStringLiteral(", "));
    return i;
}

// The BaySpec spectrometers, or (before they are switched on) the ARM status chip and the I/O board's serial chip.
bool Controller::coraOnUsb() {
    const auto there = [](uint16_t vid, uint16_t pid) {
        const auto devs = lr::hw::UsbHandle::list(vid, pid);
        lr::hw::UsbHandle::unref(devs);
        return !devs.empty();
    };
    try {
        return there(0xBA8C, 0x1688) || (there(lr::hw::MCP2200.vid, lr::hw::MCP2200.pid) &&
                                         there(lr::hw::PROLIFIC.vid, lr::hw::PROLIFIC.pid));
    } catch (const std::exception&) {
        return false;
    }
}

void Controller::connectInstrument(bool simulate) {
    if (m_busy) {
        emit error(QStringLiteral("Busy: stop the current measurement first."));
        return;
    }
    stopWatchdog();
    auto old = std::make_shared<std::unique_ptr<lr::Instrument>>(std::move(m_inst));
    m_simulated = false;
    m_info = {};
    ++m_connectionId;
    m_conn = Connection::Searching;
    const double speed = m_simSpeed;
    const std::optional<uint64_t> seed = m_simSeed;
    const Kind kind = m_kind;
    const QString fail = simulate ? std::exchange(m_simFail, QString()) : QString();
    m_connectJob = true;   // (GUI thread, as run() and jobFinished())
    run([this, simulate, speed, seed, old, kind, fail] {
        if (*old) {                                    // reconnect: release the old instrument (laser off)
            try {
                (*old)->close();
            } catch (const std::exception& e) {
                emit log(QStringLiteral("Closing the previous connection: ") + what(e));
            }
            old->reset();
        }
        m_conn = Connection::Searching;
        const lr::LogFn logFn = [this](const QString& m) { emit log(m); };
        auto inst = std::make_shared<std::unique_ptr<lr::Instrument>>();
        try {
            if (!fail.isEmpty())
                throw lr::Error(fail.toStdString());
            if (kind == Kind::Molly && simulate) {
                *inst = lr::makeMollySimulator(logFn, speed);
            } else if (kind == Kind::Molly) {
                const QString path = lr::molly::defaultConnectionPath();
                if (!QFileInfo::exists(path))
                    throw lr::Error("No connection file for Molly: enter its login under Instrument > Molly connection…");
                lr::molly::Connection c;
                try {
                    c = lr::molly::readConnectionFile(path);
                } catch (const lr::Error& e) {
                    throw lr::Error(what(e).toStdString() +
                                    " Enter the login again under Instrument > Molly connection…");
                }
                // first connection: remember the device's certificate, only in the file this handshake was made
                // from (unchanged meanwhile); if it can't be stored the connection fails (throws)
                *inst = lr::makeMolly(c, logFn, [this, path, c](const QByteArray& sha) {
                    lr::molly::rememberCertificate(path, c, sha);
                    emit log(QStringLiteral("Molly's certificate remembered (SHA-256 %1)").arg(QString::fromLatin1(sha)));
                });
            } else {
                *inst = simulate ? lr::makeSimulator(lr::defaultCalibration(), logFn, speed, seed)
                                 : lr::makeCora(lr::defaultCalibration(), logFn);
            }
            (*inst)->connect();
        } catch (const std::exception& e) {
            m_conn = Connection::NotFound;
            emit connectFailed(what(e));
            return;
        }
        m_conn = Connection::Initialising;
        try {
            if ((*inst)->needsInitialize())
                (*inst)->initialize([this](double f) { emit initProgress(f); });
            else
                (*inst)->resume();             // already powered up: assume the 532 nm path
        } catch (const std::exception& e) {
            m_conn = Connection::NotFound;
            try {
                (*inst)->close();
            } catch (...) {
            }
            emit connectFailed(QStringLiteral("Initialisation failed: ") + what(e));
            return;
        }
        emit initProgress(1.0);
        QString serial = QStringLiteral("SIMULATOR");
        if (!simulate) {
            try {
                serial = (*inst)->serial();            // spectrometer EEPROM (USB): not in the GUI thread
            } catch (const std::exception& e) {
                serial = QStringLiteral("?");
                emit log(QStringLiteral("Could not read the serial number: ") + what(e));
            }
        }
        QMetaObject::invokeMethod(
            this,
            [this, inst, simulate, serial] {
                m_inst = std::move(*inst);
                m_closed = false;
                m_simulated = simulate;
                m_conn = Connection::Connected;
                ++m_connectionId;
                m_info = makeInfo(serial);
                startWatchdog();
                poll();
                emit connected(m_info);
            },
            Qt::QueuedConnection);
    });
}

void Controller::disconnectInstrument(bool powerDown) {
    if (m_busy) {
        emit error(QStringLiteral("Busy: stop the current measurement first."));
        return;
    }
    stopWatchdog();
    if (m_inst) {
        try {
            m_inst->close(powerDown);                  // release the USB devices
        } catch (const std::exception& e) {
            emit log(QStringLiteral("Closing the connection: ") + what(e));
        }
    }
    m_inst.reset();
    m_simulated = false;
    m_info = {};                                       // (status and info must not name the instrument left)
    ++m_connectionId;
    m_conn = Connection::NotFound;
    poll();
}

// ------------------------------------------------------------------------------------------------ status
void Controller::poll() {
    StatusView st;
    st.connection = connectionName(m_conn);
    st.simulated = m_simulated;
    st.molly = m_inst ? connectedToMolly() : m_kind == Kind::Molly;   // the instrument in use, if any
    if (m_inst && m_conn == Connection::Lost && connectedToMolly()) {
        // Molly's lasers may still be on after a lost answer whose cancel failed: keep showing that, and keep
        // trying to cancel (keepalive) until it succeeds
        st.laserOn = m_inst->laserOn();
        if (++m_ka % 4 == 0)
            m_inst->keepalive();
        st.model = m_info.model;
        st.serial = m_info.serial;
    }
    if (m_inst && m_conn == Connection::Connected) {
        if (const auto* m = dynamic_cast<const lr::MollyInstrument*>(m_inst.get()))
            st.tip = m->lastTip();
        try {
            const lr::Status s = m_inst->status();
            st.armed = s.armed;
            st.armKnown = s.armKnown;
            st.compartmentOpen = s.compartment_open;
            st.laserOn = s.laser_on;
            st.channel = s.channel;
            ping(s.laser_on);
            m_pollFailures = 0;
            if (++m_ka % 4 == 0)
                m_inst->keepalive();
        } catch (const std::exception& e) {
            // one failed read (e.g. a USB timeout) is not a lost connection: keep the watchdog informed with the
            // last known laser state, and give up only after three failures in a row (1.5 s)
            st.armed = m_last.armed;
            st.armKnown = m_last.armKnown;
            st.compartmentOpen = m_last.compartmentOpen;
            st.channel = m_last.channel;
            st.laserOn = m_inst->laserOn();
            ping(st.laserOn);
            if (++m_pollFailures >= 3) {
                m_pollFailures = 0;
                m_conn = Connection::Lost;
                st.connection = connectionName(m_conn);
                emit log(QStringLiteral("Connection lost: ") + what(e));
            }
        }
        st.model = m_info.model;
        st.serial = m_info.serial;
    }
    m_last = st;
    emit status(st);
}

void Controller::ping(bool laserOn) {
    if (!m_watchdog)
        return;
    if (!m_watchdog->ping(laserOn, m_inst ? m_inst->driverPort() : QString()))
        m_watchdog.reset();
}

void Controller::startWatchdog() {
    if (m_simulated || !m_inst || m_inst->ioPort().isEmpty())
        return;
    try {
        m_watchdog = lr::watchdog::WatchdogClient::start(m_inst->ioPort());
        emit log(QStringLiteral("Laser watchdog running"));
    } catch (const std::exception& e) {
        emit log(QStringLiteral("Could not start the laser watchdog: ") + what(e));
    }
}

void Controller::stopWatchdog() {
    if (m_watchdog) {
        m_watchdog->quit();
        m_watchdog.reset();
    }
}

// ------------------------------------------------------------------------------------------------ measuring
namespace {
QString num(double d) { return QString::number(d, 'g', 6); }
}  // namespace

bool Controller::measureOnce(const MeasureSettings& s, const QString& origin) {
    if (startRefused()) return false;
    if (!m_inst || m_conn != Connection::Connected) {
        emit error(QStringLiteral("No instrument connected."));
        return false;
    }
    if (m_busy) {
        emit error(QStringLiteral("Busy: stop the current measurement first."));
        return false;
    }
    if (connectedToMolly()) {
        if (const QString why = mollyRefusal(s.background, s.prebleach_s, false, s.exposure_s, s.averages); !why.isEmpty()) {
            emit error(why);
            return false;
        }
    }
    if (connectedToMolly())
        emit log(s.exposure_s > 0 ? QStringLiteral("%1: measure \"%2\": exposure %3 s, scans: %4").arg(origin, s.sample, num(s.exposure_s)).arg(s.averages)
                                  : QStringLiteral("%1: measure \"%2\": automatic").arg(origin, s.sample));
    else
        emit log(QStringLiteral("%1: measure \"%2\": exposure %3 s, scans: %4, background %5%6")
                     .arg(origin, s.sample, num(s.exposure_s))
                     .arg(s.averages)
                     .arg(s.background, s.prebleach_s > 0 ? QStringLiteral(", pre-bleach %1 s").arg(num(s.prebleach_s)) : QString()));
    return run([this, s] {
        selectChannel(s.channel);
        lr::AcquireOptions o;
        o.exposure_s = s.exposure_s;
        o.averages = s.averages;
        o.background = s.background != QLatin1String("none");
        o.prebleach_s = s.prebleach_s;
        o.stop = &m_stop;
        std::vector<lr::Vec> frames;
        o.frames = &frames;
        lr::Spectrum sp = m_inst->acquire(o);
        if (frames.size() >= 2) {
            const lr::acq::DamageReport r =
                lr::acq::checkFrames(sp.shift, lr::acq::alignFrames(sp, frames, m_inst->pixelNumbers(sp.channel)));
            lr::acq::setDamageMeta(sp, r);
        }
        saveAndDeliver(sp, s);
    });
}

void Controller::saveAndDeliver(lr::Spectrum& sp, const MeasureSettings& s) {
    const lr::acq::Snr snr = lr::acq::estimateSnr(sp.shift, sp.intensity);
    if (snr.valid())
        sp.setMeta(QStringLiteral("snr"), QStringLiteral("%1 (band at %2 cm-1)").arg(snr.snr, 0, 'f', 0).arg(snr.band, 0, 'f', 0));
    if (sp.metaValue(QStringLiteral("laser_damage")) == QLatin1String("suspected"))
        emit log(QStringLiteral("Laser-damage check: ") + lr::acq::damageAdvice() + QStringLiteral(" (") +
                 sp.metaValue(QStringLiteral("laser_damage_check")) + QStringLiteral(")"));
    sp.setMeta(QStringLiteral("sample"), s.sample);
    for (const auto& kv : s.meta) sp.setMeta(kv.first, kv.second);
    if (!QDir().mkpath(s.folder))
        throw lr::Error(("Cannot create the folder " + s.folder).toStdString());
    const QString path = savePath(s.folder, s.sample, sp.t);
    sp.saveCsv(path);
    sp.setMeta(QStringLiteral("file"), path);
    emit log(QStringLiteral("Saved ") + QDir::toNativeSeparators(path));
    emit spectrum(sp);
}

QString Controller::mollyRefusal(const QString& background, double prebleach_s, bool laserStaysOn,
                                 double exposure_s, int averages) {
    if (background != QLatin1String("each"))
        return QStringLiteral("Molly removes the background itself: background must be \"each\".");
    if (prebleach_s > 0)
        return QStringLiteral("Molly has no pre-bleach.");
    if (laserStaysOn)
        return QStringLiteral("Molly switches its lasers itself: \"laser stays on\" is not available.");
    const bool automatic = exposure_s == 0 && averages == 0;
    const bool fixed = std::isfinite(exposure_s) && exposure_s >= 0.001 && exposure_s <= lr::molly::kMaxIntegrationS &&
                       averages >= 1 && averages <= lr::molly::kMaxScans;
    if (!automatic && !fixed)
        return QStringLiteral("Molly: integration 0.001-%1 s and 1-%2 scans, or 0 and 0 (automatic).")
            .arg(lr::molly::kMaxIntegrationS)
            .arg(lr::molly::kMaxScans);
    return {};
}

bool Controller::measureUntilSnr(const MeasureSettings& s, const lr::acq::SnrTarget& target, const QString& origin) {
    if (startRefused()) return false;
    if (!m_inst || m_conn != Connection::Connected) {
        emit error(QStringLiteral("No instrument connected."));
        return false;
    }
    if (connectedToMolly()) {
        emit error(QStringLiteral("Not available on Molly."));
        return false;
    }
    if (m_busy) {
        emit error(QStringLiteral("Busy: stop the current measurement first."));
        return false;
    }
    emit log(QStringLiteral("%1: measure \"%2\" until S/N %3 (%4): exposure %5 s per frame, at most %6 min%7")
                 .arg(origin, s.sample, num(target.target),
                      target.band ? QStringLiteral("band at %1 cm-1").arg(num(*target.band)) : QStringLiteral("strongest band"),
                      num(s.exposure_s), num(target.maxSeconds / 60),
                      target.stopOnDamage ? QStringLiteral(", stops if the sample changes") : QString()));
    return run([this, s, target] {
        selectChannel(s.channel);
        const int ch = m_inst->channel();
        // background once: up to 8 frames (its noise is in every frame), at most a quarter of the time limit
        const int nbg = std::clamp(int(0.25 * target.maxSeconds / std::max(s.exposure_s, 1e-3)), 1, 8);
        const lr::Vec bg = s.background == QLatin1String("none") ? lr::Vec(m_inst->pixelNumbers(ch).size(), 0.0)
                                                                 : m_inst->dark(s.exposure_s, nbg);
        lr::AcquireOptions o;
        o.exposure_s = s.exposure_s;
        o.averages = 1;
        o.stop = &m_stop;
        lr::acq::SnrRun run(target);
        lr::Spectrum last;
        lr::Vec sigSum;
        bool done = false;
        QElapsedTimer clock, sinceProgress;
        clock.start();
        sinceProgress.start();
        auto progress = [&](bool finished, const QString& why) {
            lr::acq::SnrProgress p;
            p.frames = run.frames();
            p.snr = run.snr().snr;
            p.band = run.snr().band;
            p.target = target.target;
            p.elapsed = clock.elapsed() / 1000.0;
            p.maxSeconds = target.maxSeconds;
            p.framesNeeded = lr::acq::framesNeeded(p.snr, p.frames, target.target);
            p.damage = run.damage().changing;
            p.finished = finished;
            p.stopText = why;
            emit snrProgress(p);
        };
        m_inst->acquireLaserOn(
            o, bg, [&done] { return !done; },
            [&](lr::Spectrum& sp) {
                if (sigSum.empty()) sigSum.assign(sp.signal.size(), 0.0);
                for (size_t i = 0; i < sigSum.size() && i < sp.signal.size(); ++i) sigSum[i] += sp.signal[i];
                const lr::acq::Stop st = run.add(sp.shift, sp.intensity, clock.elapsed() / 1000.0, s.exposure_s + 0.02);
                last = std::move(sp);
                done = st != lr::acq::Stop::Continue;
                if (sinceProgress.elapsed() >= 200) {
                    sinceProgress.restart();
                    progress(false, {});
                }
            });
        const int n = run.frames();
        const QString why = m_stop ? QStringLiteral("stopped by the user") : lr::acq::stopText(run.stop());
        progress(true, why);
        if (n == 0) {
            if (m_stop) throw lr::Stopped();
            throw lr::Error("No frames were measured.");
        }
        lr::Spectrum sp = last;
        sp.intensity = run.mean();
        sp.signal = sigSum;
        for (double& v : sp.signal) v /= n;
        sp.averages = n;
        sp.t = QDateTime::currentDateTime();
        sp.setMeta(QStringLiteral("mode"), QStringLiteral("until S/N"));
        sp.setMeta(QStringLiteral("snr_target"), QStringLiteral("%1 (%2)").arg(num(target.target),
                   target.band ? QStringLiteral("band at %1 cm-1").arg(num(*target.band)) : QStringLiteral("strongest band")));
        sp.setMeta(QStringLiteral("stop_reason"), why);
        if (n >= 2) lr::acq::setDamageMeta(sp, lr::acq::checkFrames(sp.shift, run.store()));
        emit log(QStringLiteral("Until S/N: %1. Frames: %2, elapsed: %3 s, S/N reached: %4").arg(why).arg(n)
                     .arg(clock.elapsed() / 1000.0, 0, 'f', 1).arg(run.snr().snr, 0, 'f', 0));
        saveAndDeliver(sp, s);
    });
}

bool Controller::acquire(const MeasureSettings& s, const QString& tag) {
    if (startRefused()) return false;
    if (!m_inst || m_conn != Connection::Connected) {
        emit error(QStringLiteral("No instrument connected."));
        return false;
    }
    return run([this, s, tag] {
        selectChannel(s.channel);
        lr::AcquireOptions o;
        o.exposure_s = s.exposure_s;
        o.averages = s.averages;
        o.background = s.background != QLatin1String("none");
        o.prebleach_s = s.prebleach_s;
        o.removeRays = true;
        o.stop = &m_stop;
        lr::Spectrum sp = s.laserOff ? m_inst->acquireLaserOff(o.exposure_s, o.averages) : m_inst->acquire(o);
        sp.setMeta(QStringLiteral("sample"), s.sample);
        emit acquired(sp, tag);
    });
}

bool Controller::startFocus(double exposure_s, int channel, double maxSeconds, const QString& origin) {
    if (startRefused()) return false;
    if (!m_inst || m_conn != Connection::Connected) {
        emit error(QStringLiteral("No instrument connected."));
        return false;
    }
    if (m_busy) {
        emit error(QStringLiteral("Busy: stop the current measurement first."));
        return false;
    }
    if (connectedToMolly()) {
        emit error(QStringLiteral("Not available on Molly."));
        return false;
    }
    emit log(QStringLiteral("%1: focus mode, exposure %2 s per spectrum, laser on continuously (at most %3 min)")
                 .arg(origin, num(exposure_s), num(maxSeconds / 60)));
    return run([this, exposure_s, channel, maxSeconds] {
        selectChannel(channel);
        const lr::Vec bg = m_inst->dark(exposure_s, 1);   // laser off
        lr::AcquireOptions o;
        o.exposure_s = exposure_s;
        o.averages = 1;
        o.stop = &m_stop;
        o.allowOpenCompartment = true;
        QElapsedTimer t;
        t.start();
        m_inst->acquireLaserOn(
            o, bg, [&t, maxSeconds] { return t.elapsed() < maxSeconds * 1000; },
            [this](lr::Spectrum& sp) {
                sp.setMeta(QStringLiteral("mode"), QStringLiteral("focus"));
                emit acquired(sp, QStringLiteral("focus"));
            });
        if (t.elapsed() >= maxSeconds * 1000) emit log(QStringLiteral("Focus: stopped after %1 min (laser off)").arg(num(maxSeconds / 60)));
    });
}

bool Controller::startSeries(const lr::SeriesSettings& s, int channel, const QString& origin) {
    if (startRefused()) return false;
    if (!m_inst || m_conn != Connection::Connected) {
        emit error(QStringLiteral("No instrument connected."));
        return false;
    }
    if (m_busy) {
        emit error(QStringLiteral("Busy: stop the current measurement first."));
        return false;
    }
    if (connectedToMolly()) {
        if (const QString why = mollyRefusal(s.background, s.prebleach_s, s.laserStaysOn, s.exposure_s, s.averages);
            !why.isEmpty()) {
            emit error(why);
            return false;
        }
    }
    emit log(QStringLiteral("%1: series \"%2\": %3, a spectrum every %4 s, %5%6")
                 .arg(origin, s.sample,
                      connectedToMolly() && s.exposure_s <= 0 ? QStringLiteral("automatic")
                                                              : QStringLiteral("exposure %1 s, scans: %2").arg(num(s.exposure_s)).arg(s.averages))
                 .arg(num(s.interval_s),
                      s.stopByCount ? QStringLiteral("%1 spectra").arg(s.count)
                                    : QStringLiteral("for %1 h").arg(num(s.duration_s / 3600)),
                      s.laserStaysOn ? QStringLiteral(", laser stays on") : QString()));
    return run(
        [this, s, channel] {
            selectChannel(channel);
            lr::SeriesCallbacks cb;
            cb.spectrum = [this](const lr::Spectrum& sp) { postSpectrum(sp); };
            cb.progress = [this](const lr::SeriesProgress& p) { postProgress(p); };
            cb.log = [this](const QString& m) { emit log(m); };
            lr::runTimeSeries(*m_inst, s, m_stop, cb, &m_pause);
        },
        true);
}

void Controller::postSpectrum(const lr::Spectrum& sp) {
    const std::lock_guard<std::mutex> lock(m_pendingMutex);
    m_pendingSpectra.push_back(sp);
    postDelivery();
}

void Controller::postProgress(const lr::SeriesProgress& p) {
    const std::lock_guard<std::mutex> lock(m_pendingMutex);
    m_pendingProgress = p;                             // only the newest counts
    postDelivery();
}

void Controller::postDelivery() {
    if (m_deliveryPosted)
        return;
    m_deliveryPosted = true;
    QMetaObject::invokeMethod(this, [this] { deliver(); }, Qt::QueuedConnection);
}

void Controller::deliver() {
    // Emits pending spectra for at most kDeliverBudgetMs (the pages' work per spectrum adds up when a fast
    // series outpaces the GUI), then yields to the event loop and continues in a new pass. The progress is
    // emitted once its spectra are out.
    QElapsedTimer t;
    t.start();
    for (;;) {
        lr::Spectrum sp;
        std::optional<lr::SeriesProgress> progress;
        bool last = false;
        {
            const std::lock_guard<std::mutex> lock(m_pendingMutex);
            if (m_pendingSpectra.empty()) {
                progress.swap(m_pendingProgress);
                m_deliveryPosted = false;
                last = true;
            } else if (t.elapsed() >= kDeliverBudgetMs) {
                QMetaObject::invokeMethod(this, [this] { deliver(); }, Qt::QueuedConnection);   // still posted
                return;
            } else {
                sp = std::move(m_pendingSpectra.front());
                m_pendingSpectra.pop_front();
            }
        }
        if (last) {
            if (progress)
                emit seriesProgress(*progress);
            return;
        }
        emit spectrum(sp);
    }
}

bool Controller::deliveryPending() {
    const std::lock_guard<std::mutex> lock(m_pendingMutex);
    return m_deliveryPosted;
}

void Controller::stop() {
    m_stop = true;
    m_pause = false;
    if (m_inst) {
        try {
            m_inst->laserOffNow();
        } catch (...) {
        }
    }
}

void Controller::setPaused(bool paused) {
    if (m_pause.exchange(paused) != paused && isSeriesRunning())
        emit log(paused ? QStringLiteral("Series: pausing before the next spectrum")
                        : QStringLiteral("Series: resuming"));
}

void Controller::shutdown(bool powerDown) {
    m_timer.stop();
    stop();
    if (m_worker.joinable())
        m_worker.join();                               // the job ends at its next stop check
    if (m_busy) {
        m_busy = false;
        m_connectJob = false;
        m_series = false;
        emit busyChanged(false);
    }
    stopWatchdog();
    if (m_inst && !m_closed) {
        m_closed = true;                               // (closeEvent and the destructor both call this)
        try {
            m_inst->close(powerDown);
        } catch (...) {
        }
    }
}

// ------------------------------------------------------------------------------------------------ simulator
void Controller::simPressArm() {
    if (auto* s = simControls())
        s->pressArm();
}

void Controller::simOpenCompartment() {
    if (auto* s = simControls())
        s->openCompartment();
}

void Controller::simSetLidAccessory(bool attached) {
    if (auto* s = simControls())
        s->setLidAccessory(attached);
}

void Controller::simCloseCompartment() {
    if (auto* s = simControls())
        s->closeCompartment();
}

void Controller::simSetSample(const QString& name) {
    if (auto* s = simControls()) {
        try {
            s->setSample(name);
        } catch (const std::exception& e) {
            emit error(what(e));
        }
    }
}

void Controller::simSetMollyArmed(bool on) {
    if (auto* m = dynamic_cast<lr::MollyInstrument*>(m_inst.get()); m && m->simulated())
        m->simSetArmed(on);
}

void Controller::simSetMollyTip(const QString& tip) {
    if (auto* m = dynamic_cast<lr::MollyInstrument*>(m_inst.get()); m && m->simulated())
        m->simSetTip(tip);
}

}  // namespace lr::gui
