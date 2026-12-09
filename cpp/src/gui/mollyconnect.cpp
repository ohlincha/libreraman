// First connection to Molly without a connection file (mollyconnect.h).
#include "mollyconnect.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <atomic>

namespace lr::gui {

struct MollyConnectDialog::Job {
    lr::molly::Connection c;
    TransportFactory factory;
    std::atomic<bool> stop{false};
    lr::molly::Discovery found;
    QByteArray cert;
    QString error;
};

MollyConnectDialog::MollyConnectDialog(QWidget* parent, QString path) : QDialog(parent), m_path(std::move(path)) {
    setWindowTitle(QStringLiteral("Connect to Molly"));
    setObjectName(QStringLiteral("mollyConnectDialog"));
    m_factory = [](const lr::molly::Connection& c, std::function<void(const QByteArray&)> onNew) {
        return std::make_unique<lr::molly::HttpsTransport>(c, std::move(onNew));
    };
    lr::molly::Connection known;                       // an earlier connection's address and user name
    try {
        known = lr::molly::readConnectionFile(m_path);
    } catch (const std::exception&) {
    }
    m_address = new QLineEdit(known.host);
    m_address->setObjectName(QStringLiteral("mollyHost"));
    m_user = new QLineEdit(known.user);
    m_user->setObjectName(QStringLiteral("mollyUser"));
    m_password = new QLineEdit;
    m_password->setObjectName(QStringLiteral("mollyPassword"));
    m_password->setEchoMode(QLineEdit::Password);
    auto* form = new QFormLayout;
    form->addRow(QStringLiteral("Address"), m_address);
    form->addRow(QStringLiteral("User name"), m_user);
    form->addRow(QStringLiteral("Password"), m_password);
    m_message = new QLabel;
    m_message->setObjectName(QStringLiteral("mollyConnectMessage"));
    m_message->setWordWrap(true);
    m_message->setTextFormat(Qt::PlainText);           // (may hold text from the network)
    m_message->setMinimumWidth(360);
    auto* buttons = new QDialogButtonBox;
    m_connect = buttons->addButton(QStringLiteral("Connect"), QDialogButtonBox::AcceptRole);
    m_connect->setObjectName(QStringLiteral("mollyConnect"));
    m_connect->setDefault(true);
    m_load = buttons->addButton(QStringLiteral("Load connection file…"), QDialogButtonBox::ActionRole);
    m_load->setObjectName(QStringLiteral("mollyLoadFile"));
    buttons->addButton(QDialogButtonBox::Cancel);
    connect(m_connect, &QPushButton::clicked, this, &MollyConnectDialog::start);
    connect(m_load, &QPushButton::clicked, this, [this] {
        stopJob();
        done(kLoadFile);
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &MollyConnectDialog::reject);
    auto* v = new QVBoxLayout(this);
    v->addLayout(form);
    v->addWidget(m_message);
    v->addWidget(buttons);
    m_message->hide();
    (m_user->text().isEmpty() ? m_user : m_password)->setFocus();
}

MollyConnectDialog::~MollyConnectDialog() { stopJob(); }

void MollyConnectDialog::reject() {
    stopJob();
    QDialog::reject();
}

void MollyConnectDialog::stopJob() {
    if (!m_thread)
        return;
    m_job->stop = true;
    m_thread->disconnect(this);
    m_thread->wait();                                  // (the stop flag ends a request within ~0.1 s)
    delete m_thread;
    m_thread = nullptr;
    setRunning(false);
}

void MollyConnectDialog::setRunning(bool on) {
    for (QWidget* w : std::initializer_list<QWidget*>{m_address, m_user, m_password, m_connect, m_load})
        w->setEnabled(!on);
}

void MollyConnectDialog::start() {
    if (m_thread)
        return;
    const auto say = [this](const QString& s) {
        m_message->setText(s);
        m_message->show();
    };
    auto job = std::make_shared<Job>();
    job->c.host = m_address->text().trimmed();
    job->c.user = m_user->text().trimmed();
    job->c.password = m_password->text();
    job->c.ns = lr::molly::kPlaceholderNs;            // (checked below with the real one)
    if (!lr::molly::isValidHost(job->c.host))
        return say(QStringLiteral("\"%1\" is not an address (e.g. 10.10.0.1).").arg(job->c.host));
    if (job->c.user.isEmpty())
        return say(QStringLiteral("Enter the user name."));
    try {
        lr::molly::connectionText(job->c);            // storable (no line break, no blank at either end)
    } catch (const std::exception& e) {
        return say(QString::fromUtf8(e.what()).replace(QStringLiteral("Connection file not written: "), QString()));
    }
    job->factory = m_factory;
    m_job = job;
    say(QStringLiteral("Connecting…"));
    setRunning(true);
    m_thread = QThread::create([job] {
        try {
            lr::molly::Connection c = job->c;
            auto t = job->factory(c, [job](const QByteArray& sha) { job->cert = sha; });
            job->found = lr::molly::discoverNamespace(*t, lr::molly::StopFlags(&job->stop));
            if (auto* https = dynamic_cast<lr::molly::HttpsTransport*>(t.get()); https && job->cert.isEmpty())
                job->cert = https->certificate();
        } catch (const lr::Stopped&) {
            job->error = QStringLiteral("Stopped.");
        } catch (const std::exception& e) {
            job->error = QString::fromUtf8(e.what());
        }
    });
    connect(m_thread, &QThread::finished, this, &MollyConnectDialog::finish);
    m_thread->start();
}

void MollyConnectDialog::finish() {
    if (!m_thread)
        return;
    m_thread->wait();
    delete m_thread;
    m_thread = nullptr;
    setRunning(false);
    const auto job = m_job;
    const auto say = [this](const QString& s) {
        m_message->setText(s);
        m_message->show();
    };
    if (!job->error.isEmpty())
        return say(job->error);
    if (job->found.ns.isEmpty())
        return say(QStringLiteral("Molly did not reveal its service namespace. Load a connection file instead "
                                  "(see the manual)."));
    lr::molly::Connection c = job->c;
    c.ns = job->found.ns;
    c.certSha256 = job->cert.trimmed().toLower();
    try {
        lr::molly::writeConnectionFile(c, m_path);
    } catch (const std::exception& e) {
        return say(QString::fromUtf8(e.what()));
    }
    emit stored(c.ns);
    accept();
}

}  // namespace lr::gui
