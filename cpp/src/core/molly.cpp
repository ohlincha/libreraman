// Molly driver: SOAP messages, HTTPS transport, connection file, simulated device, Instrument adapter (molly.h).
#include "molly.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QLocale>
#include <QRegularExpression>
#include <QSslCertificate>
#include <QSslCipher>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QThread>
#include <QXmlStreamReader>
#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <filesystem>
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

namespace {

std::recursive_mutex& fileMutex() {             // all readers and writers of connection files, in this process
    static std::recursive_mutex m;
    return m;
}

bool isIpv4Literal(const QString& h) {
    const QStringList parts = h.split(QLatin1Char('.'));
    if (parts.size() != 4) return false;
    for (const QString& p : parts) {
        bool ok = false;
        const int v = p.toInt(&ok);
        if (!ok || p.isEmpty() || p.size() > 3 || v < 0 || v > 255) return false;
    }
    return true;
}

QString checkHostPort(const Connection& c) {
    if (!isValidHost(c.host)) return QStringLiteral("\"%1\" is not an address").arg(c.host);
    if (c.port < 1 || c.port > 65535) return QStringLiteral("port %1 is not 1-65535").arg(c.port);
    return {};
}

}  // namespace

bool isValidHost(const QString& h) {
    if (h.isEmpty() || h.size() > 253) return false;
    bool digitsAndDots = true;
    for (const QChar ch : h)
        if (!(ch.isDigit() && ch.unicode() < 128) && ch != QLatin1Char('.')) digitsAndDots = false;
    if (digitsAndDots) return isIpv4Literal(h);
    for (const QString& label : h.split(QLatin1Char('.'))) {
        if (label.isEmpty() || label.size() > 63 || label.startsWith(QLatin1Char('-')) || label.endsWith(QLatin1Char('-')))
            return false;
        for (const QChar ch : label)
            if (ch.unicode() >= 128 || !(ch.isLetterOrNumber() || ch == QLatin1Char('-'))) return false;
    }
    return true;
}

QByteArray connectionText(const Connection& c) {
    if (const QString why = checkHostPort(c); !why.isEmpty())
        throw Error(QStringLiteral("Connection file not written: %1.").arg(why).toStdString());
    QByteArray out = "[molly]\n";
    auto line = [&](const char* key, const QString& v) {
        if (v.contains(QLatin1Char('\n')) || v.contains(QLatin1Char('\r')))
            throw Error(QStringLiteral("Connection file not written: the %1 has a line break.").arg(QLatin1String(key)).toStdString());
        if (v != v.trimmed())
            throw Error(QStringLiteral("Connection file not written: the %1 starts or ends with a blank.")
                            .arg(QLatin1String(key)).toStdString());
        out += QByteArray(key) + '=' + v.toUtf8() + '\n';
    };
    line("host", c.host);
    line("port", QString::number(c.port));
    line("namespace", c.ns);
    line("user", c.user);
    line("password", c.password);
    if (!c.certSha256.isEmpty()) line("certificate_sha256", QString::fromLatin1(c.certSha256));
    return out;
}

Connection parseConnectionText(const QByteArray& text, const QString& path) {
    Connection c;
    c.path = path;
    const QString where = path.isEmpty() ? QStringLiteral("The connection file") : QStringLiteral("The connection file %1").arg(path);
    QString t = QString::fromUtf8(text);
    if (t.startsWith(QChar(0xFEFF))) t.remove(0, 1);
    bool inMolly = false;
    for (QString l : t.split(QLatin1Char('\n'))) {
        l = l.trimmed();
        if (l.isEmpty() || l.startsWith(QLatin1Char(';')) || l.startsWith(QLatin1Char('#'))) continue;
        if (l.startsWith(QLatin1Char('[')) && l.endsWith(QLatin1Char(']'))) {
            inMolly = l.mid(1, l.size() - 2).trimmed().compare(QLatin1String("molly"), Qt::CaseInsensitive) == 0;
            continue;
        }
        const qsizetype eq = l.indexOf(QLatin1Char('='));
        if (!inMolly || eq < 0) continue;
        const QString key = l.left(eq).trimmed().toLower(), v = l.mid(eq + 1).trimmed();
        if (key == QLatin1String("host")) c.host = v;
        else if (key == QLatin1String("port")) {
            bool ok = false;
            c.port = v.toInt(&ok);
            if (!ok) throw Error(QStringLiteral("%1 has an invalid port (%2).").arg(where, v).toStdString());
        } else if (key == QLatin1String("namespace")) c.ns = v;
        else if (key == QLatin1String("user")) c.user = v;
        else if (key == QLatin1String("password")) c.password = v;
        else if (key == QLatin1String("certificate_sha256")) c.certSha256 = v.toLatin1().toLower();
    }
    if (!c.complete()) throw Error(QStringLiteral("%1 has no namespace or user.").arg(where).toStdString());
    if (const QString why = checkHostPort(c); !why.isEmpty())
        throw Error(QStringLiteral("%1 is not usable: %2.").arg(where, why).toStdString());
    if (!std::all_of(c.certSha256.begin(), c.certSha256.end(), [](char ch) { return std::isxdigit(uchar(ch)) != 0; }))
        throw Error(QStringLiteral("%1 has an invalid certificate_sha256.").arg(where).toStdString());
    return c;
}

Connection readConnectionFile(const QString& path) {
    std::lock_guard<std::recursive_mutex> lk(fileMutex());
    if (!QFileInfo::exists(path))
        throw Error(QStringLiteral("No connection file at %1.").arg(path).toStdString());
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly))
        throw Error(QStringLiteral("Cannot read %1: %2").arg(path, in.errorString()).toStdString());
    return parseConnectionText(in.readAll(), path);
}

void writeConnectionFile(const Connection& c, const QString& path) {
    std::lock_guard<std::recursive_mutex> lk(fileMutex());
    const QByteArray text = connectionText(c);
    const QString dir = QFileInfo(path).absolutePath();
    QDir().mkpath(dir);
    const auto fail = [&](const QString& tmp, const QString& why) {
        if (!tmp.isEmpty()) QFile::remove(tmp);
        throw Error(QStringLiteral("Cannot write %1%2.").arg(QDir::toNativeSeparators(path), why).toStdString());
    };
    // a new file, owner-only from its creation (it holds the login), then moved over the old one
    const QString tmp = QDir(dir).filePath(QStringLiteral(".%1.%2.new").arg(QFileInfo(path).fileName())
                                               .arg(QCoreApplication::applicationPid()));
    QFile::remove(tmp);
    QFile f(tmp);
    const QFileDevice::Permissions priv = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    if (!f.open(QIODevice::WriteOnly | QIODevice::NewOnly, priv)) fail({}, QStringLiteral(": ") + f.errorString());
#else
    if (!f.open(QIODevice::WriteOnly | QIODevice::NewOnly)) fail({}, QStringLiteral(": ") + f.errorString());
    if (!f.setPermissions(priv)) fail(tmp, QStringLiteral(": cannot make it private"));
#endif
#if !defined(Q_OS_WIN)
    if (QFile::permissions(tmp) & (QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ReadOther |
                                   QFileDevice::WriteOther))
        fail(tmp, QStringLiteral(": cannot make it private"));
#endif
    if (f.write(text) != text.size() || !f.flush()) fail(tmp, QStringLiteral(": ") + f.errorString());
    f.close();
    std::error_code ec;
    std::filesystem::rename(std::filesystem::path(QDir::toNativeSeparators(tmp).toStdU16String()),
                            std::filesystem::path(QDir::toNativeSeparators(path).toStdU16String()), ec);
    if (ec) fail(tmp, QStringLiteral(": ") + QString::fromLocal8Bit(ec.message().c_str()));
}

Connection importConnectionFile(const QString& src, const QString& dst) {
    std::lock_guard<std::recursive_mutex> lk(fileMutex());
    Connection c = readConnectionFile(src);
    if (c.certSha256.isEmpty() && QFileInfo::exists(dst)) {
        try {
            c.certSha256 = readConnectionFile(dst).certSha256;      // same device: keep what was learned
        } catch (const Error&) {
        }
    }
    c.path = dst;
    writeConnectionFile(c, dst);
    return c;
}

Connection updateConnectionFile(const QString& path, const std::function<void(Connection&)>& change) {
    std::lock_guard<std::recursive_mutex> lk(fileMutex());
    Connection c = readConnectionFile(path);
    change(c);
    writeConnectionFile(c, path);
    return c;
}

void rememberCertificate(const QString& path, const Connection& used, const QByteArray& sha) {
    const QByteArray sha256 = sha.trimmed().toLower();
    std::lock_guard<std::recursive_mutex> lk(fileMutex());
    Connection f = readConnectionFile(path);
    if (f.host != used.host || f.port != used.port || f.ns != used.ns || f.user != used.user)
        throw Error("The connection file changed while connecting.");
    if (!f.certSha256.isEmpty() && f.certSha256 != sha256)
        throw Error("The connection file now holds another certificate.");
    if (f.certSha256 == sha256) return;
    f.certSha256 = sha256;
    writeConnectionFile(f, path);
}

void preferOpenSsl() {
    const QString ossl = QStringLiteral("openssl");
    if (QSslSocket::availableBackends().contains(ossl))   // (asking for the active one would fix the default)
        QSslSocket::setActiveBackend(ossl);
}

QString tlsProblem() {
    if (!QSslSocket::supportsSsl() || QSslSocket::activeBackend() != QLatin1String("openssl")) {
        return QStringLiteral("Molly needs TLS 1.0 through OpenSSL 3, which this installation lacks (TLS: %1). "
                              "Install OpenSSL 3 (see the manual) and start LibreRaman again.")
            .arg(QSslSocket::activeBackend().isEmpty() ? QStringLiteral("none") : QSslSocket::activeBackend());
    }
    return {};
}

// ---------------------------------------------------------------- messages

QByteArray envelope(const QString& ns, const QString& method, const QByteArray& inner) {
    const QByteArray m = method.toUtf8();
    return QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\"?><soap:Envelope xmlns:soap=\"") + kSoapNs +
           "\"><soap:Body><" + m + " xmlns=\"" + ns.toHtmlEscaped().toUtf8() + "\">" + inner + "</" + m +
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

bool refused(const QString& faultText, double seconds) {
    return faultText.trimmed().compare(QLatin1String("measurement failed"), Qt::CaseInsensitive) == 0 &&
           seconds >= 0 && seconds < kRefusedWithinS;
}

QString faultMessage(const QString& faultText, double seconds) {
    if (refused(faultText, seconds)) return QString::fromLatin1(kNotArmedMolly);
    const QString t = faultText.trimmed();
    return QStringLiteral("Molly: %1").arg(t.isEmpty() ? QStringLiteral("error") : t);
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
    const auto damaged = [] { throw Error("Molly sent a damaged answer (chunked coding)."); };
    QByteArray out;
    qsizetype i = 0;
    for (;;) {
        const qsizetype eol = body.indexOf("\r\n", i);
        if (eol < 0) damaged();                              // no terminating chunk
        const QByteArray size = body.mid(i, eol - i).split(';').first().trimmed();
        if (size.isEmpty() || size.size() > 8) damaged();    // (at most 4 GB per chunk)
        qint64 n = 0;
        for (char ch : size) {
            const int d = QByteArray("0123456789abcdef").indexOf(char(std::tolower(uchar(ch))));
            if (d < 0) damaged();
            n = n * 16 + d;
        }
        if (n == 0) return out;                              // last chunk (trailers ignored)
        const qsizetype data = eol + 2;
        if (n > body.size() - data - 2 || body.mid(data + n, 2) != "\r\n") damaged();
        out += body.mid(data, n);
        i = data + n + 2;
    }
}

// ---------------------------------------------------------------- HTTPS transport

HttpsTransport::HttpsTransport(Connection c, std::function<void(const QByteArray&)> onNew)
    : c_(std::move(c)), onNew_(std::move(onNew)) {
    c_.certSha256 = c_.certSha256.trimmed().toLower();
}

QByteArray HttpsTransport::certificate() const {
    std::lock_guard<std::mutex> lk(m_);
    return c_.certSha256;
}

QSsl::SslProtocol HttpsTransport::lastProtocol() const {
    std::lock_guard<std::mutex> lk(m_);
    return lastProtocol_;
}

namespace {

QString protocolName(QSsl::SslProtocol p) {
QT_WARNING_PUSH
QT_WARNING_DISABLE_DEPRECATED
    switch (p) {
    case QSsl::TlsV1_0: return QStringLiteral("TLS 1.0");
    case QSsl::TlsV1_1: return QStringLiteral("TLS 1.1");
    case QSsl::TlsV1_2: return QStringLiteral("TLS 1.2");
    case QSsl::TlsV1_3: return QStringLiteral("TLS 1.3");
    default: return QStringLiteral("unknown");
    }
QT_WARNING_POP
}

}  // namespace

HttpAnswer Transport::exchange(const QByteArray&, const QByteArray&, const QByteArray&, int, StopFlags) {
    throw Error("This connection cannot send that request.");
}

TlsInfo HttpsTransport::lastTls() const {
    std::lock_guard<std::mutex> lk(m_);
    return lastTls_;
}

QByteArray HttpsTransport::call(const QString& service, const QByteArray& soap, int timeoutMs, StopFlags stop) {
    const HttpAnswer a = exchange("POST", "/soap/" + service.toUtf8() + "?", soap, timeoutMs, stop);
    if (a.code == 401)
        throw HardwareError("Molly refused the login in the connection file.");
    if (a.code != 200) {
        throwIfFault(a.body);
        throw HardwareError(QStringLiteral("Molly answered HTTP %1.").arg(a.code).toStdString());
    }
    return a.body;
}

HttpAnswer HttpsTransport::exchange(const QByteArray& method, const QByteArray& target, const QByteArray& soap,
                                    int timeoutMs, StopFlags stop) {
    const QString where = QStringLiteral("%1:%2").arg(c_.host).arg(c_.port);
    if (!isValidHost(c_.host) || c_.port < 1 || c_.port > 65535)
        throw NetworkError(QStringLiteral("\"%1\" is not a usable address for Molly.").arg(where).toStdString());
    if (const QString p = tlsProblem(); !p.isEmpty()) throw HardwareError(p.toStdString());
    QSslSocket s;
    QSslConfiguration conf = QSslConfiguration::defaultConfiguration();
    conf.setPeerVerifyMode(QSslSocket::VerifyNone);   // checked below against the remembered certificate
    conf.setProtocol(QSsl::AnyProtocol);
    // The device speaks TLS 1.0 only (RSA key exchange, AES-256-CBC, SHA-1). Allow it for this connection, with
    // strong authenticated cipher suites only (no export, DES, RC4, MD5, PSK/SRP; the device must show its
    // certificate). SECLEVEL=0: OpenSSL 3 otherwise refuses TLS 1.0 and SHA-1.
    conf.setBackendConfigurationOption(QByteArrayLiteral("MinProtocol"), QByteArrayLiteral("TLSv1"));
    conf.setBackendConfigurationOption(QByteArrayLiteral("CipherString"), QByteArray(kCipherString));
    s.setSslConfiguration(conf);

    QElapsedTimer t;
    t.start();
    // connect and handshake, watching Stop and the time limit
    auto encrypted = [&] {
        while (!s.isEncrypted()) {
            if (stop()) {
                s.abort();
                throw Stopped();
            }
            if (t.elapsed() > std::min(timeoutMs, 10000))
                throw NetworkError(QStringLiteral("Molly did not answer at %1. Check the cable or Wi-Fi and the "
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
        throw NetworkError(QStringLiteral("Cannot reach Molly at %1: %2. Check the cable or Wi-Fi and the computer's "
                                           "network address (Help: Network set-up).")
                                .arg(where, s.errorString()).toStdString());

    const QSslCertificate peer = s.peerCertificate();
    if (peer.isNull()) {                         // nothing to recognise the device by: no login sent
        s.abort();
        throw HardwareError(QStringLiteral("The device at %1 shows no certificate; not connected.").arg(where).toStdString());
    }
    const QByteArray fp = peer.digest(QCryptographicHash::Sha256).toHex();
    {
        std::unique_lock<std::mutex> lk(m_);
        lastProtocol_ = s.sessionProtocol();
        const QSslCipher ci = s.sessionCipher();
        lastTls_ = {protocolName(s.sessionProtocol()), ci.name(), peer.subjectDisplayName(), peer.issuerDisplayName(),
                    peer.effectiveDate().toUTC().toString(Qt::ISODate), peer.expiryDate().toUTC().toString(Qt::ISODate),
                    fp};
        if (c_.certSha256.isEmpty()) {
            lk.unlock();
            try {
                if (onNew_) onNew_(fp);          // stored first: a pin that only lives here would be lost
            } catch (const std::exception& e) {
                s.abort();
                throw HardwareError(QStringLiteral("Molly's certificate could not be stored (%1); not connected.")
                                        .arg(QString::fromUtf8(e.what())).toStdString());
            }
            lk.lock();
            if (c_.certSha256.isEmpty()) c_.certSha256 = fp;
        }
        if (c_.certSha256 != fp) {
            s.abort();
            throw HardwareError(QStringLiteral("The device at %1 is not the Molly this computer knows (its certificate "
                                               "changed). If the instrument was replaced or serviced, choose Instrument > "
                                               "Forget Molly's certificate and connect again.")
                                    .arg(where).toStdString());
        }
    }

    const QByteArray auth = (c_.user + ':' + c_.password).toUtf8().toBase64();
    const bool post = method == "POST";
    QByteArray req = method + " " + target + " HTTP/1.1\r\n" + (post ? QByteArray("Content-Type: text/xml\r\n") : QByteArray()) +
                     "Authorization: Basic " + auth + "\r\n" +
                     (post ? "SOAPAction: \r\nContent-Length: " + QByteArray::number(soap.size()) + "\r\n" : QByteArray()) +
                     "Connection: close\r\nDate: " +
                     QLocale::c().toString(QDateTime::currentDateTimeUtc(), "ddd, dd MMM yyyy hh:mm:ss 'GMT'").toLatin1() +
                     "\r\nHost: " + where.toLatin1() + "\r\nUser-Agent: LibreRaman\r\n\r\n" + (post ? soap : QByteArray());
    // from the first byte written the device may act on the request: failures from here on are NoAnswer
    if (s.write(req) != req.size())
        throw NoAnswer(QStringLiteral("Could not send the request to Molly at %1: %2").arg(where, s.errorString()).toStdString());
    while (s.bytesToWrite() > 0 && s.state() == QAbstractSocket::ConnectedState) {
        if (stop()) {
            s.abort();
            throw Stopped();
        }
        if (t.elapsed() > timeoutMs)
            throw NoAnswer(QStringLiteral("Molly at %1 did not take the request in time.").arg(where).toStdString());
        s.waitForBytesWritten(100);
    }

    QByteArray in;
    for (;;) {                                   // read until the device closes (Connection: close)
        if (stop()) {
            s.abort();
            throw Stopped();
        }
        if (t.elapsed() > timeoutMs)
            throw NoAnswer(QStringLiteral("Molly at %1 did not finish its answer in time.").arg(where).toStdString());
        s.waitForReadyRead(100);
        in += s.readAll();
        if (s.state() == QAbstractSocket::UnconnectedState) {
            in += s.readAll();
            break;
        }
    }
    if (stop()) throw Stopped();                 // Stop during the last wait: the answer is not used
    const qsizetype he = in.indexOf("\r\n\r\n");
    if (he < 0) throw NoAnswer(QStringLiteral("Molly at %1 closed the connection without an answer.").arg(where).toStdString());
    const QByteArray head = in.left(he);
    QByteArray body = in.mid(he + 4);
    if (head.toLower().contains("transfer-encoding: chunked")) {
        try {
            body = dechunk(body);
        } catch (const Error& e) {
            throw NoAnswer(e.what());            // incomplete: the device may have acted on the request
        }
    } else {
        for (const QByteArray& line : head.split('\n')) {
            const QByteArray l = line.trimmed().toLower();
            if (!l.startsWith("content-length:")) continue;
            bool ok = false;
            const qint64 n = l.mid(15).trimmed().toLongLong(&ok);
            if (ok && body.size() < n)
                throw NoAnswer(QStringLiteral("Molly at %1 sent an incomplete answer (%2 of %3 bytes).")
                                   .arg(where).arg(body.size()).arg(n).toStdString());
        }
    }
    const QList<QByteArray> status = head.left(head.indexOf("\r\n")).split(' ');
    return {status.size() > 1 ? status[1].toInt() : 0, head, body};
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

QByteArray SimDevice::call(const QString& service, const QByteArray& soap, int timeoutMs, StopFlags stop) {
    const Node root = parseXml(soap);
    const Node* body = root.find(QStringLiteral("Body"));
    if (!body || body->kids.empty()) throw Error("simulator: no SOAP body");
    const QString method = body->kids.front().name;
    if (unreachable_) throw NetworkError("Cannot reach Molly (simulated): no network.");
    {
        std::lock_guard<std::mutex> lk(m_);
        calls_ << service + "/" + method;
    }
    const bool measuring = method == QLatin1String("MeasureSample");
    auto sleep = [&](double s) {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < s * 1000.0 / speed_) {
            if (stop()) throw Stopped();
            if (t.elapsed() > timeoutMs) throw NoAnswer("Molly (simulated) did not answer in time.");
            if (measuring && cancelled_) return false;   // (only a measurement is ended by a cancel)
            QThread::msleep(5);
        }
        return true;
    };
    auto fault = [&](const char* text) {
        return QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\"?><soap:Envelope xmlns:soap=\"") + kSoapNs +
               "\"><soap:Body><soap:Fault><soap:Code><soap:Value>soap:Receiver</soap:Value></soap:Code><soap:Reason>"
               "<soap:Text>" + text + "</soap:Text></soap:Reason></soap:Fault></soap:Body></soap:Envelope>";
    };
    if (strict_ && !soap.contains(("xmlns=\"" + ns_ + "\"").toUtf8()))
        return faultNames_ ? fault(("Namespace mismatch: expected " + ns_).toUtf8().constData()) : fault("unknown namespace");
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
    if (failNext_.exchange(false) || !armed_) {
        sleep(0.7);
        return fault("measurement failed");
    }
    if (integ <= 0) integ = 750;
    if (scans <= 0) scans = 1;
    const double acq = double(integ) * double(scans) / 1000.0;
    if (!sleep(2.0 + 11.0 * acq)) return fault("measurement cancelled");
    if (dropNext_.exchange(false)) {             // the device measured; the answer is lost on the way
        cancelled_ = false;
        throw NoAnswer("Molly (simulated) closed the connection without an answer.");
    }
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
         QByteArray::number(scans) + "</scans><totalAcquisitionTime>" + QByteArray::number(qint64(integ) * scans) +
         "</totalAcquisitionTime><flags>0</flags><error>0</error></MeasureSampleResult>";
    return envelope(ns_, "MeasureSampleResponse", r);
}

HttpAnswer SimDevice::exchange(const QByteArray& method, const QByteArray& target, const QByteArray& body,
                               int timeoutMs, StopFlags stop) {
    if (unreachable_) throw NetworkError("Cannot reach Molly (simulated): no network.");
    const auto answer = [](int code, const QByteArray& reason, const QByteArray& b) {
        return HttpAnswer{code, "HTTP/1.1 " + QByteArray::number(code) + " " + reason +
                                    "\r\nContent-Type: text/xml; charset=utf-8\r\nContent-Length: " +
                                    QByteArray::number(b.size()) + "\r\nConnection: close",
                          b};
    };
    if (method == "GET") {
        {
            std::lock_guard<std::mutex> lk(m_);
            calls_ << QStringLiteral("GET ") + QString::fromUtf8(target);
        }
        if (target != "/soap/Info?wsdl" || wsdl_ == Wsdl::NotFound) return answer(404, "Not Found", {});
        if (wsdl_ == Wsdl::Fault)
            return answer(500, "Internal Server Error",
                          QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\"?><soap:Envelope xmlns:soap=\"") + kSoapNs +
                              "\"><soap:Body><soap:Fault><faultcode>soap:Client</faultcode><faultstring>HTTP GET method "
                              "not implemented</faultstring></soap:Fault></soap:Body></soap:Envelope>");
        const QByteArray ns = ns_.toHtmlEscaped().toUtf8();
        return answer(200, "OK",
                      "<?xml version=\"1.0\" encoding=\"UTF-8\"?><definitions name=\"Info\" targetNamespace=\"" + ns +
                          "\" xmlns:tns=\"" + ns + "\" xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\" "
                          "xmlns:soap=\"http://schemas.xmlsoap.org/wsdl/soap/\" xmlns=\"http://schemas.xmlsoap.org/wsdl/\">"
                          "<types><xsd:schema targetNamespace=\"" + ns + "\" elementFormDefault=\"qualified\">"
                          "<xsd:element name=\"GetDeviceStatus\"><xsd:complexType><xsd:sequence/></xsd:complexType>"
                          "</xsd:element></xsd:schema></types><portType name=\"InfoPortType\"><operation "
                          "name=\"GetDeviceStatus\"/></portType></definitions>");
    }
    if (method != "POST" || !target.startsWith("/soap/") || !target.endsWith("?")) return answer(404, "Not Found", {});
    const QString service = QString::fromUtf8(target.mid(6, target.size() - 7));
    const QByteArray b = call(service, body, timeoutMs, stop);
    return b.contains("Fault>") ? answer(500, "Internal Server Error", b) : answer(200, "OK", b);
}

// ---------------------------------------------------------------- first connection: the namespace

bool isStatusAnswer(const QByteArray& soap) {
    if (soap.contains("Fault>")) return false;
    try {
        parseStatus(soap);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

namespace {

bool standardNs(const QString& ns) {
    return ns.isEmpty() || ns.startsWith(QLatin1String("http://schemas.xmlsoap.org/")) ||
           ns.startsWith(QLatin1String("http://www.w3.org/")) || ns.startsWith(QLatin1String("https://www.w3.org/"));
}

}  // namespace

QStringList wsdlNamespaces(const QByteArray& wsdl) {
    QStringList specific, general;
    QXmlStreamReader r(wsdl);
    QStringList schemaNs;              // targetNamespace of the enclosing schemas
    QString operation;                 // enclosing operation's name
    int depth = 0, opDepth = -1;
    while (!r.atEnd()) {
        const auto t = r.readNext();
        if (t == QXmlStreamReader::StartElement) {
            ++depth;
            const QString n = r.name().toString();
            const auto a = r.attributes();
            if (n == QLatin1String("definitions")) general << a.value(QLatin1String("targetNamespace")).toString().trimmed();
            if (n == QLatin1String("schema")) schemaNs << a.value(QLatin1String("targetNamespace")).toString().trimmed();
            if (n == QLatin1String("element") && a.value(QLatin1String("name")) == QLatin1String("GetDeviceStatus") &&
                !schemaNs.isEmpty())
                specific << schemaNs.back();
            if (n == QLatin1String("operation")) {
                operation = a.value(QLatin1String("name")).toString();
                opDepth = depth;
            }
            if (n == QLatin1String("body") && operation == QLatin1String("GetDeviceStatus") && a.hasAttribute(QLatin1String("namespace")))
                specific << a.value(QLatin1String("namespace")).toString().trimmed();
        } else if (t == QXmlStreamReader::EndElement) {
            if (r.name() == QLatin1String("schema") && !schemaNs.isEmpty()) schemaNs.removeLast();
            if (depth == opDepth) {
                operation.clear();
                opDepth = -1;
            }
            --depth;
        }
    }
    if (r.hasError()) return {};
    QStringList out;
    for (const QString& ns : specific + general)
        if (!standardNs(ns) && !out.contains(ns)) out << ns;
    return out;
}

QString faultNamespace(const QByteArray& soap, const QStringList& sent) {
    if (!soap.contains("Fault>")) return {};
    QString text;
    try {
        std::function<void(const Node&)> all = [&](const Node& n) {
            text += n.text + QLatin1Char(' ');
            for (const Node& k : n.kids) all(k);
        };
        const Node root = parseXml(soap);
        if (const Node* f = root.find(QStringLiteral("Fault"))) all(*f);
    } catch (const std::exception&) {
        return {};
    }
    static const QRegularExpression re(QStringLiteral(R"((?:urn:|https?://)[^\s"'<>]+)"));
    for (auto it = re.globalMatch(text); it.hasNext();) {
        QString ns = it.next().captured(0);
        while (!ns.isEmpty() && QStringLiteral(".,;:)]'").contains(ns.back())) ns.chop(1);
        if (!standardNs(ns) && !sent.contains(ns) && ns.size() > 6) return ns;
    }
    return {};
}

Discovery discoverNamespace(Transport& t, StopFlags stop) {
    const auto refused = [](const HttpAnswer& a) {
        if (a.code == 401) throw HardwareError("Molly refused the user name or password.");
    };
    const auto statusWith = [&](const QString& ns) {
        const HttpAnswer a = t.exchange("POST", "/soap/Info?", envelope(ns, QStringLiteral("GetDeviceStatus")), 15000, stop);
        refused(a);
        return a;
    };
    // (a) a device that ignores the namespace answers the placeholder
    const HttpAnswer first = statusWith(kPlaceholderNs);
    if (first.code == 200 && isStatusAnswer(first.body)) return {kPlaceholderNs, QStringLiteral("ignored"), {}};
    const QString named = faultNamespace(first.body, {kPlaceholderNs});
    // (b) its WSDL; then the namespace named in (a)'s fault
    const HttpAnswer wsdl = t.exchange("GET", "/soap/Info?wsdl", {}, 15000, stop);
    refused(wsdl);
    QList<std::pair<QString, QString>> tries;
    if (wsdl.code == 200)
        for (const QString& ns : wsdlNamespaces(wsdl.body)) tries.append({ns, QStringLiteral("wsdl")});
    if (!named.isEmpty() && std::none_of(tries.begin(), tries.end(), [&](const auto& p) { return p.first == named; }))
        tries.append({named, QStringLiteral("fault")});
    for (const auto& [ns, how] : tries.mid(0, 3)) {    // each confirmed with one GetDeviceStatus
        const HttpAnswer a = statusWith(ns);
        if (a.code == 200 && isStatusAnswer(a.body)) return {ns, how, {}};
    }
    return {{}, {}, QStringLiteral("Molly did not reveal its service namespace.")};
}

// ---------------------------------------------------------------- connection test (temporary, see molly.h)

QString probeReport(const QString& where, const TlsInfo& tls, const HttpAnswer& wsdl, const QString& wsdlError,
                    const HttpAnswer& status, const QString& statusError) {
    constexpr qsizetype kCap = 200 * 1024;
    QString o;
    o += QStringLiteral("Molly connection test, %1\nAddress: %2\n\n")
             .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODate), where);
    o += QStringLiteral("TLS: %1, cipher %2\nCertificate subject: %3\nCertificate issuer: %4\nValid: %5 to %6\n"
                        "SHA-256: %7\n")
             .arg(tls.protocol.isEmpty() ? QStringLiteral("-") : tls.protocol, tls.cipher, tls.subject, tls.issuer,
                  tls.notBefore, tls.notAfter, QString::fromLatin1(tls.sha256));
    const auto part = [&](const QString& title, const HttpAnswer& a, const QString& err) {
        o += QStringLiteral("\n==== %1\n").arg(title);
        if (!err.isEmpty()) {
            o += QStringLiteral("No answer: %1\n").arg(err);
            return;
        }
        // the device's answer only (never the request, which holds the login)
        o += QString::fromUtf8(a.head).replace(QStringLiteral("\r\n"), QStringLiteral("\n")) + QStringLiteral("\n\n");
        o += QString::fromUtf8(a.body.left(kCap));
        if (a.body.size() > kCap) o += QStringLiteral("\n[... %1 more bytes not shown]").arg(a.body.size() - kCap);
        o += QLatin1Char('\n');
    };
    part(QStringLiteral("1. GET /soap/Info?wsdl"), wsdl, wsdlError);
    part(QStringLiteral("2. POST /soap/Info? GetDeviceStatus (namespace %1)").arg(kProbeNs), status, statusError);

    o += QStringLiteral("\n==== Result\n");
    QStringList found;
    if (wsdlError.isEmpty()) {
        const QStringList ns = wsdl.code == 200 ? wsdlNamespaces(wsdl.body) : QStringList();
        if (!ns.isEmpty()) found << ns;
        o += ns.isEmpty() ? QStringLiteral("WSDL: none (HTTP %1).\n").arg(wsdl.code)
                          : QStringLiteral("WSDL: namespace %1.\n").arg(ns.join(QStringLiteral(", ")));
    }
    if (statusError.isEmpty()) {
        if (status.code == 401) o += QStringLiteral("Status request: the user name or password was refused.\n");
        else if (status.code == 200 && isStatusAnswer(status.body))
            o += QStringLiteral("Status request: answered with another namespace: the device ignores the namespace.\n");
        else if (const QString n = faultNamespace(status.body, {kProbeNs}); !n.isEmpty()) {
            o += QStringLiteral("Status request: refused; the fault names namespace %1.\n").arg(n);
            found << n;
        } else
            o += QStringLiteral("Status request: refused (HTTP %1); no namespace named.\n").arg(status.code);
    }
    if (!wsdlError.isEmpty() && !statusError.isEmpty())
        o += QStringLiteral("Molly did not answer: check the address and the network (Help > Molly network set-up).\n");
    else if (status.code == 200 && isStatusAnswer(status.body))
        o += QStringLiteral("A first connection without a connection file will work.\n");
    else if (!found.isEmpty())
        o += QStringLiteral("A first connection without a connection file will probably work.\n");
    else
        o += QStringLiteral("A connection file is needed.\n");
    return o;
}

ProbeResult runProbe(Transport& t, const QString& where, const QString& user, const QString& password, StopFlags stop) {
    HttpAnswer wsdl, status;
    QString wsdlErr, statusErr;
    const auto attempt = [&](const QByteArray& method, const QByteArray& body, HttpAnswer& a, QString& err) {
        try {
            a = t.exchange(method, method == "GET" ? "/soap/Info?wsdl" : "/soap/Info?", body, 15000, stop);
        } catch (const Stopped&) {
            throw;
        } catch (const std::exception& e) {
            err = QString::fromUtf8(e.what());
        }
    };
    attempt("GET", {}, wsdl, wsdlErr);
    attempt("POST", envelope(kProbeNs, QStringLiteral("GetDeviceStatus")), status, statusErr);
    const auto* https = dynamic_cast<const HttpsTransport*>(&t);
    ProbeResult r;
    r.report = probeReport(where, https ? https->lastTls() : TlsInfo{}, wsdl, wsdlErr, status, statusErr);
    // the device should never echo the login; removed in case it does
    if (password.size() >= 3) r.report.replace(password, QStringLiteral("[password]"));
    r.report.replace(QString::fromLatin1((user + ':' + password).toUtf8().toBase64()), QStringLiteral("[login]"));
    r.answeredBoth = wsdlErr.isEmpty() && statusErr.isEmpty();
    return r;
}

ProbeResult runProbe(const QString& host, int port, const QString& user, const QString& password, StopFlags stop) {
    Connection c;
    c.host = host;
    c.port = port;
    c.user = user;
    c.password = password;
    HttpsTransport t(c, [](const QByteArray&) {});      // the first certificate is accepted (and kept for request 2)
    return runProbe(t, QStringLiteral("%1:%2").arg(host).arg(port), user, password, stop);
}

// ---------------------------------------------------------------- client

DeviceStatus Client::status(StopFlags stop) {
    return parseStatus(t_->call(QStringLiteral("Info"), envelope(ns_, QStringLiteral("GetDeviceStatus")), 15000, stop));
}

DeviceStatus Client::statusUpdate(const DeviceStatus& known, StopFlags stop) {
    return parseStatus(t_->call(QStringLiteral("Info"),
                                envelope(ns_, QStringLiteral("GetDeviceStatusUpdate"), "<status>" + known.xml + "</status>"),
                                70000, stop));
}

QStringList Client::validationList() {
    return parseValues(t_->call(QStringLiteral("OVP"), envelope(ns_, QStringLiteral("GetValidationList")), 15000));
}

int measureTimeoutMs(int integrationMs, int scans) {
    // seen: wall time ~ 2 s + 11 x acquisition (six excitations); half as much again and a minute to spare
    const double acq = double(integrationMs > 0 ? integrationMs : 750) * double(scans > 0 ? scans : 1) / 1000.0;
    const double ms = 1000.0 * (60.0 + 1.5 * (2.0 + 11.0 * acq));
    return ms >= double(INT_MAX) ? INT_MAX : int(ms);
}

Result Client::measure(const MeasureParams& p, StopFlags stop) {
    const QByteArray body = t_->call(QStringLiteral("Measurement"), measureRequest(ns_, p),
                                     measureTimeoutMs(p.integrationMs, p.scans), stop);
    try {
        return parseResult(body);
    } catch (const HardwareError&) {              // the device's fault
        throw;
    } catch (const Error& e) {                    // cut off (no end of the answer): as if no answer came
        if (!body.contains("MeasureSampleResponse>")) throw NoAnswer(e.what());
        throw;
    }
}

void Client::cancel(StopFlags stop) {
    const QByteArray body = t_->call(QStringLiteral("Measurement"), envelope(ns_, QStringLiteral("CancelMeasurement")),
                                     15000, stop);
    throwIfFault(body);
    const Node root = parseXml(body);             // throws Error for a damaged or empty answer
    const Node* b = root.find(QStringLiteral("Body"));
    if (!b || b->kids.empty()) throw Error("Molly did not confirm the cancel.");
}

}  // namespace lr::molly

// ==================================================================== Instrument adapter

namespace lr {

using namespace molly;

namespace {
LogFn serialised(LogFn log) {                     // the keepalive thread logs too
    if (!log) return log;
    auto m = std::make_shared<std::mutex>();
    return [m, log = std::move(log)](const QString& s) {
        std::lock_guard<std::mutex> lk(*m);
        log(s);
    };
}
}  // namespace

MollyInstrument::MollyInstrument(Connection c, std::unique_ptr<Transport> t, LogFn log, bool simulated)
    : Instrument(defaultCalibration(), serialised(std::move(log))), c_(c), client_(c.ns, std::move(t)),
      simulated_(simulated) {
    kaClock_.start();
}

MollyInstrument::~MollyInstrument() { stopKeepalive(); }

void MollyInstrument::stopKeepalive() {
    std::thread t;
    {
        std::lock_guard<std::mutex> lk(kaM_);
        closing_ = true;                          // ends a running check at its next look at the flag
        t = std::move(ka_);
    }
    if (t.joinable()) t.join();
}

void MollyInstrument::keepalive() {
    // called from the GUI's poll: never waits for the network here
    std::lock_guard<std::mutex> lk(kaM_);
    const qint64 now = kaClock_.elapsed();
    if (closing_ || measuring_ || kaRunning_ || now - kaLast_ < kaIntervalMs_) return;
    const bool healthy = healthy_;
    if (!healthy && !unknown_) return;            // lost: only a cancel of a measurement in an unknown state
    if (ka_.joinable()) ka_.join();               // the previous check has finished (kaRunning_ false)
    kaLast_ = now;
    kaRunning_ = true;
    ka_ = std::thread([this, healthy] {
        try {
            if (unknown_) {
                std::unique_lock<std::mutex> op(opM_, std::try_to_lock);   // never while a measurement runs
                if (op && !measuring_) cancelBestEffort(QStringLiteral("earlier measurement"), &closing_);
            }
            if (healthy) {
                const DeviceStatus s = client_.status(&closing_);
                std::lock_guard<std::mutex> lk(m_);
                status_ = s;
            }
        } catch (const Stopped&) {
        } catch (const NetworkError& e) {
            lost(QString::fromUtf8(e.what()));
        } catch (const std::exception& e) {
            log(QStringLiteral("Molly: status check: %1").arg(QString::fromUtf8(e.what())));
        }
        kaRunning_ = false;
    });
}

void MollyInstrument::lost(const QString& why) {
    {
        std::lock_guard<std::mutex> lk(m_);
        healthError_ = why;
    }
    healthy_ = false;
}

void MollyInstrument::cancelBestEffort(const QString& why, StopFlags stop) {
    try {
        client_.cancel(stop);
        if (unknown_.exchange(false)) log(QStringLiteral("Molly: measurement cancelled (%1)").arg(why));
        if (!measuring_) laserOn_ = false;
    } catch (const Stopped&) {                    // (closing: close() sends its own cancel)
    } catch (const std::exception& e) {
        unknown_ = true;
        laserOn_ = true;
        log(QStringLiteral("Molly: cancel not confirmed (%1): %2. The lasers' state is unknown: check the instrument.")
                .arg(why, QString::fromUtf8(e.what())));
    }
}

void MollyInstrument::connect() {
    DeviceStatus s = client_.status();
    {
        std::lock_guard<std::mutex> lk(m_);
        status_ = s;
    }
    {
        std::lock_guard<std::mutex> lk(kaM_);
        closing_ = false;
        healthy_ = true;
        kaLast_ = kaClock_.elapsed();             // just checked
    }
    channel_ = kChannel;
    auto state = [](int st, const QString& date) {
        return st == 2 ? QStringLiteral("passed %1").arg(date.left(10)).trimmed() : QStringLiteral("not passed");
    };
    log(QStringLiteral("Connected to Molly%1 (S/N %2, firmware %3); qualification: OQ %4, PQ %5")
            .arg(simulated_ ? QStringLiteral(" (simulator)") : QString(), s.serial, s.firmware,
                 state(s.ovp.oqStatus, s.ovp.oqDate), state(s.ovp.pqStatus, s.ovp.pqDate)));
}

void MollyInstrument::initialize(const ProgressFn& progress) {
    channel_ = kChannel;
    if (progress) progress(1.0);
}

Status MollyInstrument::status() {
    if (!healthy_) {
        std::lock_guard<std::mutex> lk(m_);
        throw NetworkError(healthError_.toStdString());
    }
    Status s;
    // Molly cannot be asked: armed as the last measurement showed (refused: not armed), unknown before the first
    const Arm a = arm();
    s.armed = a == Arm::Armed;
    s.armKnown = a != Arm::Unknown;
    s.armInferred = true;
    s.compartment_open = false;
    s.channel = channel_;
    s.laser_on = measuring_ || unknown_;  // unknown after a lost answer: shown as on until a cancel succeeds
    s.spectrometers = {kChannel};
    return s;
}

QString MollyInstrument::serial() {
    std::lock_guard<std::mutex> lk(m_);
    return status_.serial;
}

void MollyInstrument::setTip(const QString& tip) {
    std::lock_guard<std::mutex> lk(m_);
    tip_ = tip;
}

Vec MollyInstrument::dark(double, int) {
    throw Error("Molly removes the background itself; there are no dark frames.");
}

Spectrum MollyInstrument::acquire(const AcquireOptions& o) {
    abort_ = false;
    return measureOne(o);
}

Spectrum MollyInstrument::measureOne(const AcquireOptions& o) {
    const bool automatic = o.exposure_s == 0;    // (averages then ignored)
    if (!automatic && (!std::isfinite(o.exposure_s) || o.exposure_s < 0.001 || o.exposure_s > kMaxIntegrationS + 1e-9 ||
                       o.averages < 1 || o.averages > kMaxScans))
        throw Error(QStringLiteral("Molly: integration 0.001-%1 s and 1-%2 scans, or automatic.")
                        .arg(kMaxIntegrationS).arg(kMaxScans).toStdString());
    MeasureParams p;
    p.integrationMs = automatic ? 0 : std::max(1, int(std::lround(o.exposure_s * 1000.0)));
    p.scans = automatic ? 0 : o.averages;
    {
        std::lock_guard<std::mutex> lk(m_);
        p.tip = tip_;
    }
    const StopFlags stop(o.stop, &abort_);        // Stop or laserOffNow()
    std::unique_lock<std::mutex> op(opM_, std::defer_lock);
    while (!op.try_lock()) {                      // a keepalive cancel is under way (at most its time limit)
        if (stop()) throw Stopped();
        QThread::msleep(10);
    }
    measuring_ = true;
    laserOn_ = true;
    Result r;
    QElapsedTimer took;
    took.start();
    try {
        try {
            r = client_.measure(p, stop);
        } catch (const NetworkError&) {
            throw;
        } catch (const HardwareError& e) {        // a fault: the device's text, made specific where it can be
            QString text = QString::fromUtf8(e.what());
            if (!text.startsWith(QLatin1String("Molly: "))) throw;   // not a fault (login, HTTP status, …)
            text = text.mid(7);
            const double t = double(took.elapsed()) / 1000.0;
            if (refused(text, t)) {
                arm_ = int(Arm::NotArmed);
                log(QStringLiteral("Molly: \"%1\" after %2 s (not armed)").arg(text).arg(t, 0, 'f', 1));
                throw NotArmed(kNotArmedMolly);
            }
            throw HardwareError(faultMessage(text, t).toStdString());
        }
    } catch (const Stopped&) {                    // Stop: this thread cancels (the only path that does)
        measuring_ = false;
        cancelBestEffort(QStringLiteral("stopped"));
        laserOn_ = unknown_.load();
        throw;
    } catch (const NoAnswer& e) {                 // sent, answer lost: the device may still be measuring
        log(QStringLiteral("Molly: no answer to the measurement (%1)").arg(QString::fromUtf8(e.what())));
        measuring_ = false;
        cancelBestEffort(QStringLiteral("answer lost"));
        laserOn_ = unknown_.load();
        lost(QString::fromUtf8(e.what()));
        throw;
    } catch (const NetworkError& e) {             // not sent: nothing new runs on the device
        measuring_ = false;
        laserOn_ = unknown_.load();
        lost(QString::fromUtf8(e.what()));
        throw;
    } catch (...) {                               // the device answered (fault, damaged result)
        measuring_ = false;
        unknown_ = false;                         // it answered: nothing of an earlier measurement runs
        laserOn_ = false;
        throw;
    }
    measuring_ = false;
    unknown_ = false;
    laserOn_ = false;
    arm_ = int(Arm::Armed);                       // it measured: the laser was armed
    op.unlock();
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
    s.model = QStringLiteral("Molly");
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
    abort_ = false;                               // (laserOffNow() between two spectra ends the run too)
    while (more() && !(o.stop && *o.stop) && !abort_) {
        Spectrum s;
        try {
            s = measureOne(o);
        } catch (const Stopped&) {
            return;
        }
        each(s);
    }
}

void MollyInstrument::laserOffNow() {
    // Never blocks: the measuring thread sees abort_ (watched next to its stop flag) and sends the cancel itself.
    abort_ = true;
}

Vec MollyInstrument::pixelNumbers(int) const {
    std::lock_guard<std::mutex> lk(m_);
    Vec v(last_.spectrum.x.size());
    for (size_t i = 0; i < v.size(); ++i) v[i] = double(i);
    return v;
}

void MollyInstrument::close(bool) {
    abort_ = true;
    stopKeepalive();
    if (measuring_ || unknown_)                   // (normally the measuring thread has cancelled already)
        cancelBestEffort(QStringLiteral("closing"));
}

DeviceStatus MollyInstrument::deviceStatus() const {
    std::lock_guard<std::mutex> lk(m_);
    return status_;
}

Result MollyInstrument::lastResult() const {
    std::lock_guard<std::mutex> lk(m_);
    return last_;
}

void MollyInstrument::simSetArmed(bool on) {
    if (auto* d = dynamic_cast<SimDevice*>(client_.transport())) d->setArmed(on);
}

void MollyInstrument::simSetTip(const QString& tip) {
    if (auto* d = dynamic_cast<SimDevice*>(client_.transport())) d->setTip(tip);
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
