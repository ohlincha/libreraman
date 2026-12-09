#pragma once
// Molly: a handheld dual-laser Raman spectrometer (785 + 852 nm, shifted-excitation fluorescence removal done in
// the device) driven over the network. Protocol: docs/protocols/molly.md.
//
// The device is a SOAP server on HTTPS port 8443 (10.10.0.1 on its dock's Ethernet; the PC has a fixed address,
// the device hands out none). One connection per call, HTTP Basic login, TLS 1.0 with RSA key exchange.
// Services /soap/Info, /soap/Measurement, /soap/OVP, /soap/Data, ...
// The XML namespace and the login are specific to the device's maker and are not part of this program: they come
// from a connection file (Connection, readConnectionFile()) that the owner keeps. The device's certificate is
// remembered on the first connection (its SHA-256 is stored in the connection file) and any other is refused.
//
// Only reading calls and measurements are sent: GetDeviceStatus, GetDeviceStatusUpdate, GetValidationList,
// MeasureSample, CancelMeasurement (the ones the maker's own program was seen to send). Nothing that writes to
// the device (validation records, users, libraries).
#include <QByteArray>
#include <QString>
#include <QStringList>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "instrument.h"
#include "simulator.h"

namespace lr::molly {

// ---- connection file (INI): [molly] namespace, user, password, host, port, certificate_sha256
struct Connection {
    QString host = QStringLiteral("10.10.0.1");
    int port = 8443;
    QString ns;                   // XML namespace of the device's services
    QString user, password;       // HTTP Basic login
    QByteArray certSha256;        // hex, lower case; empty = not yet known (remembered on first connection)
    QString path;                 // file it was read from (empty: not from a file)
    bool complete() const { return !ns.isEmpty() && !user.isEmpty(); }
};
QString defaultConnectionPath();  // calib::configDir()/molly.conf
Connection readConnectionFile(const QString& path);               // throws Error (missing file, no namespace/user)
void writeConnectionFile(const Connection& c, const QString& path);   // throws Error

// ---- messages
struct Ovp {                      // qualification state (OQ/PQ): status 2 = passed (seen); dates as sent
    int oqStatus = 0, pqStatus = 0;
    QString oqDate, pqDate;
    qint64 oqValidS = 0, pqValidS = 0;
};
struct DeviceStatus {
    QString serial, firmware, software, boot, model;
    Ovp ovp;
    QByteArray xml;               // the <status> content as received (sent back by GetDeviceStatusUpdate)
};
struct MeasureParams {
    int integrationMs = 0;        // 0 = automatic (the device chooses; 750 ms seen)
    int scans = 0;                // 0 = automatic
    QString tip = QStringLiteral("any");   // "any" = the fitted tip (detected by the device)
};
struct Curve {
    Vec x, y;                     // Raman shift (cm-1), intensity
};
struct Result {
    Curve spectrum;               // combined, fluorescence-free spectrum (300-3200 cm-1)
    std::vector<Curve> spectra785, spectra852;   // the shifted-excitation spectra of each laser
    QString tip;                  // detected tip: "vial", "bag", ...
    double neonReference = 0, neonCorrection = 0;
    bool ccdOverload = false, validated = false;
    int ovpStatus = 0, scans = 0, totalAcquisitionMs = 0, flags = 0, error = 0;
    QString firmware, software, serial, operatorName;
};

QByteArray envelope(const QString& ns, const QString& method, const QByteArray& inner = {});
QByteArray measureRequest(const QString& ns, const MeasureParams& p);
// Parsing (throws Error with the device's text for a SOAP fault)
DeviceStatus parseStatus(const QByteArray& soap);
Result parseResult(const QByteArray& soap);
QStringList parseValues(const QByteArray& soap);        // <value> items (GetValidationList)
void throwIfFault(const QByteArray& soap);
QByteArray dechunk(const QByteArray& body);             // HTTP chunked transfer coding

// ---- transport: one call = one connection
class Transport {
public:
    virtual ~Transport() = default;
    // POST soap to /soap/<service>?; returns the response body (SOAP XML). Throws Error (network, HTTP status,
    // certificate), Stopped when *stop becomes true while waiting.
    virtual QByteArray call(const QString& service, const QByteArray& soap, int timeoutMs,
                            const std::atomic<bool>* stop = nullptr) = 0;
};

// HTTPS with the device's old TLS allowed for this connection only. The certificate is not checked against a
// CA: its SHA-256 must equal Connection::certSha256; when that is empty, the first certificate seen is accepted
// and passed to onNewCertificate (to be stored).
class HttpsTransport : public Transport {
public:
    HttpsTransport(Connection c, std::function<void(const QByteArray& sha256)> onNewCertificate = {});
    QByteArray call(const QString& service, const QByteArray& soap, int timeoutMs,
                    const std::atomic<bool>* stop = nullptr) override;
    QByteArray certificate() const;

private:
    Connection c_;
    std::function<void(const QByteArray&)> onNew_;
    mutable std::mutex m_;
};

// Simulated device (offline work and tests): answers like the real one, with synthetic spectra of a few samples.
class SimDevice : public Transport {
public:
    explicit SimDevice(QString ns, double speed = 1.0, std::optional<uint64_t> seed = std::nullopt);
    QByteArray call(const QString& service, const QByteArray& soap, int timeoutMs,
                    const std::atomic<bool>* stop = nullptr) override;
    static QStringList sampleNames();
    void setSample(const QString& name);    // throws Error for unknown names
    QString sample() const;
    void setTip(const QString& tip) { std::lock_guard<std::mutex> lk(m_); tip_ = tip; }
    void failNext() { failNext_ = true; }   // next measurement answers "measurement failed" (no sample)
    int measurements() const { return count_; }
    QStringList calls() const;               // methods called so far

private:
    QByteArray respond(const QString& method, const QByteArray& inner) const;
    const QString ns_;
    const double speed_;
    mutable std::mutex m_;
    QString sample_ = QStringLiteral("polystyrene"), tip_ = QStringLiteral("vial");
    std::atomic<bool> failNext_{false}, cancelled_{false};
    std::atomic<int> count_{0};
    QStringList calls_;
    uint64_t seed_;
};

// ---- client
class Client {
public:
    Client(QString ns, std::unique_ptr<Transport> t) : ns_(std::move(ns)), t_(std::move(t)) {}
    DeviceStatus status();
    // Long poll: returns when the device's status differs from `known`, or after the device's own wait (~40 s).
    DeviceStatus statusUpdate(const DeviceStatus& known, const std::atomic<bool>* stop = nullptr);
    QStringList validationList();
    Result measure(const MeasureParams& p, const std::atomic<bool>* stop = nullptr);   // Stopped -> cancelled
    void cancel();                                         // from any thread
    Transport* transport() const { return t_.get(); }

private:
    QString ns_;
    std::unique_ptr<Transport> t_;
};

}  // namespace lr::molly

namespace lr {
// The Instrument interface for Molly. No laser control, channels or dark frames of its own: a measurement is one
// MeasureSample (exposure -> integration time, averages -> scans; exposure 0 = automatic); the device switches
// its lasers. Spectra carry the device's results as metadata; lastResult() gives the per-laser spectra.
// SimControls: with the simulated device (makeMollySimulator) the sample choice goes to the SimDevice; ARM,
// compartment and lid accessory do not exist on Molly (no-ops).
class MollyInstrument : public Instrument, public SimControls {
public:
    MollyInstrument(molly::Connection c, std::unique_ptr<molly::Transport> t, LogFn log, bool simulated = false);
    void connect() override;
    void initialize(const ProgressFn& progress = {}) override;
    bool needsInitialize() const override { return false; }
    void resume() override {}
    Status status() override;
    void keepalive() override {}
    void selectChannel(int, bool = true) override {}
    Vec dark(double exposure_s, int averages = 1) override;
    Spectrum acquire(const AcquireOptions& o) override;
    void acquireLaserOn(const AcquireOptions& o, const Vec& background, const std::function<bool()>& more,
                        const std::function<void(Spectrum&)>& each) override;
    void laserOffNow() override;
    Vec pixelNumbers(int ch) const override;
    void close(bool powerDown = false) override;
    QString serial() override { return status_.serial; }
    bool simulated() const override { return simulated_; }
    double laserSettleS() const override { return 0.0; }

    molly::DeviceStatus deviceStatus() const;
    molly::Result lastResult() const;
    QString lastTip() const;                   // tip detected in the last measurement ("" before the first)
    void setTip(const QString& tip) { tip_ = tip; }
    molly::Client& client() { return client_; }

    static constexpr int kChannel = 785;       // the "channel" of every spectrum (both lasers are used)

    // SimControls (simulated device only; setSample throws Error for the real one)
    void pressArm() override {}
    void openCompartment() override {}
    void closeCompartment() override {}
    void setLidAccessory(bool) override {}
    void setSample(const QString& name) override;
    QString sample() const override;
    QStringList sampleNames() const override;
    double speed() const override { return simSpeed_; }
    void setSpeed(double speed) override { simSpeed_ = speed; }   // (the device's speed is fixed when made)

private:
    molly::Connection c_;
    molly::Client client_;
    bool simulated_;
    mutable std::mutex m_;
    molly::DeviceStatus status_;
    molly::Result last_;
    QString tip_ = QStringLiteral("any");
    std::atomic<bool> measuring_{false};
    std::atomic<double> simSpeed_{1.0};
};

std::unique_ptr<MollyInstrument> makeMolly(const molly::Connection& c, LogFn log,
                                           std::function<void(const QByteArray&)> onNewCertificate = {});
std::unique_ptr<MollyInstrument> makeMollySimulator(LogFn log, double speed = 1.0,
                                                    std::optional<uint64_t> seed = std::nullopt);

}  // namespace lr
