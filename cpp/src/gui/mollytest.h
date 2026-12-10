#pragma once
// Help > Molly connection test… : the connection test of `LibreRamanCLI molly-probe` (molly::runProbe) in a
// dialog, for computers without a command prompt at hand. TEMPORARY: removed in a later release. To remove it, delete
// mollytest.h/.cpp, the Help menu entry in MainWindow::buildMenus (search "mollytest"), its test in
// tests/gui_test_molly.cpp (mollyConnectionTest) and the manual's paragraph "Connection test".
#include <QDialog>
#include <QThread>
#include <functional>
#include <memory>

#include "core/molly.h"

class QLineEdit;
class QPlainTextEdit;
class QPushButton;

namespace lr::gui {

class MollyTestDialog : public QDialog {
    Q_OBJECT
public:
    // Makes the transport (tests: a simulated device). Default: molly::HttpsTransport accepting any certificate.
    using TransportFactory = std::function<std::unique_ptr<lr::molly::Transport>(const lr::molly::Connection&)>;

    explicit MollyTestDialog(QWidget* parent = nullptr);
    ~MollyTestDialog() override;
    void setTransportFactory(TransportFactory f) { m_factory = std::move(f); }
    bool saveReport(const QString& path);      // the report as shown; false (and a line in the box) on failure

    QLineEdit* address() const { return m_address; }
    QLineEdit* user() const { return m_user; }
    QLineEdit* password() const { return m_password; }
    QPushButton* runButton() const { return m_run; }
    QPushButton* saveButton() const { return m_save; }
    QPlainTextEdit* output() const { return m_out; }
    bool running() const { return m_thread != nullptr; }

public slots:
    void run();
    void reject() override;

private:
    struct Job;
    void finish();
    void stopJob();

    TransportFactory m_factory;
    QLineEdit *m_address, *m_user, *m_password;
    QPushButton *m_run, *m_save;
    QPlainTextEdit* m_out;
    QString m_report;
    QThread* m_thread = nullptr;
    std::shared_ptr<Job> m_job;
};

}  // namespace lr::gui
