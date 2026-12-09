# CI check that a deployed or installed LibreRaman folder makes Molly's TLS 1.0 connection with its own OpenSSL:
# runs test_molly (built in the same job) from a copy of the folder, with a clean PATH (Windows only, plus Git's
# usr\bin for the openssl command that makes the test certificate; that folder has no libssl-3-x64.dll).
#   check-tls.ps1 -App dist-cpp\LibreRaman -Test build\test_molly.exe -QtTest $env:QT_ROOT_DIR\bin\Qt6Test.dll
param([Parameter(Mandatory)] [string]$App, [Parameter(Mandatory)] [string]$Test, [Parameter(Mandatory)] [string]$QtTest)
$ErrorActionPreference = "Stop"
foreach ($f in "libssl-3-x64.dll", "libcrypto-3-x64.dll", "tls\qopensslbackend.dll") {
  if (-not (Test-Path "$App\$f")) { throw "missing in ${App}: $f" }
}
$dir = Join-Path $env:RUNNER_TEMP ("tls-check-" + [guid]::NewGuid().ToString("N").Substring(0, 8))
Copy-Item -Recurse $App $dir
Copy-Item $Test, $QtTest $dir
$git = "$env:ProgramFiles\Git\usr\bin"
if (-not (Test-Path "$git\openssl.exe")) { throw "no openssl command at $git" }
if (Test-Path "$git\libssl-3-x64.dll") { throw "$git has libssl-3-x64.dll: the check would not be clean" }
foreach ($s in "$env:SystemRoot\System32", $env:SystemRoot) {
  if (Test-Path "$s\libssl-3-x64.dll") { throw "$s has libssl-3-x64.dll: the check would not show the shipped one" }
}
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\WindowsPowerShell\v1.0;$git"
Remove-Item env:QT_PLUGIN_PATH, env:QML2_IMPORT_PATH -ErrorAction SilentlyContinue
$env:QT_QPA_PLATFORM = "offscreen"
$env:LIBRERAMAN_REQUIRE_TLS_TEST = "1"
# (a log file, not the pipe: a crash would lose what was still buffered, and with it the failing test's name)
$log = Join-Path $dir "test_molly.txt"
& "$dir\$(Split-Path -Leaf $Test)" -o "$log,txt"
$code = $LASTEXITCODE
$out = if (Test-Path $log) { Get-Content $log } else { @() }
$out
if ($code -ne 0) { throw "test_molly failed in the deployed folder ($code)" }
if (-not ($out | Select-String -SimpleMatch "PASS   : TestMolly::httpsAgainstOldTls")) { throw "TLS 1.0 test did not pass" }
if (-not ($out | Select-String -Pattern 'TLS backend "openssl"')) { throw "not the OpenSSL backend" }
"TLS 1.0 through the shipped OpenSSL: OK"
