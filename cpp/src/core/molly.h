#pragma once
// Molly: a handheld dual-laser Raman spectrometer (785 + 852 nm, shifted-excitation fluorescence removal done in
// the device) driven over the network. Protocol: docs/protocols/molly.md.
//
// The device is a SOAP server on HTTPS port 8443 (10.10.0.1 on its dock's Ethernet; the PC has a fixed address,
// the device hands out none). One connection per call, HTTP Basic login, TLS 1.0 with RSA key exchange.
// Services /soap/Info, /soap/Measurement, /soap/OVP, /soap/Data, ...
// The XML namespace and the login are specific to the device's maker and are not part of this program: they are
// found on the first connection (discoverNamespace(), if the device reveals or ignores the namespace) or come from
// a connection file that the owner keeps; either way they are stored in molly.conf (Connection,
// readConnectionFile()). The device's certificate is
// remembered on the first connection (its SHA-256 is stored in the connection file) and any other is refused.
//
// Only reading calls and measurements are sent: GetDeviceStatus, GetDeviceStatusUpdate, GetValidationList,
// MeasureSample, CancelMeasurement (the ones the maker's own program was seen to send), and on a first connection
// without a connection file GET /soap/Info?wsdl (discoverNamespace()). Nothing that writes to the device
// (validation records, users, libraries).
#include <QByteArray>
#include <QElapsedTimer>
#include <QSsl>
#include <QString>
#include <QStringList>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "errors.h"
#include "instrument.h"
#include "simulator.h"

namespace lr::molly {

// Network trouble (Molly unreachable, no or an incomplete answer). NoAnswer: the request was sent, so the device
// may be acting on it (a measurement may be running).
struct NetworkError : HardwareError {
    using HardwareError::HardwareError;
};
struct NoAnswer : NetworkError {
    using NetworkError::NetworkError;
};

// Fixed settings Molly accepts here (the measurement takes about 2 s + 11 x integration x scans)
constexpr double kMaxIntegrationS = 60.0;
constexpr int kMaxScans = 1000;
// OpenSSL cipher list for Molly's connection: strong authenticated suites (AES256-SHA among them for TLS 1.0)
constexpr const char* kCipherString = "HIGH:!aNULL:!eNULL:!PSK:!SRP:@SECLEVEL=0";
// Time limit for one MeasureSample answer (ms): the documented duration with a margin; 0/0 = automatic.
int measureTimeoutMs(int integrationMs, int scans);

// ---- connection file: a [molly] section of key=value lines (namespace, user, password, host, port,
// certificate_sha256). Values are taken as written (no quoting or escapes; surrounding blanks are dropped);
// lines starting with ; or # are comments.
struct Connection {
    QString host = QStringLiteral("10.10.0.1");
    int port = 8443;
    QString ns;                   // XML namespace of the device's services
    QString user, password;       // HTTP Basic login
    QByteArray certSha256;        // hex, lower case; empty = not yet known (remembered on first connection)
    QString path;                 // file it was read from (empty: not from a file)
    bool complete() const { return !ns.isEmpty() && !user.isEmpty(); }
};
// An IPv4 address or a host name (letters, digits, hyphens, dots); nothing else (no scheme, port or path).
bool isValidHost(const QString& host);
// The text of a connection file; throws Error for a value that cannot be written (a line break) or a bad host/port.
QByteArray connectionText(const Connection& c);
// Parses that text (path: for messages and Connection::path); throws Error (no namespace/user, bad host or port).
Connection parseConnectionText(const QByteArray& text, const QString& path = {});
QString defaultConnectionPath();  // calib::configDir()/molly.conf
Connection readConnectionFile(const QString& path);               // throws Error (missing file, no namespace/user)
// Writes the file private to the owner from the start (a new file created owner-only, then moved into place);
// throws Error if it cannot be written or made private. Windows: the new file gets an access list for its owner
// only (Qt's create permissions; checked with icacls on Windows 11), which is not verified afterwards: there
// privacy rests on that and on the per-user settings folder, and writing never fails for it. Readers and writers
// below are serialised with each other (one lock for the process).
void writeConnectionFile(const Connection& c, const QString& path);
// Instrument > Molly connection… > Load connection file…: reads src and stores it at dst. A file without a certificate keeps the one
// already stored at dst (a new device only via forgetting the certificate); one with a certificate replaces it.
Connection importConnectionFile(const QString& src, const QString& dst);
// Read-modify-write of the file (address, forgetting the certificate); throws Error.
Connection updateConnectionFile(const QString& path, const std::function<void(Connection&)>& change);
// First connection: stores the certificate in the file, only if the file still describes the connection `used`
// (host, port, namespace, user) and holds no other certificate; throws Error otherwise or if it can't be written.
void rememberCertificate(const QString& path, const Connection& used, const QByteArray& sha256);
// TLS for Molly: "" when this installation can make the device's TLS 1.0 connection (Qt's OpenSSL backend),
// else what is missing (one sentence).
QString tlsProblem();
// At start-up (before any TLS use): Qt's OpenSSL backend if it is available (Molly needs it; nothing else in the
// program uses TLS: the local API is plain HTTP).
void preferOpenSsl();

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
// The device answers every refused measurement with the same fault, "measurement failed". Answered within
// kRefusedWithinS of the request (before any light could have been collected: a measurement takes at least ~2 s),
// it means the measurement did not start; on 2026-12-10 that was the laser not armed (switched off) at the
// instrument: refused() is true and faultMessage() says kNotArmedMolly (the same wording as Cora's refusal). Other
// faults keep the device's text. (Untested beyond that one day's recording on the instrument.)
inline constexpr double kRefusedWithinS = 1.8;
bool refused(const QString& faultText, double seconds);
QString faultMessage(const QString& faultText, double seconds);
QByteArray dechunk(const QByteArray& body);             // HTTP chunked transfer coding; throws Error if damaged

// Stop flags watched while waiting for the device: stopped when either is set.
struct StopFlags {
    StopFlags(const std::atomic<bool>* a = nullptr, const std::atomic<bool>* b = nullptr) : a_(a), b_(b) {}
    bool operator()() const { return (a_ && a_->load()) || (b_ && b_->load()); }

private:
    const std::atomic<bool>* a_;
    const std::atomic<bool>* b_;
};

// One HTTP answer as received (any status).
struct HttpAnswer {
    int code = 0;          // HTTP status
    QByteArray head;       // status line and headers, as received (the device's answer: no login in it)
    QByteArray body;       // body, chunked coding removed
};

// ---- transport: one call = one connection
class Transport {
public:
    virtual ~Transport() = default;
    // POST soap to /soap/<service>?; returns the response body (SOAP XML). Throws NetworkError (not reachable),
    // NoAnswer (sent, but no complete answer), HardwareError (HTTP status, certificate), Stopped when a stop flag
    // becomes true while waiting (also after the last byte arrived).
    virtual QByteArray call(const QString& service, const QByteArray& soap, int timeoutMs, StopFlags stop = {}) = 0;
    // One request with any HTTP answer returned: "GET" (body empty) or "POST" (SOAP body) of `target`, e.g.
    // "/soap/Info?wsdl". Throws like call() for everything but the HTTP status. Default: Error (not supported).
    virtual HttpAnswer exchange(const QByteArray& method, const QByteArray& target, const QByteArray& body,
                                int timeoutMs, StopFlags stop = {});
};

// The TLS session of the last connection (molly-probe, Help > Molly connection test).
struct TlsInfo {
    QString protocol, cipher, subject, issuer, notBefore, notAfter;
    QByteArray sha256;     // hex, lower case
};

// HTTPS with the device's old TLS allowed for this connection only (OpenSSL backend; authenticated cipher
// suites only). The certificate is not checked against a CA: its SHA-256 must equal Connection::certSha256; when
// that is empty, the first certificate seen is passed to onNewCertificate, which stores it or throws (then the
// connection fails before the login is sent). A peer without a certificate is refused.
class HttpsTransport : public Transport {
public:
    HttpsTransport(Connection c, std::function<void(const QByteArray& sha256)> onNewCertificate = {});
    QByteArray call(const QString& service, const QByteArray& soap, int timeoutMs, StopFlags stop = {}) override;
    HttpAnswer exchange(const QByteArray& method, const QByteArray& target, const QByteArray& body, int timeoutMs,
                        StopFlags stop = {}) override;
    QByteArray certificate() const;
    QSsl::SslProtocol lastProtocol() const;    // negotiated in the last handshake
    TlsInfo lastTls() const;                   // of the last handshake

private:
    Connection c_;
    QSsl::SslProtocol lastProtocol_ = QSsl::UnknownProtocol;
    TlsInfo lastTls_;
    std::function<void(const QByteArray&)> onNew_;
    mutable std::mutex m_;
};

// Simulated device (offline work and tests): answers like the real one, with synthetic spectra of a few samples.
class SimDevice : public Transport {
public:
    explicit SimDevice(QString ns, double speed = 1.0, std::optional<uint64_t> seed = std::nullopt);
    QByteArray call(const QString& service, const QByteArray& soap, int timeoutMs, StopFlags stop = {}) override;
    // GET /soap/Info?wsdl (as setWsdl says) and POST /soap/<service>? (500 for a SOAP fault); recorded in calls()
    // ("GET /soap/Info?wsdl", "Info/GetDeviceStatus").
    HttpAnswer exchange(const QByteArray& method, const QByteArray& target, const QByteArray& body, int timeoutMs,
                        StopFlags stop = {}) override;
    static QStringList sampleNames();
    void setSample(const QString& name);    // throws Error for unknown names
    QString sample() const;
    void setTip(const QString& tip) { std::lock_guard<std::mutex> lk(m_); tip_ = tip; }
    void failNext() { failNext_ = true; }   // next measurement answers "measurement failed" (no sample)
    // The laser armed on the device (armed by default): not armed, every measurement is refused at once with the
    // device's generic fault "measurement failed" (as the real device does with its laser off, 2026-12-10).
    void setArmed(bool on) { armed_ = on; }
    QString tip() const { std::lock_guard<std::mutex> lk(m_); return tip_; }
    // Unreachable: every call throws NetworkError; dropNext: the next MeasureSample is taken but its answer is
    // lost (NoAnswer after the measurement time). Cancels still fail while unreachable.
    void setUnreachable(bool on) { unreachable_ = on; }
    void dropNext() { dropNext_ = true; }
    int measurements() const { return count_; }
    QStringList calls() const;               // methods called so far
    // How the device treats the service namespace (first connection, discoverNamespace()): strict (default)
    // answers a fault to any other namespace, else it answers whatever namespace is sent; the fault names the
    // expected namespace if faultNamesNamespace. Its WSDL: served, 404 (default) or a SOAP fault.
    enum class Wsdl { Serve, NotFound, Fault };
    void setStrictNamespace(bool on) { strict_ = on; }
    void setFaultNamesNamespace(bool on) { faultNames_ = on; }
    void setWsdl(Wsdl w) { wsdl_ = w; }

private:
    QByteArray respond(const QString& method, const QByteArray& inner) const;
    const QString ns_;
    const double speed_;
    mutable std::mutex m_;
    QString sample_ = QStringLiteral("polystyrene"), tip_ = QStringLiteral("vial");
    std::atomic<bool> failNext_{false}, cancelled_{false}, unreachable_{false}, dropNext_{false}, armed_{true};
    std::atomic<int> count_{0};
    std::atomic<bool> strict_{true}, faultNames_{false};
    std::atomic<Wsdl> wsdl_{Wsdl::NotFound};
    QStringList calls_;
    uint64_t seed_;
};

// ---- first connection without a connection file: the service namespace
// Placeholder sent to a device that ignores the namespace (then stored in the connection file).
inline const QString kPlaceholderNs = QStringLiteral("urn:libreraman:molly");
// Namespace sent by the connection test (molly-probe): a device that answers it ignores namespaces.
inline const QString kProbeNs = QStringLiteral("urn:example:probe");
struct Discovery {
    QString ns;            // found namespace ("" = not found)
    QString how;           // "ignored" (the device takes any), "wsdl", "fault" (named in its fault)
    QString reason;        // not found: one sentence
};
// Only these requests, all reading: (a) POST /soap/Info? GetDeviceStatus with kPlaceholderNs: a status answer
// means the device ignores the namespace; (b) GET /soap/Info?wsdl: the namespace of its GetDeviceStatus element
// or its targetNamespace, each confirmed with one GetDeviceStatus; a namespace named in (a)'s fault is tried
// (confirmed the same way) after those. Throws NetworkError etc. as Transport does, HardwareError for a refused
// login, Stopped.
Discovery discoverNamespace(Transport& t, StopFlags stop = {});
QStringList wsdlNamespaces(const QByteArray& wsdl);       // candidates, most specific first
// A namespace named in a SOAP fault's text (not one of `sent`, not a SOAP/XML schema namespace); "" if none.
QString faultNamespace(const QByteArray& soap, const QStringList& sent = {});
bool isStatusAnswer(const QByteArray& soap);              // a GetDeviceStatus result (no fault)

// The connection test (LibreRamanCLI molly-probe, Help > Molly connection test): sends exactly GET
// /soap/Info?wsdl and POST /soap/Info? GetDeviceStatus with kProbeNs (new certificate accepted, nothing stored),
// and reports the TLS session, both answers as received (bodies capped at 200 kB) and what they say about the
// namespace. The report never holds the password or the Authorization header.
// Temporary: removed in a later release with its two users (cli/mollyprobe.*, gui/mollytest.*).
struct ProbeResult {
    QString report;
    bool answeredBoth = false;  // the device sent an HTTP answer to both requests
};
ProbeResult runProbe(const QString& host, int port, const QString& user, const QString& password, StopFlags stop = {});
// The same over a given transport (TLS details only from an HttpsTransport); where: "host:port" for the report.
ProbeResult runProbe(Transport& t, const QString& where, const QString& user, const QString& password,
                     StopFlags stop = {});
// The report text from the parts (also for tests); error*: why a request got no answer ("" = it got one).
QString probeReport(const QString& where, const TlsInfo& tls, const HttpAnswer& wsdl, const QString& wsdlError,
                    const HttpAnswer& status, const QString& statusError);

// ---- client
class Client {
public:
    Client(QString ns, std::unique_ptr<Transport> t) : ns_(std::move(ns)), t_(std::move(t)) {}
    DeviceStatus status(StopFlags stop = {});
    // Long poll: returns when the device's status differs from `known`, or after the device's own wait (~40 s).
    DeviceStatus statusUpdate(const DeviceStatus& known, StopFlags stop = {});
    QStringList validationList();
    // One MeasureSample. Stopped / NoAnswer: the device may still measure; the caller cancels
    // (MollyInstrument::acquire does).
    Result measure(const MeasureParams& p, StopFlags stop = {});
    void cancel(StopFlags stop = {});  // CancelMeasurement (throws Error unless the device answered it)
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
// Stop: the measuring thread sees the stop flag (AcquireOptions::stop, or laserOffNow()) and sends
// CancelMeasurement (laserOffNow() never blocks). When a measurement's answer is lost, a cancel is sent; if that
// fails too the lasers' state is unknown (status() and laserOn() report them on) until a later cancel succeeds
// (keepalive, also after the connection was lost; close()) or a new measurement is answered.
// Connection health: keepalive() (the GUI's poll) starts a GetDeviceStatus in its own thread every 30 s while idle;
// after it or a measurement fails for network reasons, status() throws (the controller then reports the
// connection lost). Measurements and the keepalive's cancels are serialised: a cancel never hits a new measurement.
// The log function may be called from the keepalive thread (calls are serialised).
// SimControls: with the simulated device (makeMollySimulator) the sample choice goes to the SimDevice; ARM,
// compartment and lid accessory do not exist on Molly (no-ops).
class MollyInstrument : public Instrument, public SimControls {
public:
    MollyInstrument(molly::Connection c, std::unique_ptr<molly::Transport> t, LogFn log, bool simulated = false);
    ~MollyInstrument() override;
    void connect() override;
    void initialize(const ProgressFn& progress = {}) override;
    bool needsInitialize() const override { return false; }
    void resume() override {}
    Status status() override;
    void keepalive() override;
    void selectChannel(int, bool = true) override {}
    Vec dark(double exposure_s, int averages = 1) override;
    Spectrum acquire(const AcquireOptions& o) override;
    void acquireLaserOn(const AcquireOptions& o, const Vec& background, const std::function<bool()>& more,
                        const std::function<void(Spectrum&)>& each) override;
    void laserOffNow() override;
    Vec pixelNumbers(int ch) const override;
    void close(bool powerDown = false) override;
    QString serial() override;
    bool simulated() const override { return simulated_; }
    double laserSettleS() const override { return 0.0; }

    molly::DeviceStatus deviceStatus() const;
    molly::Result lastResult() const;
    QString lastTip() const;                   // tip detected in the last measurement ("" before the first)
    // Armed as far as known: from the last measurement (refused: not armed; a spectrum: armed); unknown before.
    enum class Arm { Unknown, Armed, NotArmed };
    Arm arm() const { return Arm(arm_.load()); }
    // Simulator only (no-ops for the real device): the laser armed and the fitted tip of the simulated device.
    void simSetArmed(bool on);
    void simSetTip(const QString& tip);
    void setTip(const QString& tip);
    molly::Client& client() { return client_; }
    void setKeepaliveInterval(int ms) { kaIntervalMs_ = ms; }   // (tests; default 30 s)
    bool stateUnknown() const { return unknown_; }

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
    // CancelMeasurement; unknown_ if it fails; on success the lasers are off (unless a measurement runs)
    void cancelBestEffort(const QString& why, molly::StopFlags stop = {});
    void stopKeepalive();
    Spectrum measureOne(const AcquireOptions& o);   // acquire() without resetting abort_
    void lost(const QString& why);                  // connection unhealthy

    std::atomic<bool> measuring_{false}, unknown_{false}, abort_{false};
    std::atomic<int> arm_{int(Arm::Unknown)};
    std::atomic<double> simSpeed_{1.0};
    std::mutex opM_;                            // one measurement or keepalive cancel at a time
    // keepalive (status check in its own thread)
    std::mutex kaM_;                            // guards ka_ (start, join) and closing_ changes
    std::thread ka_;
    std::atomic<bool> kaRunning_{false}, closing_{false}, healthy_{true};
    std::atomic<int> kaIntervalMs_{30000};
    QElapsedTimer kaClock_;                     // monotonic (started in the constructor)
    std::atomic<qint64> kaLast_{0};             // kaClock_ ms of the last check started
    QString healthError_;                       // (guarded by m_)
};

std::unique_ptr<MollyInstrument> makeMolly(const molly::Connection& c, LogFn log,
                                           std::function<void(const QByteArray&)> onNewCertificate = {});
std::unique_ptr<MollyInstrument> makeMollySimulator(LogFn log, double speed = 1.0,
                                                    std::optional<uint64_t> seed = std::nullopt);

}  // namespace lr
