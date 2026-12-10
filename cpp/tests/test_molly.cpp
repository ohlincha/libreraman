// Molly driver (core/molly.h): messages byte for byte as the device expects them, parsing of its answers, the
// simulated device, and the HTTPS transport against a local TLS 1.0-only server (certificate from openssl; the
// test is skipped without the openssl command unless LIBRERAMAN_REQUIRE_TLS_TEST is set, as CI does for the
// deployed installers). Namespace and login here are made up.
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QProcess>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>
#include <functional>
#include <future>

#include "core/errors.h"
#include "core/fileio.h"
#include "core/molly.h"

#if !defined(Q_OS_WIN)
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace lr;
using namespace lr::molly;

namespace {

const QString kNs = QStringLiteral("urn:example:molly");

// How a call made in another thread ended; nothing it throws may escape the thread (that would end the test run).
template <class F>
QString outcome(F&& f) {
    try {
        f();
        return QStringLiteral("finished");
    } catch (const Stopped&) {
        return QStringLiteral("stopped");
    } catch (const std::exception& e) {
        return QStringLiteral("error: ") + QString::fromUtf8(e.what());
    } catch (...) {
        return QStringLiteral("error");
    }
}

// The simulated device has taken the measurement request (only then may a test cut the network).
bool measuring(const SimDevice* dev) { return dev->calls().contains(QStringLiteral("Measurement/MeasureSample")); }

QByteArray statusXml(const char* name) {
    return envelope(kNs, QString::fromLatin1(name) + "Response",
                    QByteArray("<") + name + "Result><serialNumber>X1</serialNumber><firmwareVersion>2.0</firmwareVersion>"
                    "<softwareVersion>s</softwareVersion><bootVersion>1.0\n</bootVersion><model>m</model><ovpStatus>"
                    "<oqStatus>2</oqStatus><oqTestDate>2026-12-09T16:38:04.000</oqTestDate><oqValidityPeriod>63158400"
                    "</oqValidityPeriod><pqStatus>1</pqStatus><pqTestDate></pqTestDate><pqValidityPeriod>0"
                    "</pqValidityPeriod></ovpStatus></" + name + "Result>");
}

// A TLS server in its own thread that answers every request with `reply` and records the requests.
class TlsServer : public QThread {
public:
    TlsServer(QSslCertificate cert, QSslKey key, QByteArray reply, bool tls10Only, QByteArray cipher = "AES256-SHA")
        : cert_(std::move(cert)), key_(std::move(key)), reply_(std::move(reply)), tls10_(tls10Only),
          cipher_(std::move(cipher)) {}
    quint16 port() { return portFuture_.get(); }
    void setAnswer(std::function<QByteArray(const QByteArray& request)> f) { answer_ = std::move(f); }  // (before start)
    QList<QByteArray> requests() {
        std::lock_guard<std::mutex> lk(m_);
        return requests_;
    }

protected:
    void run() override {
        QSslServer srv;
        QSslConfiguration conf = QSslConfiguration::defaultConfiguration();
        if (!cert_.isNull()) {
            conf.setLocalCertificate(cert_);
            conf.setPrivateKey(key_);
        }
        conf.setPeerVerifyMode(QSslSocket::VerifyNone);
        conf.setProtocol(QSsl::AnyProtocol);
        if (tls10_) {                         // like the device: TLS 1.0, RSA key exchange, AES-256-CBC-SHA
            conf.setBackendConfigurationOption("MinProtocol", "TLSv1");
            conf.setBackendConfigurationOption("MaxProtocol", "TLSv1");
            conf.setBackendConfigurationOption("CipherString", cipher_ + ":@SECLEVEL=0");
        }
        srv.setSslConfiguration(conf);
        QObject::connect(&srv, &QSslServer::pendingConnectionAvailable, [&] {
            while (QTcpSocket* t = srv.nextPendingConnection()) {
                auto* s = static_cast<QSslSocket*>(t);
                auto buf = std::make_shared<QByteArray>();
                QObject::connect(s, &QSslSocket::readyRead, [this, s, buf] {
                    *buf += s->readAll();
                    const int he = buf->indexOf("\r\n\r\n");
                    if (he < 0) return;
                    const QByteArray head = buf->left(he).toLower();
                    const int at = head.indexOf("content-length:");
                    const int cl = at < 0 ? 0 : head.mid(at + 15).split('\r').first().trimmed().toInt();
                    if (buf->size() < he + 4 + cl) return;
                    {
                        std::lock_guard<std::mutex> lk(m_);
                        requests_ << *buf;
                    }
                    s->write(answer_ ? answer_(*buf) : reply_);
                    s->disconnectFromHost();
                });
            }
        });
        if (!srv.listen(QHostAddress::LocalHost, 0)) {
            portPromise_.set_value(0);
            return;
        }
        portPromise_.set_value(srv.serverPort());
        exec();
    }

private:
    QSslCertificate cert_;
    QSslKey key_;
    QByteArray reply_;
    bool tls10_;
    QByteArray cipher_;
    std::function<QByteArray(const QByteArray&)> answer_;
    std::promise<quint16> portPromise_;
    std::future<quint16> portFuture_ = portPromise_.get_future();
    std::mutex m_;
    QList<QByteArray> requests_;
};

// A self-signed certificate made by the openssl command (false: no openssl; the caller skips or fails).
bool makeCert(const QTemporaryDir& d, QSslCertificate& cert, QSslKey& key) {
    if (QStandardPaths::findExecutable("openssl").isEmpty()) return false;
    QProcess p;
    p.start("openssl", {"req", "-x509", "-newkey", "rsa:2048", "-nodes", "-subj", "/CN=molly-test", "-days", "2",
                        "-keyout", d.filePath("k.pem"), "-out", d.filePath("c.pem")});
    if (!p.waitForFinished(30000) || p.exitCode() != 0) return false;
    QFile cf(d.filePath("c.pem")), kf(d.filePath("k.pem"));
    if (!cf.open(QIODevice::ReadOnly) || !kf.open(QIODevice::ReadOnly)) return false;
    cert = QSslCertificate(cf.readAll());
    key = QSslKey(kf.readAll(), QSsl::Rsa);
    return !cert.isNull() && !key.isNull();
}

QByteArray httpAnswer(int code, const QByteArray& body) {
    return "HTTP/1.1 " + QByteArray::number(code) + (code == 200 ? " OK" : " Error") +
           "\r\nContent-Type: text/xml\r\nContent-Length: " + QByteArray::number(body.size()) +
           "\r\nConnection: close\r\n\r\n" + body;
}

QByteArray soapFault(const QByteArray& text) {
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?><SOAP-ENV:Envelope xmlns:SOAP-ENV=\"http://schemas.xmlsoap.org/"
           "soap/envelope/\"><SOAP-ENV:Body><SOAP-ENV:Fault><faultcode>SOAP-ENV:Client</faultcode><faultstring>" +
           text + "</faultstring></SOAP-ENV:Fault></SOAP-ENV:Body></SOAP-ENV:Envelope>";
}

QByteArray chunked(const QByteArray& body) {
    QByteArray out = "HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\nConnection: close\r\nTransfer-Encoding: chunked\r\n\r\n";
    for (int i = 0; i < body.size(); i += 100) {
        const QByteArray c = body.mid(i, 100);
        out += QByteArray::number(c.size(), 16) + "\r\n" + c + "\r\n";
    }
    return out + "0\r\n\r\n";
}

// A transport that answers every call with a fixed body (Client checks).
class FixedTransport : public Transport {
public:
    explicit FixedTransport(QByteArray body) : body_(std::move(body)) {}
    QByteArray call(const QString&, const QByteArray&, int, StopFlags) override { return body_; }

private:
    QByteArray body_;
};

}  // namespace

class TestMolly : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        qputenv("XDG_CONFIG_HOME", m_cfg.path().toUtf8());
        preferOpenSsl();
        QVERIFY2(tlsProblem().isEmpty(), qPrintable(tlsProblem()));
    }

    void requestsAsTheDeviceExpects() {
        QCOMPARE(envelope(kNs, "GetDeviceStatus"),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\"?><soap:Envelope xmlns:soap=\"http://schemas."
                            "xmlsoap.org/soap/envelope/\"><soap:Body><GetDeviceStatus xmlns=\"urn:example:molly\">"
                            "</GetDeviceStatus></soap:Body></soap:Envelope>"));
        MeasureParams p;
        QVERIFY(measureRequest(kNs, p).contains(
            "<MeasureSample xmlns=\"urn:example:molly\"><params><integrationTime>0</integrationTime><scans>0</scans>"
            "<useLaser785>1</useLaser785><useLaser852>1</useLaser852><flags>0</flags><temperatures></temperatures>"
            "<tip>any</tip></params></MeasureSample>"));
        p.integrationMs = 1000;
        p.scans = 10;
        p.tip = "vial";
        QVERIFY(measureRequest(kNs, p).contains("<integrationTime>1000</integrationTime><scans>10</scans>"));
        QVERIFY(measureRequest(kNs, p).contains("<tip>vial</tip>"));
    }

    void parsing() {
        const DeviceStatus s = parseStatus(statusXml("GetDeviceStatus"));
        QCOMPARE(s.serial, QStringLiteral("X1"));
        QCOMPARE(s.firmware, QStringLiteral("2.0"));
        QCOMPARE(s.ovp.oqStatus, 2);
        QCOMPARE(s.ovp.pqStatus, 1);
        QCOMPARE(s.ovp.oqValidS, qint64(63158400));
        QVERIFY(s.xml.startsWith("<serialNumber>X1</serialNumber>"));
        QVERIFY(s.xml.contains("<bootVersion>1.0\n</bootVersion>"));   // sent back unchanged by the long poll
        QCOMPARE(parseStatus(statusXml("GetDeviceStatusUpdate")).serial, QStringLiteral("X1"));

        const QByteArray fault = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><soap:Envelope xmlns:soap=\"http://schemas."
                                 "xmlsoap.org/soap/envelope/\"><soap:Body><soap:Fault><soap:Code><soap:Value>soap:Receiver"
                                 "</soap:Value></soap:Code><soap:Reason><soap:Text>measurement failed</soap:Text>"
                                 "</soap:Reason></soap:Fault></soap:Body></soap:Envelope>";
        try {
            parseResult(fault);
            QFAIL("no exception");
        } catch (const HardwareError& e) {
            QCOMPARE(QString::fromStdString(e.what()), QStringLiteral("Molly: measurement failed"));
        }
        QCOMPARE(parseValues(envelope(kNs, "GetValidationListResponse",
                                      "<GetValidationListResult><value>a.xml</value><value>b.xml</value>"
                                      "</GetValidationListResult>")),
                 QStringList({"a.xml", "b.xml"}));
        QCOMPARE(dechunk("5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n"), QByteArray("hello world"));
        QCOMPARE(dechunk("5;x=1\r\nhello\r\nA\r\n0123456789\r\n0\r\n"), QByteArray("hello0123456789"));
    }

    void damagedChunks() {
        for (const char* bad : {"5\r\nhello\r\n",                   // no last chunk
                                "",                                    // nothing
                                "-5\r\nhello\r\n0\r\n\r\n",           // negative
                                "+5\r\nhello\r\n0\r\n\r\n",
                                "0x5\r\nhello\r\n0\r\n\r\n",          // not plain hex
                                "zz\r\nhello\r\n0\r\n\r\n",
                                "\r\nhello\r\n0\r\n\r\n",              // empty size
                                "9\r\nhello\r\n0\r\n\r\n",            // longer than what is there
                                "5\r\nhelloXX0\r\n\r\n",                // no CRLF after the data
                                "fffffffff\r\nhello\r\n0\r\n\r\n",    // absurd size
                                "7fffffff\r\nhello\r\n0\r\n\r\n"})
            QVERIFY_THROWS_EXCEPTION(Error, dechunk(QByteArray(bad)));
    }

    void measurementDeadline() {
        // 2 s + 11 x acquisition, half as much again and a minute; no upper cap, no overflow
        QCOMPARE(measureTimeoutMs(0, 0), int(1000 * (60 + 1.5 * (2 + 11 * 0.75))));
        QVERIFY(measureTimeoutMs(600000, 1) > 6602 * 1000);
        QVERIFY(measureTimeoutMs(int(kMaxIntegrationS * 1000), kMaxScans) > 0);
        QVERIFY(double(measureTimeoutMs(int(kMaxIntegrationS * 1000), kMaxScans)) >
                1000.0 * (2 + 11.0 * kMaxIntegrationS * kMaxScans));
        QCOMPARE(measureTimeoutMs(INT_MAX, INT_MAX), INT_MAX);
        auto m = makeMollySimulator({}, 1000.0, 1);
        m->connect();
        AcquireOptions o;
        o.exposure_s = kMaxIntegrationS + 1;
        QVERIFY_THROWS_EXCEPTION(Error, m->acquire(o));
        o.exposure_s = 1;
        o.averages = kMaxScans + 1;
        QVERIFY_THROWS_EXCEPTION(Error, m->acquire(o));
    }

    void savedFileNamesMolly() {
        auto m = makeMollySimulator({}, 1000.0, 3);
        m->connect();
        AcquireOptions o;
        o.exposure_s = 0;
        const Spectrum s = m->acquire(o);
        QCOMPARE(s.model, QStringLiteral("Molly"));
        const QString path = m_cfg.filePath("molly_spectrum.csv");
        s.saveCsv(path);
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray first = f.readLine();
        QVERIFY2(first.startsWith("# Molly spectrum, "), first.constData());
        f.close();
        const std::vector<fileio::DataSpectrum> d = fileio::read(path);
        QCOMPARE(int(d.size()), 1);
        QCOMPARE(d[0].x.size(), s.shift.size());
        Spectrum cora;                               // no model: the header stays as it was
        cora.shift = {100, 200};
        cora.intensity = {1, 2};
        cora.saveCsv(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(f.readLine().startsWith("# Cora 5000 spectrum, "));
    }

    void connectionFile() {
        Connection c;
        c.ns = kNs;
        c.user = "u";
        c.password = "p w";
        c.host = "192.168.1.50";
        const QString path = m_cfg.filePath("molly.conf");
        writeConnectionFile(c, path);
        Connection r = readConnectionFile(path);
        QCOMPARE(r.ns, kNs);
        QCOMPARE(r.user, QStringLiteral("u"));
        QCOMPARE(r.password, QStringLiteral("p w"));
        QCOMPARE(r.host, QStringLiteral("192.168.1.50"));
        QCOMPARE(r.port, 8443);
        QVERIFY(r.certSha256.isEmpty());
#if !defined(Q_OS_WIN)
        QCOMPARE(QFile::permissions(path) & (QFileDevice::ReadOther | QFileDevice::ReadGroup), QFileDevice::Permissions());
#endif
        r.certSha256 = "abcd";
        writeConnectionFile(r, path);
        QCOMPARE(readConnectionFile(path).certSha256, QByteArray("abcd"));
        QVERIFY_THROWS_EXCEPTION(Error, readConnectionFile(m_cfg.filePath("none.conf")));
        QCOMPARE(defaultConnectionPath(), m_cfg.path() + "/libreraman/molly.conf");
    }

    void connectionFilePrivateFromTheStart() {
#if defined(Q_OS_WIN)
        QSKIP("owner-only ACL: not checked here");
#else
        Connection c;
        c.ns = kNs;
        c.user = "u";
        c.password = "secret";
        const QString path = m_cfg.filePath("open.conf");
        {                                             // an existing file anyone may read
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("[molly]\n");
        }
        QVERIFY(QFile::setPermissions(path, QFileDevice::Permissions(0x6644)));   // rw-r--r--
        const mode_t old = ::umask(0);                // the most permissive umask
        writeConnectionFile(c, path);
        ::umask(old);
        struct stat st {};
        QCOMPARE(::stat(QFile::encodeName(path).constData(), &st), 0);
        QCOMPARE(int(st.st_mode & 0777), 0600);
        QCOMPARE(readConnectionFile(path).password, QStringLiteral("secret"));
        QCOMPARE(QDir(m_cfg.path()).entryList(QDir::Hidden | QDir::Files).filter(".new").size(), 0);   // no leftovers

        // a folder that can't be written: an error, not a silent success
        if (::geteuid() != 0) {
            const QString ro = m_cfg.filePath("ro");
            QVERIFY(QDir().mkpath(ro));
            QVERIFY(QFile::setPermissions(ro, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
            QVERIFY_THROWS_EXCEPTION(Error, writeConnectionFile(c, ro + "/molly.conf"));
            QFile::setPermissions(ro, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        }
#endif
    }

    void importKeepsTheRememberedCertificate() {
        const QString dst = m_cfg.filePath("imp/molly.conf");
        const QString src = m_cfg.filePath("from_owner.conf");
        {
            QFile f(src);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("[molly]\nnamespace=urn:example:molly\nuser=lab\npassword=pw\n");
        }
        importConnectionFile(src, dst);
        QVERIFY(readConnectionFile(dst).certSha256.isEmpty());
        Connection used = readConnectionFile(dst);
        rememberCertificate(dst, used, "aa11");               // first connection
        QCOMPARE(readConnectionFile(dst).certSha256, QByteArray("aa11"));
        importConnectionFile(src, dst);                         // the owner's file again (no certificate): kept
        QCOMPARE(readConnectionFile(dst).certSha256, QByteArray("aa11"));
        importConnectionFile(dst, dst);                         // the stored file itself
        QCOMPARE(readConnectionFile(dst).certSha256, QByteArray("aa11"));
        {                                                       // a file with a certificate replaces it
            QFile f(src);
            QVERIFY(f.open(QIODevice::Append));
            f.write("certificate_sha256=BB22\n");
        }
        QCOMPARE(readConnectionFile(src).certSha256, QByteArray("bb22"));
        importConnectionFile(src, dst);
        QCOMPARE(readConnectionFile(dst).certSha256, QByteArray("bb22"));
        updateConnectionFile(dst, [](Connection& c) { c.certSha256.clear(); });   // forgotten
        QVERIFY(readConnectionFile(dst).certSha256.isEmpty());
    }

    void certificateOnlyForTheSameConnection() {
        const QString path = m_cfg.filePath("pin/molly.conf");
        Connection c;
        c.ns = kNs;
        c.user = "u";
        writeConnectionFile(c, path);
        const Connection used = readConnectionFile(path);
        updateConnectionFile(path, [](Connection& f) { f.host = "192.168.7.7"; });   // changed while connecting
        QVERIFY_THROWS_EXCEPTION(Error, rememberCertificate(path, used, "cc33"));
        QVERIFY(readConnectionFile(path).certSha256.isEmpty());
        updateConnectionFile(path, [&](Connection& f) {
            f.host = used.host;
            f.certSha256 = "dd44";                              // another file was imported meanwhile
        });
        QVERIFY_THROWS_EXCEPTION(Error, rememberCertificate(path, used, "cc33"));
        QCOMPARE(readConnectionFile(path).certSha256, QByteArray("dd44"));
        rememberCertificate(path, used, "dd44");                // the same: fine
        QVERIFY_THROWS_EXCEPTION(Error, rememberCertificate(m_cfg.filePath("pin/none.conf"), used, "cc33"));
    }

    void simulatedMeasurements() {
        QStringList log;
        auto m = makeMollySimulator([&](const QString& s) { log << s; }, 1000.0, 7);
        m->connect();
        QVERIFY(log.last().startsWith("Connected to Molly (simulator) (S/N SIM00001"));
        QCOMPARE(m->status().channel, MollyInstrument::kChannel);
        QVERIFY(!m->needsInitialize());
        QCOMPARE(m->arm(), MollyInstrument::Arm::Unknown);   // not known before the first measurement
        QVERIFY(!m->status().armed && !m->status().armKnown);

        AcquireOptions automatic;
        automatic.exposure_s = 0;            // 0 = the device chooses
        Spectrum s = m->acquire(automatic);
        QCOMPARE(int(s.shift.size()), 1451);
        QCOMPARE(s.shift.front(), 300.0);
        QCOMPARE(s.shift.back(), 3200.0);
        QCOMPARE(s.metaValue("settings"), QStringLiteral("automatic"));
        QCOMPARE(s.metaValue("integration_ms"), QStringLiteral("750"));
        QCOMPARE(s.metaValue("tip"), QStringLiteral("vial"));
        const auto peak = std::max_element(s.intensity.begin(), s.intensity.end()) - s.intensity.begin();
        QVERIFY(std::abs(s.shift[size_t(peak)] - 1001.0) <= 2.0);         // polystyrene's ring band
        QCOMPARE(int(m->lastResult().spectra785.size()), 3);
        QCOMPARE(int(m->lastResult().spectra852.size()), 3);

        AcquireOptions fixed;
        fixed.exposure_s = 1.0;
        fixed.averages = 3;
        s = m->acquire(fixed);
        QCOMPARE(s.metaValue("settings"), QStringLiteral("fixed"));
        QCOMPARE(s.averages, 3);
        QCOMPARE(s.exposure_s, 1.0);

        auto* dev = static_cast<SimDevice*>(m->client().transport());
        QCOMPARE(m->arm(), MollyInstrument::Arm::Armed);    // it measured above
        dev->failNext();
        try {
            m->acquire(automatic);
            QFAIL("no exception");
        } catch (const NotArmed& e) {
            // refused at once: not armed (2026-12-10: the device's only answer to a switched-off laser)
            QCOMPARE(QString::fromStdString(e.what()), QString::fromLatin1(kNotArmedMolly));
        }
        QCOMPARE(m->arm(), MollyInstrument::Arm::NotArmed);
        QVERIFY(!m->status().armed && m->status().armKnown && m->status().armInferred);
        QVERIFY_THROWS_EXCEPTION(Error, m->dark(1.0));
        QVERIFY(!m->status().laser_on);
        // the simulated laser not armed: refused until armed again
        m->simSetArmed(false);
        for (int k = 0; k < 2; ++k) {
            try {
                m->acquire(automatic);
                QFAIL("no exception");
            } catch (const NotArmed& e) {
                QVERIFY(QString::fromStdString(e.what()).startsWith("Not armed: arm the laser on Molly"));
            }
        }
        m->simSetArmed(true);
        m->simSetTip("bag");
        QCOMPARE(m->acquire(automatic).metaValue("tip"), QStringLiteral("bag"));
        QCOMPARE(m->arm(), MollyInstrument::Arm::Armed);
        QVERIFY(m->status().armed);
    }

    void faultMessages() {
        const QString off = faultMessage("measurement failed", 0.7);
        QCOMPARE(off, QString::fromLatin1(kNotArmedMolly));
        QVERIFY(off.startsWith("Not armed: "));             // the same wording as Cora's refusal
        QVERIFY(QString::fromLatin1(kNotArmedCora).startsWith("Not armed: "));
        QVERIFY(refused("measurement failed", 0.7) && !refused("measurement failed", 12.0) && !refused("wrong tip", 0.3));
        // a failure after the measurement ran is not the arming: the device's text
        QCOMPARE(faultMessage("measurement failed", 12.0), QStringLiteral("Molly: measurement failed"));
        QCOMPARE(faultMessage("wrong tip", 0.3), QStringLiteral("Molly: wrong tip"));
        QCOMPARE(faultMessage("", 0.3), QStringLiteral("Molly: error"));
    }

    void stopCancelsTheMeasurement() {
        auto m = makeMollySimulator({}, 1.0, 1);   // real speed: ~10 s
        m->connect();
        std::atomic<bool> stop{false};
        AcquireOptions o;
        o.exposure_s = 0;
        o.stop = &stop;
        auto f = std::async(std::launch::async, [&] { return outcome([&] { m->acquire(o); }); });
        QTRY_VERIFY_WITH_TIMEOUT(m->status().laser_on, 2000);
        stop = true;
        QElapsedTimer t;
        t.start();
        m->laserOffNow();                             // (the Stop button): never waits for the network
        QVERIFY(t.elapsed() < 50);
        QCOMPARE(f.get(), QStringLiteral("stopped"));
        const QStringList calls = static_cast<SimDevice*>(m->client().transport())->calls();
        QCOMPARE(calls.last(), QStringLiteral("Measurement/CancelMeasurement"));
        QCOMPARE(calls.count(QStringLiteral("Measurement/CancelMeasurement")), 1);   // one cancel, from the worker
        QVERIFY(!m->status().laser_on);
        QVERIFY(!m->laserOn());

        // laserOffNow() alone (no stop flag) also ends the measurement
        AcquireOptions plain;
        plain.exposure_s = 0;
        auto g = std::async(std::launch::async, [&] { return outcome([&] { m->acquire(plain); }); });
        QTRY_VERIFY_WITH_TIMEOUT(m->status().laser_on, 2000);
        m->laserOffNow();
        QCOMPARE(g.get(), QStringLiteral("stopped"));
    }

    void lostAnswer() {
        QStringList log;
        auto m = makeMollySimulator([&](const QString& s) { log << s; }, 1000.0, 5);
        m->connect();
        auto* dev = static_cast<SimDevice*>(m->client().transport());
        AcquireOptions o;
        o.exposure_s = 0;
        // answer lost, cancel accepted: the device's measurement is cancelled, lasers off; the connection is lost
        dev->dropNext();
        QVERIFY_THROWS_EXCEPTION(NoAnswer, m->acquire(o));
        QCOMPARE(dev->calls().last(), QStringLiteral("Measurement/CancelMeasurement"));
        QVERIFY(!m->stateUnknown());
        QVERIFY(!m->laserOn());
        QVERIFY(log.join('\n').contains("no answer to the measurement"));
        QVERIFY_THROWS_EXCEPTION(NetworkError, m->status());

        // answer lost and the cancel too: state unknown, shown as on, until a cancel goes through (close)
        auto m2 = makeMollySimulator([&](const QString& s) { log << s; }, 1.0, 5);   // real speed: ~10 s
        m2->connect();
        auto* dev2 = static_cast<SimDevice*>(m2->client().transport());
        std::atomic<bool> stop{false};
        o.stop = &stop;
        auto f = std::async(std::launch::async, [&] { return outcome([&] { m2->acquire(o); }); });
        QTRY_VERIFY_WITH_TIMEOUT(m2->status().laser_on && measuring(dev2), 2000);
        dev2->setUnreachable(true);
        stop = true;
        QCOMPARE(f.get(), QStringLiteral("stopped"));
        QVERIFY(m2->stateUnknown());
        QVERIFY(m2->laserOn());
        QVERIFY(m2->status().laser_on);
        QVERIFY(log.join('\n').contains("state is unknown"));
        dev2->setUnreachable(false);
        m2->close();
        QVERIFY(!m2->stateUnknown());
        QCOMPARE(dev2->calls().last(), QStringLiteral("Measurement/CancelMeasurement"));
    }

    void keepaliveNoticesLostConnection() {
        auto m = makeMollySimulator({}, 1000.0, 2);
        m->connect();
        m->setKeepaliveInterval(0);
        auto* dev = static_cast<SimDevice*>(m->client().transport());
        const int before = int(dev->calls().count(QStringLiteral("Info/GetDeviceStatus")));
        QElapsedTimer t;
        t.start();
        m->keepalive();                               // returns at once; the check runs in its own thread
        QVERIFY(t.elapsed() < 50);
        QTRY_VERIFY_WITH_TIMEOUT(dev->calls().count(QStringLiteral("Info/GetDeviceStatus")) > before, 2000);
        m->status();                                  // healthy
        dev->setUnreachable(true);
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                m->keepalive();
                try {
                    m->status();
                    return false;
                } catch (const NetworkError&) {
                    return true;
                }
            }(),
            3000);
        m->close();
    }

    void connectionFileAsInTheManual() {        // docs/MANUAL.md "The connection file": written by hand
        const QString path = m_cfg.filePath("hand.conf");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("\xEF\xBB\xBF[other]\nuser=ignored\n\n[Molly]\n# comment\n; comment\nHost = 192.168.1.20\n"
                "PORT=8443\nnamespace=urn:example:molly\nuser=Operator\npassword=a,b\\c@d\n"
                "certificate_sha256=ABCDEF0123456789abcdef0123456789ABCDEF0123456789abcdef0123456789\n");
        f.close();
        const Connection c = readConnectionFile(path);
        QCOMPARE(c.host, QStringLiteral("192.168.1.20"));
        QCOMPARE(c.port, 8443);
        QCOMPARE(c.ns, QStringLiteral("urn:example:molly"));
        QCOMPARE(c.user, QStringLiteral("Operator"));
        QCOMPARE(c.password, QStringLiteral("a,b\\c@d"));
        QCOMPARE(c.certSha256, QByteArray("abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789"));
        QFile g(m_cfg.filePath("min.conf"));                 // only the required keys: defaults for the rest
        QVERIFY(g.open(QIODevice::WriteOnly));
        g.write("[molly]\nnamespace=urn:example:molly\nuser=u\n");
        g.close();
        const Connection d = readConnectionFile(g.fileName());
        QCOMPARE(d.host, QStringLiteral("10.10.0.1"));
        QCOMPARE(d.port, 8443);
        QVERIFY(d.password.isEmpty() && d.certSha256.isEmpty());
    }

    void connectionFileValues() {
        // passwords with , \ @ " and = are kept as written (no INI quoting)
        const QString path = m_cfg.filePath("values/molly.conf");
        for (const QString& pw : {QStringLiteral("a,b\\c@d"), QStringLiteral("@ByteArray(x)"), QStringLiteral("\"q\"=1;#")}) {
            Connection c;
            c.ns = kNs;
            c.user = "u";
            c.password = pw;
            writeConnectionFile(c, path);
            QCOMPARE(readConnectionFile(path).password, pw);
            QVERIFY(updateConnectionFile(path, [](Connection& x) { x.host = "10.10.0.7"; }).password == pw);
            QCOMPARE(readConnectionFile(path).password, pw);
        }
        // a file written by hand: comments, blanks, other sections, a BOM, Windows line ends
        const Connection h = parseConnectionText("\xEF\xBB\xBF; owner's file\r\n[other]\r\nuser=x\r\n[molly]\r\n"
                                                 "# login\r\n namespace = urn:a:b \r\nuser=Op\r\npassword=p,w\r\n"
                                                 "port=9443\r\nhost=molly.lab\r\n");
        QCOMPARE(h.ns, QStringLiteral("urn:a:b"));
        QCOMPARE(h.user, QStringLiteral("Op"));
        QCOMPARE(h.password, QStringLiteral("p,w"));
        QCOMPARE(h.port, 9443);
        QCOMPARE(h.host, QStringLiteral("molly.lab"));
        // values that can't be written as one line are refused, not mangled
        Connection bad;
        bad.ns = kNs;
        bad.user = "u";
        bad.password = "a\nhost=evil";
        QVERIFY_THROWS_EXCEPTION(Error, writeConnectionFile(bad, path));
        QCOMPARE(readConnectionFile(path).host, QStringLiteral("10.10.0.7"));
        // no temporary copies left next to it
        QCOMPARE(QDir(m_cfg.filePath("values")).entryList(QDir::Files | QDir::Hidden).size(), 1);
    }

    void invalidHostOrPort() {
        for (const char* h : {"10.10.0.1", "192.168.1.50", "molly", "molly-1.lab.example"})
            QVERIFY2(isValidHost(h), h);
        for (const char* h : {"", "10.10.0", "10.10.0.256", "https://10.10.0.1", "10.10.0.1:8443", "10.10.0.1/",
                              "a b", "a\nb", "a\tb", "-a", "a..b", "user@host", "h?x", "h#x"})
            QVERIFY2(!isValidHost(h), h);
        for (const char* line : {"port=0", "port=70000", "port=-1", "port=x", "host=", "host=https://m", "host=a\tb"}) {
            const QByteArray text = QByteArray("[molly]\nnamespace=n\nuser=u\n") + line + "\n";
            QVERIFY_THROWS_EXCEPTION(Error, parseConnectionText(text));
        }
        Connection c;
        c.ns = kNs;
        c.user = "u";
        c.port = 0;
        QVERIFY_THROWS_EXCEPTION(Error, writeConnectionFile(c, m_cfg.filePath("port0.conf")));
        c.port = 8443;
        c.host = "10.10.0.1\r\nX: y";
        QVERIFY_THROWS_EXCEPTION(Error, writeConnectionFile(c, m_cfg.filePath("host.conf")));
        c.host = "a b";                                // never reaches the network either
        Client client(kNs, std::make_unique<HttpsTransport>(c));
        QVERIFY_THROWS_EXCEPTION(NetworkError, client.status());
    }

    void exposureEdgeCases() {
        auto m = makeMollySimulator({}, 1000.0, 4);
        m->connect();
        AcquireOptions o;
        for (double e : {-1.0, 0.0004, std::nan("")}) {
            o.exposure_s = e;
            QVERIFY_THROWS_EXCEPTION(Error, m->acquire(o));
        }
        o.exposure_s = 0.001;                          // the shortest fixed integration: 1 ms, not automatic
        o.averages = 1;
        QCOMPARE(m->acquire(o).metaValue("settings"), QStringLiteral("fixed"));
        QVERIFY(envelope("a\"b<", "M").contains("xmlns=\"a&quot;b&lt;\""));
    }

    void laserOffNowStopsWithAStopFlag() {
        // the worker passes its own stop flag; laserOffNow() (API, emergency) must still end the measurement
        auto m = makeMollySimulator({}, 1.0, 1);       // real speed: ~10 s
        m->connect();
        std::atomic<bool> stop{false};                 // never set
        AcquireOptions o;
        o.exposure_s = 0;
        o.stop = &stop;
        auto f = std::async(std::launch::async, [&] { return outcome([&] { m->acquire(o); }); });
        QTRY_VERIFY_WITH_TIMEOUT(m->status().laser_on, 2000);
        m->laserOffNow();
        QCOMPARE(f.get(), QStringLiteral("stopped"));
        auto* dev = static_cast<SimDevice*>(m->client().transport());
        QCOMPARE(dev->calls().last(), QStringLiteral("Measurement/CancelMeasurement"));
        QVERIFY(!m->laserOn());

        // in a run (laser stays on): laserOffNow() between two spectra ends it too
        auto fast = makeMollySimulator({}, 1000.0, 1);
        fast->connect();
        int n = 0;
        fast->acquireLaserOn(o, {}, [] { return true; }, [&](Spectrum&) {
            if (++n == 2) fast->laserOffNow();
        });
        QCOMPARE(n, 2);
    }

    void unknownStateRecovers() {
        QStringList log;
        std::mutex lm;
        auto logFn = [&](const QString& s) {
            std::lock_guard<std::mutex> lk(lm);
            log << s;
        };
        // stopped and the cancel failed: unknown; the keepalive's cancel clears it (lasers off)
        auto m = makeMollySimulator(logFn, 1.0, 5);
        m->connect();
        auto* dev = static_cast<SimDevice*>(m->client().transport());
        std::atomic<bool> stop{false};
        AcquireOptions o;
        o.exposure_s = 0;
        o.stop = &stop;
        auto f = std::async(std::launch::async, [&] { return outcome([&] { m->acquire(o); }); });
        QTRY_VERIFY_WITH_TIMEOUT(m->status().laser_on && measuring(dev), 2000);
        dev->setUnreachable(true);
        stop = true;
        QCOMPARE(f.get(), QStringLiteral("stopped"));
        QVERIFY(m->stateUnknown() && m->laserOn());
        dev->setUnreachable(false);
        m->setKeepaliveInterval(0);
        QTRY_VERIFY_WITH_TIMEOUT((m->keepalive(), !m->stateUnknown()), 3000);
        QVERIFY(!m->laserOn());
        QVERIFY(!m->status().laser_on);
        m->close();

        // answer lost, cancel failed, connection lost: the keepalive still retries the cancel (only that)
        auto l = makeMollySimulator(logFn, 1.0, 6);
        l->connect();
        auto* ldev = static_cast<SimDevice*>(l->client().transport());
        stop = false;
        auto g = std::async(std::launch::async, [&] { return outcome([&] { l->acquire(o); }); });
        QTRY_VERIFY_WITH_TIMEOUT(l->status().laser_on && measuring(ldev), 2000);
        ldev->setUnreachable(true);
        stop = true;
        QCOMPARE(g.get(), QStringLiteral("stopped"));
        QVERIFY(l->stateUnknown());
        l->setKeepaliveInterval(0);
        // mark the connection lost the way a failed check does
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                l->keepalive();
                try {
                    l->status();
                    return false;
                } catch (const NetworkError&) {
                    return true;
                }
            }(),
            3000);
        QVERIFY(l->laserOn());
        ldev->setUnreachable(false);
        const int before = int(ldev->calls().count(QStringLiteral("Info/GetDeviceStatus")));
        QTRY_VERIFY_WITH_TIMEOUT((l->keepalive(), !l->stateUnknown()), 3000);
        QVERIFY(!l->laserOn());
        QCOMPARE(int(ldev->calls().count(QStringLiteral("Info/GetDeviceStatus"))), before);   // still lost
        QVERIFY_THROWS_EXCEPTION(NetworkError, l->status());
        l->close();

        // a new measurement answered after an unknown state: the earlier one is over
        auto a = makeMollySimulator(logFn, 1.0, 7);
        a->connect();
        auto* adev = static_cast<SimDevice*>(a->client().transport());
        stop = false;
        auto h = std::async(std::launch::async, [&] { return outcome([&] { a->acquire(o); }); });
        QTRY_VERIFY_WITH_TIMEOUT(a->status().laser_on && measuring(adev), 2000);
        adev->setUnreachable(true);
        stop = true;
        QCOMPARE(h.get(), QStringLiteral("stopped"));
        QVERIFY(a->stateUnknown());
        adev->setUnreachable(false);
        AcquireOptions fixed;
        fixed.exposure_s = 0.001;
        fixed.averages = 1;
        a->acquire(fixed);                               // ~2 s at real speed
        QVERIFY(!a->stateUnknown());
        QVERIFY(!a->laserOn());
        a->close();
    }

    void cancelMustBeAnswered() {
        Client empty(kNs, std::make_unique<FixedTransport>(QByteArray()));
        QVERIFY_THROWS_EXCEPTION(Error, empty.cancel());
        Client garbled(kNs, std::make_unique<FixedTransport>("<soap:Envelope xmlns:soap=\"x\"><soap:Bo"));
        QVERIFY_THROWS_EXCEPTION(Error, garbled.cancel());
        Client ok(kNs, std::make_unique<FixedTransport>(envelope(kNs, "CancelMeasurementResponse", "<r>0</r>")));
        ok.cancel();
        // a measurement answer cut off: NoAnswer (the caller cancels), not a device error
        const QByteArray cut = envelope(kNs, "MeasureSampleResponse", "<MeasureSampleResult><spectrum><data>");
        Client m(kNs, std::make_unique<FixedTransport>(cut.left(cut.indexOf("<data>") + 6)));
        QVERIFY_THROWS_EXCEPTION(NoAnswer, m.measure({}));
    }

    void stressKeepaliveAndClose() {
        // keepalive (GUI thread) racing close() (worker) and getters: no crash, no hang
        for (int i = 0; i < 20; ++i) {
            auto m = makeMollySimulator({}, 1000.0, uint64_t(i));
            m->connect();
            m->setKeepaliveInterval(0);
            std::atomic<bool> done{false};
            auto t = std::async(std::launch::async, [&] {
                return outcome([&] {
                    while (!done) {
                        m->keepalive();
                        (void)m->serial();
                        m->setTip("any");
                    }
                });
            });
            QThread::msleep(5);
            m->close();
            done = true;
            QCOMPARE(t.get(), QStringLiteral("finished"));
        }
    }

    void httpsAgainstOldTls() {
        // CI sets LIBRERAMAN_REQUIRE_TLS_TEST when it checks a deployed installation: then this must not be skipped
        const bool required = qEnvironmentVariableIsSet("LIBRERAMAN_REQUIRE_TLS_TEST");
        qInfo() << "TLS backend" << QSslSocket::activeBackend() << QSslSocket::sslLibraryVersionString();
        if (QStandardPaths::findExecutable("openssl").isEmpty()) {
            if (required) QFAIL("no openssl command");
            QSKIP("no openssl command");
        }
        QTemporaryDir d;
        QProcess p;
        p.start("openssl", {"req", "-x509", "-newkey", "rsa:2048", "-nodes", "-subj", "/CN=molly-test", "-days", "2",
                            "-keyout", d.filePath("k.pem"), "-out", d.filePath("c.pem")});
        QVERIFY(p.waitForFinished(30000) && p.exitCode() == 0);
        QFile cf(d.filePath("c.pem")), kf(d.filePath("k.pem"));
        QVERIFY(cf.open(QIODevice::ReadOnly) && kf.open(QIODevice::ReadOnly));
        const QSslCertificate cert(cf.readAll());
        const QSslKey key(kf.readAll(), QSsl::Rsa);
        QVERIFY(!cert.isNull() && !key.isNull());

        TlsServer srv(cert, key, chunked(statusXml("GetDeviceStatus")), true);
        srv.start();
        const quint16 port = srv.port();
        QVERIFY(port);
        Connection c;
        c.host = "127.0.0.1";
        c.port = port;
        c.ns = kNs;
        c.user = "Operator";
        c.password = "secret";
        QByteArray remembered;
        auto* https = new HttpsTransport(c, [&](const QByteArray& fp) { remembered = fp; });
        Client client(kNs, std::unique_ptr<Transport>(https));
        const DeviceStatus s = client.status();
        QCOMPARE(s.serial, QStringLiteral("X1"));
QT_WARNING_PUSH
QT_WARNING_DISABLE_DEPRECATED
        QCOMPARE(https->lastProtocol(), QSsl::TlsV1_0);              // the device's TLS, really negotiated
QT_WARNING_POP
        QCOMPARE(remembered, cert.digest(QCryptographicHash::Sha256).toHex());
        const QByteArray req = srv.requests().value(0);
        QVERIFY(req.startsWith("POST /soap/Info? HTTP/1.1\r\n"));
        QVERIFY(req.contains("\r\nAuthorization: Basic " + QByteArray("Operator:secret").toBase64() + "\r\n"));
        QVERIFY(req.contains("\r\nSOAPAction: \r\n"));
        QVERIFY(req.contains("\r\nConnection: close\r\n"));
        QVERIFY(req.endsWith(envelope(kNs, "GetDeviceStatus")));
        client.status();                                             // the same certificate is accepted again
        QCOMPARE(srv.requests().size(), 2);

        c.certSha256 = QByteArray(64, '0');                          // another device: refused before sending
        Client other(kNs, std::make_unique<HttpsTransport>(c));
        try {
            other.status();
            QFAIL("no exception");
        } catch (const HardwareError& e) {
            QVERIFY(QString::fromStdString(e.what()).contains("certificate changed"));
        }
        QCOMPARE(srv.requests().size(), 2);

        // first connection, but the certificate can't be stored: no login sent, not connected
        c.certSha256.clear();
        Client unstored(kNs, std::make_unique<HttpsTransport>(c, [](const QByteArray&) { throw Error("read-only"); }));
        try {
            unstored.status();
            QFAIL("no exception");
        } catch (const HardwareError& e) {
            QVERIFY(QString::fromStdString(e.what()).contains("could not be stored"));
        }
        QCOMPARE(srv.requests().size(), 2);
        srv.quit();
        srv.wait();

        // a peer without a certificate (anonymous cipher suites): refused, nothing remembered, no login sent
        TlsServer anon(QSslCertificate(), QSslKey(), chunked(statusXml("GetDeviceStatus")), true, "ADH-AES256-SHA");
        anon.start();
        const quint16 aport = anon.port();
        QVERIFY(aport);
        {
            c.port = aport;
            QByteArray learned;
            Client a(kNs, std::make_unique<HttpsTransport>(c, [&](const QByteArray& fp) { learned = fp; }));
            QVERIFY_THROWS_EXCEPTION(HardwareError, a.status());
            QVERIFY(learned.isEmpty());
            QCOMPARE(anon.requests().size(), 0);
        }
        anon.quit();
        anon.wait();

        // weak cipher suites are not offered: a server that only has 3DES is refused, no login sent
        const QByteArray fp = cert.digest(QCryptographicHash::Sha256).toHex();
        c.certSha256 = fp.toUpper();                                 // (any case)
        TlsServer weak(cert, key, chunked(statusXml("GetDeviceStatus")), true, "DES-CBC3-SHA");
        weak.start();
        c.port = weak.port();
        QVERIFY(c.port);
        Client w(kNs, std::make_unique<HttpsTransport>(c));
        QVERIFY_THROWS_EXCEPTION(NetworkError, w.status());
        QCOMPARE(weak.requests().size(), 0);
        weak.quit();
        weak.wait();

        // an answer cut short (Content-Length not reached): NoAnswer, not a damaged reply
        const QByteArray full = statusXml("GetDeviceStatus");
        TlsServer cut(cert, key,
                      "HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\nContent-Length: " + QByteArray::number(full.size()) +
                          "\r\nConnection: close\r\n\r\n" + full.left(full.size() / 2),
                      true);
        cut.start();
        c.port = cut.port();
        Client k(kNs, std::make_unique<HttpsTransport>(c));
        QVERIFY_THROWS_EXCEPTION(NoAnswer, k.status());
        cut.quit();
        cut.wait();

        // the login refused
        TlsServer refused(cert, key, "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", true);
        refused.start();
        c.port = refused.port();
        Client r(kNs, std::make_unique<HttpsTransport>(c));
        try {
            r.status();
            QFAIL("no exception");
        } catch (const HardwareError& e) {
            QVERIFY(QString::fromStdString(e.what()).contains("refused the login"));
        }
        refused.quit();
        refused.wait();

        c.certSha256.clear();
        c.port = 1;                                                  // nothing listens
        Client none(kNs, std::make_unique<HttpsTransport>(c));
        try {
            none.status();
            QFAIL("no exception");
        } catch (const HardwareError& e) {
            QVERIFY(QString::fromStdString(e.what()).contains("Network set-up"));
        }
    }

    // ---- first connection without a connection file: the namespace

    void discoveryDeviceIgnoresNamespace() {
        SimDevice dev(kNs, 50.0);
        dev.setStrictNamespace(false);
        const Discovery d = discoverNamespace(dev);
        QCOMPARE(d.ns, kPlaceholderNs);
        QCOMPARE(d.how, QStringLiteral("ignored"));
        QCOMPARE(dev.calls(), QStringList{QStringLiteral("Info/GetDeviceStatus")});      // nothing else sent
        // and the placeholder works for everything afterwards
        Client c(kPlaceholderNs, std::make_unique<SimDevice>(kNs, 50.0));
        auto* sim = static_cast<SimDevice*>(c.transport());
        sim->setStrictNamespace(false);
        QCOMPARE(c.status().serial, QStringLiteral("SIM00001"));
    }

    void discoveryFromWsdl() {
        SimDevice dev(kNs, 50.0);
        dev.setWsdl(SimDevice::Wsdl::Serve);
        const Discovery d = discoverNamespace(dev);
        QCOMPARE(d.ns, kNs);
        QCOMPARE(d.how, QStringLiteral("wsdl"));
        QCOMPARE(dev.calls(), (QStringList{"Info/GetDeviceStatus", "GET /soap/Info?wsdl", "Info/GetDeviceStatus"}));
    }

    void discoveryFromFault() {
        for (const SimDevice::Wsdl w : {SimDevice::Wsdl::NotFound, SimDevice::Wsdl::Fault}) {
            SimDevice dev(kNs, 50.0);
            dev.setWsdl(w);
            dev.setFaultNamesNamespace(true);
            const Discovery d = discoverNamespace(dev);
            QCOMPARE(d.ns, kNs);
            QCOMPARE(d.how, QStringLiteral("fault"));
            QCOMPARE(dev.calls(), (QStringList{"Info/GetDeviceStatus", "GET /soap/Info?wsdl", "Info/GetDeviceStatus"}));
        }
    }

    void discoveryStrictDeviceWithoutWsdl() {
        for (const SimDevice::Wsdl w : {SimDevice::Wsdl::NotFound, SimDevice::Wsdl::Fault}) {
            SimDevice dev(kNs, 50.0);
            dev.setWsdl(w);
            const Discovery d = discoverNamespace(dev);
            QVERIFY(d.ns.isEmpty());
            QCOMPARE(d.reason, QStringLiteral("Molly did not reveal its service namespace."));
            QCOMPARE(dev.calls(), (QStringList{"Info/GetDeviceStatus", "GET /soap/Info?wsdl"}));
        }
        SimDevice off(kNs, 50.0);
        off.setUnreachable(true);
        QVERIFY_THROWS_EXCEPTION(NetworkError, discoverNamespace(off));
    }

    void discoveryHelpers() {
        // document/literal: the schema that declares GetDeviceStatus first, then the definitions' namespace
        const QByteArray doc =
            "<definitions targetNamespace=\"urn:a:wsdl\" xmlns=\"http://schemas.xmlsoap.org/wsdl/\" "
            "xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\"><types><xsd:schema targetNamespace=\"urn:a:other\">"
            "<xsd:element name=\"Other\"/></xsd:schema><xsd:schema targetNamespace=\"urn:a:types\"><xsd:element "
            "name=\"GetDeviceStatus\"/></xsd:schema></types></definitions>";
        QCOMPARE(wsdlNamespaces(doc), (QStringList{"urn:a:types", "urn:a:wsdl"}));
        // rpc: the soap:body namespace of the GetDeviceStatus operation
        const QByteArray rpc =
            "<definitions targetNamespace=\"http://tempuri.org/x.wsdl\" xmlns=\"http://schemas.xmlsoap.org/wsdl/\" "
            "xmlns:soap=\"http://schemas.xmlsoap.org/wsdl/soap/\"><binding name=\"b\"><operation name=\"Other\"><input>"
            "<soap:body use=\"encoded\" namespace=\"urn:wrong\"/></input></operation><operation name=\"GetDeviceStatus\">"
            "<input><soap:body use=\"encoded\" namespace=\"urn:rpc:ns\"/></input></operation></binding></definitions>";
        QCOMPARE(wsdlNamespaces(rpc), (QStringList{"urn:rpc:ns", "http://tempuri.org/x.wsdl"}));
        QVERIFY(wsdlNamespaces("not xml <").isEmpty());
        QVERIFY(wsdlNamespaces("<html><body>404</body></html>").isEmpty());
        // a namespace named in a fault (not the one sent, not SOAP's own)
        QCOMPARE(faultNamespace(soapFault("Validation constraint violation: tag name or namespace mismatch in element "
                                          "'urn:libreraman:molly':GetDeviceStatus, expected 'urn:dev:ns'."),
                                {kPlaceholderNs}),
                 QStringLiteral("urn:dev:ns"));
        QCOMPARE(faultNamespace(soapFault("Method not implemented: see http://schemas.xmlsoap.org/soap/envelope/")),
                 QString());
        QCOMPARE(faultNamespace(statusXml("GetDeviceStatus")), QString());
        QVERIFY(isStatusAnswer(statusXml("GetDeviceStatus")));
        QVERIFY(!isStatusAnswer(soapFault("x")));
        QVERIFY(!isStatusAnswer("<html/>"));
    }

    void probeReportAgainstSimulator() {
        const QString pw = QStringLiteral("pa55word");
        SimDevice dev(kNs, 50.0);
        dev.setWsdl(SimDevice::Wsdl::Serve);
        const ProbeResult r = runProbe(dev, QStringLiteral("10.10.0.1:8443"), QStringLiteral("Operator"), pw);
        QVERIFY(r.answeredBoth);
        QCOMPARE(dev.calls(), (QStringList{"GET /soap/Info?wsdl", "Info/GetDeviceStatus"}));   // exactly these two
        QVERIFY(r.report.contains(QStringLiteral("HTTP/1.1 200 OK")));
        QVERIFY(r.report.contains(QStringLiteral("HTTP/1.1 500")));
        QVERIFY(r.report.contains(QStringLiteral("WSDL: namespace ") + kNs));
        QVERIFY(r.report.contains(QStringLiteral("probably work")));
        QVERIFY(!r.report.contains(pw));
        QVERIFY(!r.report.contains(QStringLiteral("Authorization")));
        SimDevice lax(kNs, 50.0);
        lax.setStrictNamespace(false);
        const ProbeResult l = runProbe(lax, QStringLiteral("x:1"), QStringLiteral("u"), QStringLiteral("p"));
        QVERIFY(l.report.contains(QStringLiteral("the device ignores the namespace")));
        QVERIFY(l.report.contains(QStringLiteral("without a connection file will work")));
        SimDevice strict(kNs, 50.0);
        const ProbeResult s = runProbe(strict, QStringLiteral("x:1"), QStringLiteral("u"), QStringLiteral("p"));
        QVERIFY(s.report.contains(QStringLiteral("A connection file is needed.")));
        SimDevice off(kNs, 50.0);
        off.setUnreachable(true);
        const ProbeResult o = runProbe(off, QStringLiteral("x:1"), QStringLiteral("u"), QStringLiteral("p"));
        QVERIFY(!o.answeredBoth);
        QVERIFY(o.report.contains(QStringLiteral("No answer: Cannot reach Molly")));
        QVERIFY(o.report.contains(QStringLiteral("Molly did not answer")));
        // a long body is cut at 200 kB
        HttpAnswer big{200, "HTTP/1.1 200 OK", QByteArray(300 * 1024, 'x')};
        const QString rep = probeReport("h:1", {}, big, {}, big, {});
        QVERIFY(rep.contains(QStringLiteral("more bytes not shown")));
        QVERIFY(rep.size() < 450 * 1024);
    }

    // HTTPS: GET with the login, discovery and the command line's molly-probe against a local TLS 1.0 server
    void httpsDiscoveryAndProbe() {
        const bool required = qEnvironmentVariableIsSet("LIBRERAMAN_REQUIRE_TLS_TEST");
        QTemporaryDir d;
        QSslCertificate cert;
        QSslKey key;
        if (!makeCert(d, cert, key)) {
            if (required) QFAIL("no openssl command");
            QSKIP("no openssl command");
        }
        const QByteArray wsdl = "<definitions targetNamespace=\"" + kNs.toUtf8() +
                                "\" xmlns=\"http://schemas.xmlsoap.org/wsdl/\"/>";
        TlsServer srv(cert, key, {}, true);
        srv.setAnswer([&](const QByteArray& req) {
            if (req.startsWith("GET /soap/Info?wsdl ")) return httpAnswer(200, wsdl);
            if (req.contains("xmlns=\"" + kNs.toUtf8() + "\"")) return chunked(statusXml("GetDeviceStatus"));
            return httpAnswer(500, soapFault("namespace mismatch"));
        });
        srv.start();
        struct Quit {
            TlsServer& s;
            ~Quit() {
                s.quit();
                s.wait();
            }
        } quit{srv};
        const quint16 port = srv.port();
        QVERIFY(port);
        Connection c;
        c.host = "127.0.0.1";
        c.port = port;
        c.user = "Operator";
        c.password = "s3cret-pw";
        QByteArray learned;
        HttpsTransport t(c, [&](const QByteArray& fp) { learned = fp; });
        const Discovery found = discoverNamespace(t);
        QCOMPARE(found.ns, kNs);
        QCOMPARE(learned, cert.digest(QCryptographicHash::Sha256).toHex());
        QCOMPARE(t.certificate(), learned);
        const QList<QByteArray> reqs = srv.requests();
        QCOMPARE(reqs.size(), 3);
        QVERIFY(reqs[0].startsWith("POST /soap/Info? HTTP/1.1\r\n"));
        QVERIFY(reqs[0].endsWith(envelope(kPlaceholderNs, "GetDeviceStatus")));
        QVERIFY(reqs[1].startsWith("GET /soap/Info?wsdl HTTP/1.1\r\n"));
        QVERIFY(reqs[1].contains("\r\nAuthorization: Basic " + QByteArray("Operator:s3cret-pw").toBase64() + "\r\n"));
        QVERIFY(!reqs[1].toLower().contains("content-length"));
        QVERIFY(reqs[1].endsWith("\r\n\r\n"));
        QVERIFY(reqs[2].endsWith(envelope(kNs, "GetDeviceStatus")));
        QCOMPARE(t.lastTls().sha256, learned);
        QVERIFY(t.lastTls().cipher.contains(QStringLiteral("AES256")));

        // LibreRamanCLI molly-probe: exactly the two requests; the password never in its output or report
        QProcess p;
        const QString out = d.filePath("probe.txt");
        // the command line program beside this test (a deployed folder: its own Qt and OpenSSL), else the build's
        QString cli = QDir(QCoreApplication::applicationDirPath()).filePath(QFileInfo(QStringLiteral(CLI_PATH)).fileName());
        if (!QFileInfo::exists(cli)) cli = QStringLiteral(CLI_PATH);
        p.start(cli, {"molly-probe", "--host", "127.0.0.1", "--port", QString::number(port),
                                           "--user", "Operator", "--password-stdin", "--out", out});
        QVERIFY(p.waitForStarted());
        p.write("s3cret-pw\n");
        p.closeWriteChannel();
        QVERIFY(p.waitForFinished(60000));
        const QByteArray stdoutText = p.readAllStandardOutput(), stderrText = p.readAllStandardError();
        QVERIFY2(p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0,
                 qPrintable(QStringLiteral("%1 exit %2: %3").arg(cli).arg(p.exitCode()).arg(QString::fromUtf8(stderrText))));
        QFile f(out);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray report = f.readAll();
        for (const QByteArray& text : {stdoutText, stderrText, report}) {
            QVERIFY(!text.contains("s3cret-pw"));
            QVERIFY(!text.contains(QByteArray("Operator:s3cret-pw").toBase64()));
            QVERIFY(!text.contains("Authorization"));
        }
        QVERIFY(report.contains("SHA-256: " + learned));
        QVERIFY(report.contains("Certificate subject: molly-test"));
        QVERIFY2(report.contains("TLS: TLS 1.0, cipher AES256-SHA"), report.left(400).constData());
        QVERIFY(report.contains("WSDL: namespace " + kNs.toUtf8()));
        QVERIFY(stdoutText.contains("==== 2. POST /soap/Info? GetDeviceStatus"));
        const QList<QByteArray> all = srv.requests();
        QCOMPARE(all.size(), 5);
        QVERIFY(all[3].startsWith("GET /soap/Info?wsdl HTTP/1.1\r\n"));
        QVERIFY(all[4].endsWith(envelope(kProbeNs, "GetDeviceStatus")));
    }

private:
    QTemporaryDir m_cfg;
};

QTEST_GUILESS_MAIN(TestMolly)
#include "test_molly.moc"
