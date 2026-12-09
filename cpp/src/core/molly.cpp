// Molly driver: SOAP messages, HTTPS transport, connection file, simulated device, Instrument adapter (molly.h).
#include "molly.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QLocale>
#include <QSettings>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QThread>
#include <QXmlStreamReader>
#include <cmath>
#include <random>

#include "calibrate.h"
#include "calibration.h"
#include "errors.h"

namespace lr::molly {

namespace {

const char* kSoapNs = "http://schemas.xmlsoap.org/soap/envelope/";

// A minimal element tree (namespaces ignored: the device uses one default namespace)
struct Node {
    QString name, text;
    std::vector<Node> kids;
    const Node* child(const QString& n) const {
        for (const Node& k : kids)
            if (k.name == n) return &k;
        return nullptr;
    }
    QString value(const QString& n) const {
        const Node* c = child(n);
        return c ? c->text.trimmed() : QString();
    }
    const Node* find(const QString& n) const {          // depth-first
        if (name == n) return this;
        for (const Node& k : kids)
            if (const Node* f = k.find(n)) return f;
        return nullptr;
    }
};

Node parseXml(const QByteArray& xml) {
    QXmlStreamReader r(xml);
    Node root;
    std::vector<Node*> stack{&root};
    while (!r.atEnd()) {
        switch (r.readNext()) {
        case QXmlStreamReader::StartElement:
            stack.back()->kids.push_back(Node{r.name().toString(), {}, {}});
            stack.push_back(&stack.back()->kids.back());
            break;
        case QXmlStreamReader::EndElement:
            stack.pop_back();
            break;
        case QXmlStreamReader::Characters:
            stack.back()->text += r.text();
            break;
        default:
            break;
        }
    }
    if (r.hasError()) throw Error(QStringLiteral("Molly sent an unreadable answer (%1).").arg(r.errorString()).toStdString());
    return root;
}

Vec numbers(const Node* n) {
    Vec v;
    if (!n) return v;
    v.reserve(n->kids.size());
    for (const Node& k : n->kids) v.push_back(k.text.trimmed().toDouble());
    return v;
}

Curve curve(const Node& spectrum) { return {numbers(spectrum.child("xAxis")), numbers(spectrum.child("data"))}; }

std::vector<Curve> curves(const Node* list) {
    std::vector<Curve> out;
    if (list)
        for (const Node& k : list->kids)
            if (k.name == QLatin1String("spectrum")) out.push_back(curve(k));
    return out;
}

QByteArray rawBetween(const QByteArray& s, const QByteArray& tag) {
    const int a = s.indexOf("<" + tag + ">");
    const int b = s.indexOf("</" + tag + ">");
    if (a < 0 || b < a) return {};
    return s.mid(a + tag.size() + 2, b - a - tag.size() - 2);
}

QByteArray num(double v) { return QByteArray::number(v, 'g', 15); }

}  // namespace

// ---------------------------------------------------------------- connection file

QString defaultConnectionPath() { return QDir(calib::configDir()).filePath(QStringLiteral("molly.conf")); }

Connection readConnectionFile(const QString& path) {
    if (!QFileInfo::exists(path))
        throw Error(QStringLiteral("No connection file at %1.").arg(path).toStdString());
    QSettings s(path, QSettings::IniFormat);
    s.beginGroup(QStringLiteral("molly"));
    Connection c;
    c.host = s.value(QStringLiteral("host"), c.host).toString();
    c.port = s.value(QStringLiteral("port"), c.port).toInt();
    c.ns = s.value(QStringLiteral("namespace")).toString();
    c.user = s.value(QStringLiteral("user")).toString();
    c.password = s.value(QStringLiteral("password")).toString();
    c.certSha256 = s.value(QStringLiteral("certificate_sha256")).toString().toLatin1().toLower();
    c.path = path;
    if (!c.complete())
        throw Error(QStringLiteral("The connection file %1 has no namespace or user.").arg(path).toStdString());
    return c;
}

void writeConnectionFile(const Connection& c, const QString& path) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    {
        QSettings s(path, QSettings::IniFormat);
        s.beginGroup(QStringLiteral("molly"));
        s.setValue(QStringLiteral("host"), c.host);
        s.setValue(QStringLiteral("port"), c.port);
        s.setValue(QStringLiteral("namespace"), c.ns);
        s.setValue(QStringLiteral("user"), c.user);
        s.setValue(QStringLiteral("password"), c.password);
        if (!c.certSha256.isEmpty()) s.setValue(QStringLiteral("certificate_sha256"), QString::fromLatin1(c.certSha256));
        else s.remove(QStringLiteral("certificate_sha256"));         // forgotten
        s.endGroup();
        s.sync();
        if (s.status() != QSettings::NoError)
            throw Error(QStringLiteral("Cannot write %1.").arg(path).toStdString());
    }
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);   // holds the login
}

// ---------------------------------------------------------------- messages

QByteArray envelope(const QString& ns, const QString& method, const QByteArray& inner) {
    const QByteArray m = method.toUtf8();
    return QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\"?><soap:Envelope xmlns:soap=\"") + kSoapNs +
           "\"><soap:Body><" + m + " xmlns=\"" + ns.toUtf8() + "\">" + inner + "</" + m +
           "></soap:Body></soap:Envelope>";
}

QByteArray measureRequest(const QString& ns, const MeasureParams& p) {
    const QByteArray tip = p.tip.toHtmlEscaped().toUtf8();
    return envelope(ns, QStringLiteral("MeasureSample"),
                    "<params><integrationTime>" + QByteArray::number(p.integrationMs) + "</integrationTime><scans>" +
                        QByteArray::number(p.scans) +
                        "</scans><useLaser785>1</useLaser785><useLaser852>1</useLaser852><flags>0</flags>"
                        "<temperatures></temperatures><tip>" + tip + "</tip></params>");
}

void throwIfFault(const QByteArray& soap) {
    if (!soap.contains("Fault>")) return;
    const Node root = parseXml(soap);
    if (const Node* f = root.find(QStringLiteral("Fault"))) {
        QString text;
        if (const Node* t = f->find(QStringLiteral("Text"))) text = t->text.trimmed();
        if (text.isEmpty()) text = f->value(QStringLiteral("faultstring"));
        throw HardwareError(QStringLiteral("Molly: %1").arg(text.isEmpty() ? QStringLiteral("error") : text).toStdString());
    }
}

DeviceStatus parseStatus(const QByteArray& soap) {
    throwIfFault(soap);
    const Node root = parseXml(soap);
    const Node* r = root.find(QStringLiteral("GetDeviceStatusResult"));
    if (!r) r = root.find(QStringLiteral("GetDeviceStatusUpdateResult"));
    if (!r) throw Error("Molly's status answer has no result.");
    DeviceStatus s;
    s.serial = r->value("serialNumber");
    s.firmware = r->value("firmwareVersion");
    s.software = r->value("softwareVersion");
    s.boot = r->value("bootVersion");
    s.model = r->value("model");
    if (const Node* o = r->child("ovpStatus")) {
        s.ovp.oqStatus = o->value("oqStatus").toInt();
        s.ovp.pqStatus = o->value("pqStatus").toInt();
        s.ovp.oqDate = o->value("oqTestDate");
        s.ovp.pqDate = o->value("pqTestDate");
        s.ovp.oqValidS = o->value("oqValidityPeriod").toLongLong();
        s.ovp.pqValidS = o->value("pqValidityPeriod").toLongLong();
    }
    s.xml = rawBetween(soap, "GetDeviceStatusResult");
    if (s.xml.isEmpty()) s.xml = rawBetween(soap, "GetDeviceStatusUpdateResult");
    return s;
}

Result parseResult(const QByteArray& soap) {
    throwIfFault(soap);
    const Node root = parseXml(soap);
    const Node* r = root.find(QStringLiteral("MeasureSampleResult"));
    if (!r) throw Error("Molly's measurement answer has no result.");
    Result out;
    if (const Node* s = r->child("spectrum")) out.spectrum = curve(*s);
    out.spectra785 = curves(r->child("spectra785"));
    out.spectra852 = curves(r->child("spectra852"));
    out.tip = r->value("tip");
    out.neonReference = r->value("neonReference").toDouble();
    out.neonCorrection = r->value("neonCorrection").toDouble();
    out.ccdOverload = r->value("ccdOverload").toInt() != 0;
    out.validated = r->value("validated").toInt() != 0;
    out.ovpStatus = r->value("ovpStatus").toInt();
    out.firmware = r->value("firmwareVersion");
    out.software = r->value("softwareVersion");
    out.serial = r->value("serialNumber");
    out.operatorName = r->value("operatorName");
    out.scans = r->value("scans").toInt();
    out.totalAcquisitionMs = r->value("totalAcquisitionTime").toInt();
    out.flags = r->value("flags").toInt();
    out.error = r->value("error").toInt();
    if (out.spectrum.x.size() != out.spectrum.y.size() || out.spectrum.x.empty())
        throw Error("Molly's measurement answer has no spectrum.");
    return out;
}

QStringList parseValues(const QByteArray& soap) {
    throwIfFault(soap);
    QStringList v;
    std::function<void(const Node&)> walk = [&](const Node& n) {
        if (n.name == QLatin1String("value")) v << n.text.trimmed();
        for (const Node& k : n.kids) walk(k);
    };
    walk(parseXml(soap));
    return v;
}

QByteArray dechunk(const QByteArray& body) {
    QByteArray out;
    int i = 0;
    while (i < body.size()) {
        const int eol = body.indexOf("\r\n", i);
        if (eol < 0) break;
        bool ok = false;
        const int n = body.mid(i, eol - i).split(';').first().trimmed().toInt(&ok, 16);
        if (!ok) throw Error("Molly sent a damaged answer (chunk size).");
        if (n == 0) break;
        out += body.mid(eol + 2, n);
        i = eol + 2 + n + 2;
    }
    return out;
}

// ---------------------------------------------------------------- HTTPS transport

HttpsTransport::HttpsTransport(Connection c, std::function<void(const QByteArray&)> onNew)
    : c_(std::move(c)), onNew_(std::move(onNew)) {}

QByteArray HttpsTransport::certificate() const {
    std::lock_guard<std::mutex> lk(m_);
    return c_.certSha256;
}

QByteArray HttpsTransport::call(const QString& service, const QByteArray& soap, int timeoutMs,
                                const std::atomic<bool>* stop) {
    const QString where = QStringLiteral("%1:%2").arg(c_.host).arg(c_.port);
    QSslSocket s;
    QSslConfiguration conf = QSslConfiguration::defaultConfiguration();
    conf.setPeerVerifyMode(QSslSocket::VerifyNone);   // checked below against the remembered certificate
    conf.setProtocol(QSsl::AnyProtocol);
    // The device speaks TLS 1.0 only (RSA key exchange, AES-256-CBC, SHA-1). Allow it for this connection.
    conf.setBackendConfigurationOption(QByteArrayLiteral("MinProtocol"), QByteArrayLiteral("TLSv1"));
    conf.setBackendConfigurationOption(QByteArrayLiteral("CipherString"), QByteArrayLiteral("ALL:@SECLEVEL=0"));
    s.setSslConfiguration(conf);

    QElapsedTimer t;
    t.start();
    // connect and handshake, watching Stop and the time limit
    auto encrypted = [&] {
        while (!s.isEncrypted()) {
            if (stop && *stop) {
                s.abort();
                throw Stopped();
            }
            if (t.elapsed() > std::min(timeoutMs, 10000))
                throw HardwareError(QStringLiteral("Molly did not answer at %1. Check the cable or Wi-Fi and the "
                                                   "computer's network address (Help: Network set-up).")
                                        .arg(where).toStdString());
            if (s.state() == QAbstractSocket::UnconnectedState && s.error() != QAbstractSocket::UnknownSocketError &&
                s.error() != QAbstractSocket::SocketTimeoutError)
                return false;
            s.waitForEncrypted(100);
        }
        return true;
    };

    s.connectToHostEncrypted(c_.host, quint16(c_.port));
    if (!encrypted())
        throw HardwareError(QStringLiteral("Cannot reach Molly at %1: %2. Check the cable or Wi-Fi and the computer's "
                                           "network address (Help: Network set-up).")
                                .arg(where, s.errorString()).toStdString());

    const QByteArray fp = s.peerCertificate().digest(QCryptographicHash::Sha256).toHex();
    {
        std::unique_lock<std::mutex> lk(m_);
        if (c_.certSha256.isEmpty()) {
            c_.certSha256 = fp;
            lk.unlock();
            if (onNew_) onNew_(fp);
        } else if (c_.certSha256 != fp) {
            s.abort();
            throw HardwareError(QStringLiteral("The device at %1 is not the Molly this computer knows (its certificate "
                                               "changed). If the instrument was replaced or serviced, forget the stored "
                                               "certificate in Settings and connect again.")
                                    .arg(where).toStdString());
        }
    }

    const QByteArray auth = (c_.user + ':' + c_.password).toUtf8().toBase64();
    QByteArray req = "POST /soap/" + service.toUtf8() + "? HTTP/1.1\r\nContent-Type: text/xml\r\nAuthorization: Basic " +
                     auth + "\r\nSOAPAction: \r\nContent-Length: " + QByteArray::number(soap.size()) +
                     "\r\nConnection: close\r\nDate: " +
                     QLocale::c().toString(QDateTime::currentDateTimeUtc(), "ddd, dd MMM yyyy hh:mm:ss 'GMT'").toLatin1() +
                     "\r\nHost: " + where.toLatin1() + "\r\nUser-Agent: LibreRaman\r\n\r\n" + soap;
    s.write(req);

    QByteArray in;
    for (;;) {                                   // read until the device closes (Connection: close)
        if (stop && *stop) {
            s.abort();
            throw Stopped();
        }
        if (t.elapsed() > timeoutMs)
            throw HardwareError(QStringLiteral("Molly at %1 did not finish its answer in time.").arg(where).toStdString());
        s.waitForReadyRead(100);
        in += s.readAll();
        if (s.state() == QAbstractSocket::UnconnectedState) {
            in += s.readAll();
            break;
        }
    }
    const int he = in.indexOf("\r\n\r\n");
    if (he < 0) throw HardwareError(QStringLiteral("Molly at %1 closed the connection without an answer.").arg(where).toStdString());
    const QByteArray head = in.left(he);
    QByteArray body = in.mid(he + 4);
    if (head.toLower().contains("transfer-encoding: chunked")) body = dechunk(body);
    const QList<QByteArray> status = head.left(head.indexOf("\r\n")).split(' ');
    const int code = status.size() > 1 ? status[1].toInt() : 0;
    if (code == 401)
        throw HardwareError("Molly refused the login in the connection file.");
    if (code != 200) {
        throwIfFault(body);
        throw HardwareError(QStringLiteral("Molly answered HTTP %1.").arg(code).toStdString());
    }
    return body;
}

// ---------------------------------------------------------------- simulated device

namespace {

struct Band { double x, h, w; };

const std::vector<std::pair<QString, std::vector<Band>>>& simSamples() {
    static const std::vector<std::pair<QString, std::vector<Band>>> s = {
        {QStringLiteral("polystyrene"),
         {{620, .25, 5}, {795, .2, 6}, {1001, 1.0, 4}, {1031, .3, 5}, {1155, .2, 6}, {1450, .15, 9}, {1583, .12, 6},
          {1602, .35, 6}, {2852, .15, 10}, {2904, .3, 12}, {3054, .6, 9}}},
        {QStringLiteral("calcite"), {{712, .25, 5}, {1086, 1.0, 4}, {1436, .08, 8}, {1749, .06, 6}}},
        {QStringLiteral("ethanol"),
         {{433, .3, 12}, {882, 1.0, 7}, {1052, .4, 8}, {1096, .35, 8}, {1275, .12, 9}, {1454, .45, 9}, {2878, .8, 14},
          {2930, .9, 14}, {2975, 1.1, 12}}},
        {QStringLiteral("empty (no sample)"), {}},
    };
    return s;
}

double bands(const std::vector<Band>& b, double x) {
    double y = 0;
    for (const Band& k : b) y += k.h / (1.0 + std::pow((x - k.x) / k.w, 2));
    return y;
}

QByteArray xmlCurve(const Curve& c) {
    QByteArray o = "<spectrum><data>";
    for (double v : c.y) o += "<n>" + num(v) + "</n>";
    o += "</data><xAxis>";
    for (double v : c.x) o += "<n>" + num(v) + "</n>";
    return o + "</xAxis></spectrum>";
}

const char* kSimStatus =
    "<serialNumber>SIM00001</serialNumber><firmwareVersion>1.0</firmwareVersion><softwareVersion>simulator"
    "</softwareVersion><bootVersion>1.0</bootVersion><model>Molly (simulated)</model><ovpStatus><oqStatus>2</oqStatus>"
    "<oqTestDate>2026-12-01T09:00:00.000</oqTestDate><oqValidityPeriod>63158400</oqValidityPeriod><pqStatus>2"
    "</pqStatus><pqTestDate>2026-12-01T09:00:00.000</pqTestDate><pqValidityPeriod>63158400</pqValidityPeriod>"
    "</ovpStatus>";

}  // namespace

SimDevice::SimDevice(QString ns, double speed, std::optional<uint64_t> seed)
    : ns_(std::move(ns)), speed_(speed > 0 ? speed : 1.0), seed_(seed ? *seed : std::random_device{}()) {}

QStringList SimDevice::sampleNames() {
    QStringList n;
    for (const auto& s : simSamples()) n << s.first;
    return n;
}

void SimDevice::setSample(const QString& name) {
    if (!sampleNames().contains(name)) throw Error(QStringLiteral("Unknown sample %1.").arg(name).toStdString());
    std::lock_guard<std::mutex> lk(m_);
    sample_ = name;
}

QString SimDevice::sample() const {
    std::lock_guard<std::mutex> lk(m_);
    return sample_;
}

QStringList SimDevice::calls() const {
    std::lock_guard<std::mutex> lk(m_);
    return calls_;
}

QByteArray SimDevice::call(const QString& service, const QByteArray& soap, int timeoutMs, const std::atomic<bool>* stop) {
    const Node root = parseXml(soap);
    const Node* body = root.find(QStringLiteral("Body"));
    if (!body || body->kids.empty()) throw Error("simulator: no SOAP body");
    const QString method = body->kids.front().name;
    {
        std::lock_guard<std::mutex> lk(m_);
        calls_ << service + "/" + method;
    }
    auto sleep = [&](double s) {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < s * 1000.0 / speed_) {
            if (stop && *stop) throw Stopped();
            if (t.elapsed() > timeoutMs) throw HardwareError("Molly (simulated) did not answer in time.");
            if (cancelled_) return false;
            QThread::msleep(5);
        }
        return true;
    };
    auto fault = [&](const char* text) {
        return QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\"?><soap:Envelope xmlns:soap=\"") + kSoapNs +
               "\"><soap:Body><soap:Fault><soap:Code><soap:Value>soap:Receiver</soap:Value></soap:Code><soap:Reason>"
               "<soap:Text>" + text + "</soap:Text></soap:Reason></soap:Fault></soap:Body></soap:Envelope>";
    };
    if (!soap.contains(("xmlns=\"" + ns_ + "\"").toUtf8())) return fault("unknown namespace");
    if (method == QLatin1String("GetDeviceStatus")) {
        sleep(0.05);
        return envelope(ns_, "GetDeviceStatusResponse", QByteArray("<GetDeviceStatusResult>") + kSimStatus + "</GetDeviceStatusResult>");
    }
    if (method == QLatin1String("GetDeviceStatusUpdate")) {
        sleep(40.4);                              // the device holds the call ~40 s when nothing changes
        return envelope(ns_, "GetDeviceStatusUpdateResponse",
                        QByteArray("<GetDeviceStatusUpdateResult>") + kSimStatus + "</GetDeviceStatusUpdateResult>");
    }
    if (method == QLatin1String("GetValidationList"))
        return envelope(ns_, "GetValidationListResponse",
                        "<GetValidationListResult><value>usersettings20261201090000.xml</value><value>userdata20261201"
                        "090000.xml</value><value>system20261201090000.xml</value></GetValidationListResult>");
    if (method == QLatin1String("CancelMeasurement")) {
        cancelled_ = true;
        return envelope(ns_, "CancelMeasurementResponse", "<CancelMeasurementResult>0</CancelMeasurementResult>");
    }
    if (method != QLatin1String("MeasureSample")) return fault("unknown method");

    cancelled_ = false;
    const Node* p = body->kids.front().child("params");
    int integ = p ? p->value("integrationTime").toInt() : 0, scans = p ? p->value("scans").toInt() : 0;
    QString tipReq = p ? p->value("tip") : QString();
    if (failNext_.exchange(false)) {
        sleep(0.7);
        return fault("measurement failed");
    }
    if (integ <= 0) integ = 750;
    if (scans <= 0) scans = 1;
    const double acq = integ * scans / 1000.0;
    if (!sleep(2.0 + 11.0 * acq)) return fault("measurement cancelled");
    QString sample, tip;
    {
        std::lock_guard<std::mutex> lk(m_);
        sample = sample_;
        tip = tip_;
    }
    if (tipReq != QLatin1String("any") && !tipReq.isEmpty() && tipReq != tip) return fault("wrong tip");
    std::vector<Band> b;
    for (const auto& s : simSamples())
        if (s.first == sample) b = s.second;
    std::mt19937_64 rng(seed_ + uint64_t(count_++));
    std::normal_distribution<double> gauss;
    const double scale = 4000.0 * integ / 750.0;
    auto noisy = [&](double v) { return v + gauss(rng) * (std::sqrt(std::max(v, 0.0) + 100.0) / std::sqrt(double(scans))); };
    Curve combined;
    for (int k = 0; k <= 1450; ++k) {
        const double x = 300.0 + 2.0 * k;
        combined.x.push_back(x);
        combined.y.push_back(noisy(scale * bands(b, x)) * 0.25);
    }
    auto laser = [&](double lo, double hi, int n, double shift) {
        std::vector<Curve> out;
        for (int line = 0; line < 3; ++line) {
            Curve c;
            for (int k = 0; k < n; ++k) {
                const double x = lo + (hi - lo) * k / (n - 1);
                const double fluo = scale * 0.6 * std::exp(-std::pow((x - 1500.0) / 1800.0, 2));
                c.x.push_back(x);
                c.y.push_back(noisy(scale * bands(b, x - shift * (line - 1)) + fluo));
            }
            out.push_back(std::move(c));
        }
        return out;
    };
    QByteArray r = "<MeasureSampleResult>" + xmlCurve(combined) + "<spectra785>";
    for (const Curve& c : laser(1199, 3201, 780, 4.0)) r += xmlCurve(c);
    r += "</spectra785><spectra852>";
    for (const Curve& c : laser(299, 2201, 743, 4.0)) r += xmlCurve(c);
    r += "</spectra852><tip>" + tip.toUtf8() + "</tip><neonReference>264.0</neonReference><neonCorrection>" +
         num(0.15 + 0.02 * gauss(rng)) +
         "</neonCorrection><ccdOverload>0</ccdOverload><validated>0</validated><ovpStatus>2</ovpStatus>"
         "<firmwareVersion>1.0</firmwareVersion><softwareVersion>simulator</softwareVersion><serialNumber>SIM00001"
         "</serialNumber><operatorName></operatorName><scans>" +
         QByteArray::number(scans) + "</scans><totalAcquisitionTime>" + QByteArray::number(integ * scans) +
         "</totalAcquisitionTime><flags>0</flags><error>0</error></MeasureSampleResult>";
    return envelope(ns_, "MeasureSampleResponse", r);
}

// ---------------------------------------------------------------- client

DeviceStatus Client::status() {
    return parseStatus(t_->call(QStringLiteral("Info"), envelope(ns_, QStringLiteral("GetDeviceStatus")), 15000));
}

DeviceStatus Client::statusUpdate(const DeviceStatus& known, const std::atomic<bool>* stop) {
    return parseStatus(t_->call(QStringLiteral("Info"),
                                envelope(ns_, QStringLiteral("GetDeviceStatusUpdate"), "<status>" + known.xml + "</status>"),
                                70000, stop));
}

QStringList Client::validationList() {
    return parseValues(t_->call(QStringLiteral("OVP"), envelope(ns_, QStringLiteral("GetValidationList")), 15000));
}

Result Client::measure(const MeasureParams& p, const std::atomic<bool>* stop) {
    const double acq = (p.integrationMs > 0 ? p.integrationMs : 750) * (p.scans > 0 ? p.scans : 1) / 1000.0;
    const int timeoutMs = int(std::min(3.6e6, 60000.0 + 20000.0 * acq));   // seen: wall time ~ 2 s + 11 x acquisition
    try {
        return parseResult(t_->call(QStringLiteral("Measurement"), measureRequest(ns_, p), timeoutMs, stop));
    } catch (const Stopped&) {
        try {
            cancel();
        } catch (const std::exception&) {
        }
        throw;
    }
}

void Client::cancel() {
    throwIfFault(t_->call(QStringLiteral("Measurement"), envelope(ns_, QStringLiteral("CancelMeasurement")), 15000));
}

}  // namespace lr::molly

// ==================================================================== Instrument adapter

namespace lr {

using namespace molly;

MollyInstrument::MollyInstrument(Connection c, std::unique_ptr<Transport> t, LogFn log, bool simulated)
    : Instrument(defaultCalibration(), std::move(log)), c_(c), client_(c.ns, std::move(t)), simulated_(simulated) {}

void MollyInstrument::connect() {
    DeviceStatus s = client_.status();
    {
        std::lock_guard<std::mutex> lk(m_);
        status_ = s;
    }
    channel_ = kChannel;
    log(QStringLiteral("Connected to Molly%1 (S/N %2, firmware %3); qualification: OQ %4, PQ %5")
            .arg(simulated_ ? QStringLiteral(" (simulator)") : QString(), s.serial, s.firmware,
                 s.ovp.oqStatus == 2 ? QStringLiteral("passed ") + s.ovp.oqDate.left(10) : QStringLiteral("not passed"),
                 s.ovp.pqStatus == 2 ? QStringLiteral("passed ") + s.ovp.pqDate.left(10) : QStringLiteral("not passed")));
}

void MollyInstrument::initialize(const ProgressFn& progress) {
    channel_ = kChannel;
    if (progress) progress(1.0);
}

Status MollyInstrument::status() {
    Status s;
    s.armed = true;                       // no arming from the computer: the device switches its lasers itself
    s.compartment_open = false;
    s.channel = channel_;
    s.laser_on = measuring_;
    s.spectrometers = {kChannel};
    return s;
}

Vec MollyInstrument::dark(double, int) {
    throw Error("Molly removes the background itself; there are no dark frames.");
}

Spectrum MollyInstrument::acquire(const AcquireOptions& o) {
    MeasureParams p;
    p.integrationMs = o.exposure_s > 0 ? int(std::lround(o.exposure_s * 1000.0)) : 0;
    p.scans = o.exposure_s > 0 ? std::max(1, o.averages) : 0;
    p.tip = tip_;
    measuring_ = true;
    laserOn_ = true;
    Result r;
    try {
        r = client_.measure(p, o.stop);
    } catch (...) {
        measuring_ = false;
        laserOn_ = false;
        throw;
    }
    measuring_ = false;
    laserOn_ = false;
    {
        std::lock_guard<std::mutex> lk(m_);
        last_ = r;
    }
    Spectrum s;
    s.channel = kChannel;
    s.averages = std::max(1, r.scans);
    s.exposure_s = r.totalAcquisitionMs / 1000.0 / s.averages;
    s.shift = r.spectrum.x;
    s.intensity = r.spectrum.y;
    s.t = QDateTime::currentDateTime();
    s.meta = {{"laser_nm", "785 + 852 (shifted excitation)"},
              {"serial", r.serial},
              {"firmware", r.firmware},
              {"settings", p.integrationMs ? QStringLiteral("fixed") : QStringLiteral("automatic")},
              {"integration_ms", QString::number(r.scans ? r.totalAcquisitionMs / r.scans : 0)},
              {"scans", QString::number(r.scans)},
              {"tip", r.tip},
              {"neon_correction", QString::number(r.neonCorrection, 'g', 6)},
              {"ccd_overload", r.ccdOverload ? "yes" : "no"},
              {"calibration", "device"}};
    if (r.error) s.setMeta("device_error", QString::number(r.error));
    if (r.ccdOverload) log(QStringLiteral("Molly: detector overloaded; use a shorter integration time"));
    return s;
}

void MollyInstrument::acquireLaserOn(const AcquireOptions& o, const Vec&, const std::function<bool()>& more,
                                     const std::function<void(Spectrum&)>& each) {
    while (more() && !(o.stop && *o.stop)) {
        Spectrum s;
        try {
            s = acquire(o);
        } catch (const Stopped&) {
            return;
        }
        each(s);
    }
}

void MollyInstrument::laserOffNow() {
    if (!measuring_) return;
    try {
        client_.cancel();
    } catch (const std::exception&) {
    }
}

Vec MollyInstrument::pixelNumbers(int) const {
    std::lock_guard<std::mutex> lk(m_);
    Vec v(last_.spectrum.x.size());
    for (size_t i = 0; i < v.size(); ++i) v[i] = double(i);
    return v;
}

void MollyInstrument::close(bool) { laserOffNow(); }

DeviceStatus MollyInstrument::deviceStatus() const {
    std::lock_guard<std::mutex> lk(m_);
    return status_;
}

Result MollyInstrument::lastResult() const {
    std::lock_guard<std::mutex> lk(m_);
    return last_;
}

QString MollyInstrument::lastTip() const {
    std::lock_guard<std::mutex> lk(m_);
    return last_.tip;
}

void MollyInstrument::setSample(const QString& name) {
    auto* d = dynamic_cast<SimDevice*>(client_.transport());
    if (!d) throw Error("Sample choice: simulator only.");
    d->setSample(name);
}

QString MollyInstrument::sample() const {
    auto* d = dynamic_cast<SimDevice*>(client_.transport());
    return d ? d->sample() : QString();
}

QStringList MollyInstrument::sampleNames() const { return SimDevice::sampleNames(); }

std::unique_ptr<MollyInstrument> makeMolly(const Connection& c, LogFn log, std::function<void(const QByteArray&)> onNew) {
    return std::make_unique<MollyInstrument>(c, std::make_unique<HttpsTransport>(c, std::move(onNew)), std::move(log));
}

std::unique_ptr<MollyInstrument> makeMollySimulator(LogFn log, double speed, std::optional<uint64_t> seed) {
    Connection c;
    c.ns = QStringLiteral("urn:example:molly");
    c.user = QStringLiteral("user");
    auto m = std::make_unique<MollyInstrument>(c, std::make_unique<SimDevice>(c.ns, speed, seed), std::move(log), true);
    m->setSpeed(speed);
    return m;
}

}  // namespace lr
