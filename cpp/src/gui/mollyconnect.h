#pragma once
// Instrument > Molly connection… (also shown when Molly is chosen and there is no connection file): address,
// user name and password; Connect finds the service namespace (molly::discoverNamespace, off the GUI thread) and
// stores molly.conf (owner-only) with the certificate seen on that connection. "Load connection file…" is the
// alternative (MainWindow::importMollyConnection).
#include <QDialog>
#include <QThread>
#include <functional>
#include <memory>

#include "core/molly.h"

class QLabel;
class QLineEdit;
class QPushButton;

namespace lr::gui {

class MollyConnectDialog : public QDialog {
    Q_OBJECT
public:
    // result() after "Load connection file…"
    static constexpr int kLoadFile = 2;
    // Makes the transport for a connection (tests: a simulated device); onNewCertificate gets the certificate of
    // the first connection. Default: molly::HttpsTransport.
    using TransportFactory = std::function<std::unique_ptr<lr::molly::Transport>(
        const lr::molly::Connection&, std::function<void(const QByteArray&)> onNewCertificate)>;

    explicit MollyConnectDialog(QWidget* parent = nullptr, QString path = lr::molly::defaultConnectionPath());
    ~MollyConnectDialog() override;
    void setTransportFactory(TransportFactory f) { m_factory = std::move(f); }

    QLineEdit* address() const { return m_address; }
    QLineEdit* user() const { return m_user; }
    QLineEdit* password() const { return m_password; }
    QPushButton* connectButton() const { return m_connect; }
    QPushButton* loadButton() const { return m_load; }
    QLabel* message() const { return m_message; }
    bool running() const { return m_thread != nullptr; }

signals:
    void stored(const QString& ns);   // molly.conf written (then the dialog is accepted)

public slots:
    void reject() override;

private:
    struct Job;
    void start();
    void finish();
    void setRunning(bool on);
    void stopJob();

    QString m_path;
    TransportFactory m_factory;
    QLineEdit *m_address, *m_user, *m_password;
    QPushButton *m_connect, *m_load;
    QLabel* m_message;
    QThread* m_thread = nullptr;
    std::shared_ptr<Job> m_job;
};

}  // namespace lr::gui
