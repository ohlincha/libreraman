#pragma once
// `LibreRamanCLI molly-probe --host H [--port 8443] --user U [--password-stdin] [--out FILE]`: Molly's
// connection test (molly::runProbe). Temporary: removed in 0.5.2 together with Help > Molly connection test.
#include <QStringList>

namespace lr::cli {

int runMollyProbe(const QStringList& args);    // args after "molly-probe"
extern const char* const MOLLY_PROBE_USAGE;

}  // namespace lr::cli
