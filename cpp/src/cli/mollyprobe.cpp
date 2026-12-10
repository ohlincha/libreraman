// Molly's connection test on the command line (mollyprobe.h). Temporary: removed in a later release.
#include "mollyprobe.h"

#include <QFile>
#include <cstdio>
#include <iostream>
#include <string>

#if defined(Q_OS_WIN)
#include <windows.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

#include "core/molly.h"

namespace lr::cli {

const char* const MOLLY_PROBE_USAGE =
    "usage: LibreRamanCLI molly-probe --host HOST [--port 8443] --user USER [--password-stdin] [--out FILE]\n"
    "  Connection test: sends GET /soap/Info?wsdl and one GetDeviceStatus (nothing that changes the device),\n"
    "  prints the TLS session, both answers and whether a connection file is needed, and writes the same\n"
    "  report to FILE (default molly-probe.txt). The password is asked for without echo (or read from stdin\n"
    "  with --password-stdin); it is never written. Exit code 0 when the device answered both requests.\n";

namespace {

void err(const QString& s) {
    std::fputs((s + "\n").toUtf8().constData(), stderr);
    std::fflush(stderr);
}

// One line from the terminal without echo (stdin when it is not a terminal).
QString readPassword(bool prompt) {
    if (prompt) {
        std::fputs("Password: ", stderr);
        std::fflush(stderr);
    }
#if defined(Q_OS_WIN)
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    const bool console = prompt && GetConsoleMode(h, &mode);
    if (console) SetConsoleMode(h, mode & ~DWORD(ENABLE_ECHO_INPUT));
#else
    termios old{};
    const bool console = prompt && isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &old) == 0;
    if (console) {
        termios quiet = old;
        quiet.c_lflag &= ~tcflag_t(ECHO);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet);
    }
#endif
    std::string line;
    std::getline(std::cin, line);
#if defined(Q_OS_WIN)
    if (console) SetConsoleMode(h, mode);
#else
    if (console) tcsetattr(STDIN_FILENO, TCSAFLUSH, &old);
#endif
    if (prompt) std::fputs("\n", stderr);
    QString p = QString::fromStdString(line);
    if (p.endsWith(QLatin1Char('\r'))) p.chop(1);
    return p;
}

}  // namespace

int runMollyProbe(const QStringList& args) {
    QString host, user, outPath = QStringLiteral("molly-probe.txt");
    int port = 8443;
    bool fromStdin = false;
    for (int i = 0; i < args.size(); ++i) {
        const QString o = args[i];
        if (o == QLatin1String("-h") || o == QLatin1String("--help")) {
            std::fputs(MOLLY_PROBE_USAGE, stdout);
            return 0;
        }
        if (o == QLatin1String("--password-stdin")) {
            fromStdin = true;
            continue;
        }
        if (!QStringList{"--host", "--port", "--user", "--out"}.contains(o) || i + 1 >= args.size()) {
            std::fputs(MOLLY_PROBE_USAGE, stderr);
            err(QStringLiteral("molly-probe: error: unexpected argument %1").arg(o));
            return 2;
        }
        const QString v = args[++i];
        if (o == QLatin1String("--host")) host = v.trimmed();
        else if (o == QLatin1String("--user")) user = v;
        else if (o == QLatin1String("--out")) outPath = v;
        else {
            bool ok = false;
            port = v.toInt(&ok);
            if (!ok || port < 1 || port > 65535) {
                err(QStringLiteral("molly-probe: error: --port must be 1-65535"));
                return 2;
            }
        }
    }
    if (host.isEmpty() || user.isEmpty()) {
        std::fputs(MOLLY_PROBE_USAGE, stderr);
        err(QStringLiteral("molly-probe: error: --host and --user are required"));
        return 2;
    }
    if (!molly::isValidHost(host)) {
        err(QStringLiteral("molly-probe: error: \"%1\" is not an address").arg(host));
        return 2;
    }
    molly::preferOpenSsl();
    if (const QString p = molly::tlsProblem(); !p.isEmpty()) {
        err(QStringLiteral("error: ") + p);
        return 1;
    }
    const QString password = readPassword(!fromStdin);
    molly::ProbeResult r;
    try {
        r = molly::runProbe(host, port, user, password);
    } catch (const std::exception& e) {
        err(QStringLiteral("error: ") + QString::fromUtf8(e.what()));
        return 1;
    }
    std::fputs(r.report.toUtf8().constData(), stdout);
    std::fflush(stdout);
    QFile f(outPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(r.report.toUtf8()) < 0) {
        err(QStringLiteral("error: cannot write %1: %2").arg(outPath, f.errorString()));
        return 1;
    }
    f.close();
    err(QStringLiteral("Report written to %1").arg(outPath));
    return r.answeredBoth ? 0 : 1;
}

}  // namespace lr::cli
