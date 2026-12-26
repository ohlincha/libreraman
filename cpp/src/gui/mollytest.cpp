// Molly connection test (mollytest.h). TEMPORARY: removed in a later release.
#include "setcommand.h"
#include "mollytest.h"

#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <atomic>

namespace lr::gui {

struct MollyTestDialog::Job {
    lr::molly::Connection c;
    TransportFactory factory;
    std::atomic<bool> stop{false};
    lr::molly::ProbeResult result;
    QString error;
};

MollyTestDialog::MollyTestDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Molly connection test"));
    setObjectName(QStringLiteral("mollyTestDialog"));
    m_factory = [](const lr::molly::Connection& c) {
        return std::make_unique<lr::molly::HttpsTransport>(c, [](const QByteArray&) {});
    };
    QString host = QStringLiteral("10.10.0.1"), user;
    try {
        const auto c = lr::molly::readConnectionFile(lr::molly::defaultConnectionPath());
        host = c.host;
        user = c.user;
    } catch (const std::exception&) {
    }
    m_address = new QLineEdit(host);
    m_user = new QLineEdit(user);
    m_password = new QLineEdit;
    m_password->setEchoMode(QLineEdit::Password);
    auto* form = new QFormLayout;
    form->addRow(QStringLiteral("Address"), m_address);
    form->addRow(QStringLiteral("User name"), m_user);
    form->addRow(QStringLiteral("Password"), m_password);
    m_out = new QPlainTextEdit;
    setCommand(m_out, "molly-connection-test.report");
    m_out->setObjectName(QStringLiteral("mollyTestOutput"));
    m_out->setReadOnly(true);
    m_out->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_out->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_out->setMinimumSize(560, 260);
    auto* buttons = new QDialogButtonBox;
    m_run = buttons->addButton(QStringLiteral("Run"), QDialogButtonBox::ActionRole);
    m_run->setDefault(true);
    m_save = buttons->addButton(QStringLiteral("Save report…"), QDialogButtonBox::ActionRole);
    m_save->setEnabled(false);
    buttons->addButton(QDialogButtonBox::Close);
    connect(m_run, &QPushButton::clicked, this, &MollyTestDialog::run);
    connect(m_save, &QPushButton::clicked, this, [this] {
        const QString p = QFileDialog::getSaveFileName(this, QStringLiteral("Save report"),
                                                       QStringLiteral("molly-probe.txt"),
                                                       QStringLiteral("Text (*.txt)"));
        if (!p.isEmpty())
            saveReport(p);
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &MollyTestDialog::reject);
    auto* v = new QVBoxLayout(this);
    v->addLayout(form);
    v->addWidget(m_out, 1);
    v->addWidget(buttons);
    resize(720, 520);
}

MollyTestDialog::~MollyTestDialog() { stopJob(); }

void MollyTestDialog::reject() {
    stopJob();
    QDialog::reject();
}

void MollyTestDialog::stopJob() {
    if (!m_thread)
        return;
    m_job->stop = true;
    m_thread->disconnect(this);
    m_thread->wait();
    delete m_thread;
    m_thread = nullptr;
}

void MollyTestDialog::run() {
    if (m_thread)
        return;
    auto job = std::make_shared<Job>();
    job->c.host = m_address->text().trimmed();
    job->c.user = m_user->text().trimmed();
    job->c.password = m_password->text();
    if (!lr::molly::isValidHost(job->c.host)) {
        m_out->setPlainText(QStringLiteral("\"%1\" is not an address (e.g. 10.10.0.1).").arg(job->c.host));
        return;
    }
    job->factory = m_factory;
    m_job = job;
    m_report.clear();
    m_save->setEnabled(false);
    m_run->setEnabled(false);
    m_out->setPlainText(QStringLiteral("Running…"));
    m_thread = QThread::create([job] {
        try {
            auto t = job->factory(job->c);
            job->result = lr::molly::runProbe(*t, QStringLiteral("%1:%2").arg(job->c.host).arg(job->c.port),
                                              job->c.user, job->c.password, lr::molly::StopFlags(&job->stop));
        } catch (const std::exception& e) {
            job->error = QString::fromUtf8(e.what());
        }
    });
    connect(m_thread, &QThread::finished, this, &MollyTestDialog::finish);
    m_thread->start();
}

void MollyTestDialog::finish() {
    if (!m_thread)
        return;
    m_thread->wait();
    delete m_thread;
    m_thread = nullptr;
    m_run->setEnabled(true);
    if (!m_job->error.isEmpty()) {
        m_out->setPlainText(m_job->error);
        return;
    }
    m_report = m_job->result.report;
    m_out->setPlainText(m_report);
    m_save->setEnabled(true);
}

bool MollyTestDialog::saveReport(const QString& path) {
    QFile f(path);
    if (m_report.isEmpty() || !f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(m_report.toUtf8()) < 0) {
        m_out->appendPlainText(QStringLiteral("\nNot saved: %1").arg(m_report.isEmpty() ? QStringLiteral("no report")
                                                                                        : f.errorString()));
        return false;
    }
    return true;
}

}  // namespace lr::gui
