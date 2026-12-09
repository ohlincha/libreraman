#!/usr/bin/env bash
# CI check that a deployed LibreRaman.app makes Molly's TLS 1.0 connection with its own OpenSSL (Contents/Frameworks):
# runs test_molly (built in the same job) from Contents/MacOS of a copy of the bundle, linked against the bundle's
# Qt, and checks with DYLD_PRINT_LIBRARIES that libssl/libcrypto came from the bundle. The openssl command (system
# LibreSSL is enough) makes the test certificate.
#   check-tls.sh LibreRaman.app build/test_molly "$QT_ROOT_DIR/lib" [arch]
set -euo pipefail
app=$1 test=$2 qtlib=$3 arch=${4:-}
for f in Frameworks/libssl.3.dylib Frameworks/libcrypto.3.dylib PlugIns/tls/libqopensslbackend.dylib; do
    test -f "$app/Contents/$f" || { echo "ERROR: missing in the bundle: $f"; exit 1; }
done
dir=$(mktemp -d "${RUNNER_TEMP:-/tmp}/tls-check.XXXXXX")
ditto "$app" "$dir/LibreRaman.app"
b="$dir/LibreRaman.app/Contents"
cp "$test" "$b/MacOS/test_molly"
[ -d "$b/Frameworks/QtTest.framework" ] || ditto "$qtlib/QtTest.framework" "$b/Frameworks/QtTest.framework"
# the bundle's frameworks instead of the build tree's
otool -l "$b/MacOS/test_molly" | awk '$1 == "cmd" && $2 == "LC_RPATH" {r = 1} r && $1 == "path" {print $2; r = 0}' |
    sort -u | while read -r p; do install_name_tool -delete_rpath "$p" "$b/MacOS/test_molly"; done
install_name_tool -add_rpath @executable_path/../Frameworks "$b/MacOS/test_molly"
codesign --force --sign - "$b/MacOS/test_molly"
log="$dir/test.log"
set +e
# (arch is a system binary: SIP drops DYLD_* variables given to it, so arch itself sets DYLD_PRINT_LIBRARIES)
if [ -n "$arch" ]; then run=(arch "-$arch" -e DYLD_PRINT_LIBRARIES=1); else run=(env DYLD_PRINT_LIBRARIES=1); fi
env -u QT_PLUGIN_PATH -u QML2_IMPORT_PATH -u DYLD_LIBRARY_PATH -u DYLD_FRAMEWORK_PATH -u DYLD_FALLBACK_LIBRARY_PATH \
    QT_QPA_PLATFORM=offscreen LIBRERAMAN_REQUIRE_TLS_TEST=1 "${run[@]}" "$b/MacOS/test_molly" > "$log" 2>&1
code=$?
set -e
grep -v '^dyld' "$log" | tail -40
echo "OpenSSL loaded:"; grep -E 'libssl|libcrypto' "$log" | sort -u || true
[ "$code" -eq 0 ] || { echo "ERROR: test_molly failed ($code)"; exit 1; }
grep -q 'PASS   : TestMolly::httpsAgainstOldTls' "$log" || { echo "ERROR: the TLS 1.0 test did not pass"; exit 1; }
grep -q 'TLS backend "openssl"' "$log" || { echo "ERROR: not the OpenSSL backend"; exit 1; }
grep -q "$b/Frameworks/libssl.3.dylib" "$log" || { echo "ERROR: libssl not loaded from the bundle"; exit 1; }
# (macOS's own LibreSSL, /usr/lib/libssl.48.dylib etc., may be loaded by system libraries: another library)
if grep -E 'lib(ssl|crypto)\.3\.dylib' "$log" | grep '^dyld' | grep -v "$b/Frameworks/"; then
    echo "ERROR: an OpenSSL library from outside the bundle was loaded"; exit 1
fi
echo "TLS 1.0 through the bundle's OpenSSL${arch:+ ($arch)}: OK"
