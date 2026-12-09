// Molly driver (core/molly.h): messages byte for byte as the device expects them, parsing of its answers, the
// simulated device, and the HTTPS transport against a local TLS 1.0-only server (certificate from openssl; the
// test is skipped without the openssl command). Namespace and login here are made up.
#include <QDir>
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
#include <future>

#include "core/errors.h"
#include "core/molly.h"

using namespace lr;
using namespace lr::molly;

namespace {

const QString kNs = QStringLiteral("urn:example:molly");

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
    TlsServer(QSslCertificate cert, QSslKey key, QByteArray reply, bool tls10Only)
        : cert_(std::move(cert)), key_(std::move(key)), reply_(std::move(reply)), tls10_(tls10Only) {}
    quint16 port() { return portFuture_.get(); }
    QList<QByteArray> requests() {
        std::lock_guard<std::mutex> lk(m_);
        return requests_;
    }

protected:
    void run() override {
        QSslServer srv;
        QSslConfiguration conf = QSslConfiguration::defaultConfiguration();
        conf.setLocalCertificate(cert_);
        conf.setPrivateKey(key_);
        conf.setPeerVerifyMode(QSslSocket::VerifyNone);
        conf.setProtocol(QSsl::AnyProtocol);
        if (tls10_) {                         // like the device: TLS 1.0, RSA key exchange, AES-256-CBC-SHA
            conf.setBackendConfigurationOption("MinProtocol", "TLSv1");
            conf.setBackendConfigurationOption("MaxProtocol", "TLSv1");
            conf.setBackendConfigurationOption("CipherString", "AES256-SHA:@SECLEVEL=0");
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
                    const int cl = head.mid(head.indexOf("content-length:") + 15).split('\r').first().trimmed().toInt();
                    if (buf->size() < he + 4 + cl) return;
                    {
                        std::lock_guard<std::mutex> lk(m_);
                        requests_ << *buf;
                    }
                    s->write(reply_);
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
    std::promise<quint16> portPromise_;
    std::future<quint16> portFuture_ = portPromise_.get_future();
    std::mutex m_;
    QList<QByteArray> requests_;
};

QByteArray chunked(const QByteArray& body) {
    QByteArray out = "HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\nConnection: close\r\nTransfer-Encoding: chunked\r\n\r\n";
    for (int i = 0; i < body.size(); i += 100) {
        const QByteArray c = body.mid(i, 100);
        out += QByteArray::number(c.size(), 16) + "\r\n" + c + "\r\n";
    }
    return out + "0\r\n\r\n";
}

}  // namespace

class TestMolly : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { qputenv("XDG_CONFIG_HOME", m_cfg.path().toUtf8()); }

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

    void simulatedMeasurements() {
        QStringList log;
        auto m = makeMollySimulator([&](const QString& s) { log << s; }, 1000.0, 7);
        m->connect();
        QVERIFY(log.last().startsWith("Connected to Molly (simulator) (S/N SIM00001"));
        QCOMPARE(m->status().channel, MollyInstrument::kChannel);
        QVERIFY(!m->needsInitialize());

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
        dev->failNext();
        try {
            m->acquire(automatic);
            QFAIL("no exception");
        } catch (const HardwareError& e) {
            QCOMPARE(QString::fromStdString(e.what()), QStringLiteral("Molly: measurement failed"));
        }
        QVERIFY_THROWS_EXCEPTION(Error, m->dark(1.0));
        QVERIFY(!m->status().laser_on);
    }

    void stopCancelsTheMeasurement() {
        auto m = makeMollySimulator({}, 1.0, 1);   // real speed: ~10 s
        m->connect();
        std::atomic<bool> stop{false};
        AcquireOptions o;
        o.exposure_s = 0;
        o.stop = &stop;
        auto f = std::async(std::launch::async, [&] {
            try {
                m->acquire(o);
                return QStringLiteral("finished");
            } catch (const Stopped&) {
                return QStringLiteral("stopped");
            }
        });
        QTRY_VERIFY_WITH_TIMEOUT(m->status().laser_on, 2000);
        stop = true;
        QCOMPARE(f.get(), QStringLiteral("stopped"));
        const QStringList calls = static_cast<SimDevice*>(m->client().transport())->calls();
        QCOMPARE(calls.last(), QStringLiteral("Measurement/CancelMeasurement"));
        QVERIFY(!m->status().laser_on);
    }

    void httpsAgainstOldTls() {
        if (QStandardPaths::findExecutable("openssl").isEmpty()) QSKIP("no openssl command");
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
        Client client(kNs, std::make_unique<HttpsTransport>(c, [&](const QByteArray& fp) { remembered = fp; }));
        const DeviceStatus s = client.status();
        QCOMPARE(s.serial, QStringLiteral("X1"));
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
        srv.quit();
        srv.wait();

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

private:
    QTemporaryDir m_cfg;
};

QTEST_GUILESS_MAIN(TestMolly)
#include "test_molly.moc"
