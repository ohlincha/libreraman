# Molly: network protocol

Molly is a handheld dual-laser Raman spectrometer (785 and 852 nm). It removes fluorescence itself by shifted
excitation (three slightly shifted excitation lines per laser) and joins the two lasers' ranges, so a measurement
returns a finished spectrum. Driver: `cpp/src/core/molly.h`. Untested on the instrument so far.

## Connection

- Ethernet through the dock: device `10.10.0.1`, computer fixed `10.10.0.2`, mask `255.255.255.0`. The device
  hands out no addresses. Wi-Fi is also offered by the device (address: the one set on the device).
- HTTPS on port 8443, TLS 1.0 only (RSA key exchange, AES-256-CBC, SHA-1). LibreRaman uses Qt's OpenSSL backend
  for it (cipher string `HIGH:!aNULL:!eNULL:!PSK:!SRP:@SECLEVEL=0`: strong authenticated suites only, AES256-SHA among them) and refuses a peer without a certificate. The certificate is signed by the
  maker's own root; LibreRaman instead remembers the device's certificate on the first connection.
- SOAP 1.1 over HTTP/1.1, one connection per call (`Connection: close`), HTTP Basic login.
- `POST /soap/<Service>?` with `Content-Type: text/xml` and an empty `SOAPAction`.
- Large answers use chunked transfer coding.
- The XML namespace of the services and the login belong to the maker and are not published here. The user enters
  address and login; the namespace is found on the first connection (below) or read from the owner's connection
  file. Both end up in `molly.conf` (a `[molly]` section of `key=value` lines: namespace, user, password, host,
  port, certificate_sha256; values as written, no quoting; `;` and `#` start comments).

## First connection: finding the namespace

Only reading requests, in this order (`molly::discoverNamespace`):

1. `POST /soap/Info?` `GetDeviceStatus` with the placeholder namespace `urn:libreraman:molly`. A status answer
   means the device ignores the namespace: the placeholder is stored and used.
2. `GET /soap/Info?wsdl` (with the login, no body). From the WSDL: the `targetNamespace` of the schema that declares
   `GetDeviceStatus` (or the `namespace` of its `soap:body`), then the WSDL's `targetNamespace`. Each candidate is
   confirmed with one `GetDeviceStatus`. A namespace named in the fault answered to request 1 is tried last, confirmed
   the same way.

If none is confirmed, the user loads a connection file. Untested on the instrument: it is not known yet whether the
device serves a WSDL or checks the namespace. The connection test (Help → Molly connection test, `LibreRamanCLI
molly-probe`) sends exactly `GET /soap/Info?wsdl` and one `GetDeviceStatus` with namespace `urn:example:probe` and
reports both answers.

## Calls used

| Service | Call | Answer |
|---|---|---|
| Info | `GET /soap/Info?wsdl` | the service description (first connection and connection test only) |
| Info | `GetDeviceStatus` | serial, firmware/software/boot versions, model, qualification (OQ/PQ status, date, validity in s) |
| Info | `GetDeviceStatusUpdate(status)` | long poll: the device holds the call ~40 s and answers with its status, sooner when it changes |
| OVP | `GetValidationList` | names of the stored qualification records |
| Measurement | `MeasureSample(params)` | the result (below); blocks until the measurement is done |
| Measurement | `CancelMeasurement` | 0 |

`params`: `integrationTime` (ms, 0 = automatic), `scans` (0 = automatic), `useLaser785` and `useLaser852` (both 1),
`flags` (0), `temperatures` (empty), `tip` (`any` = the fitted tip). Automatic chose 750 ms × 1. The wall time is
about 2 s + 11 × the total integration time (the six excitations); LibreRaman waits 1.5 × that plus 60 s for the
answer and allows at most 60 s × 1000 scans. The spectral range is not a device setting:
the device always returns 300-3200 cm⁻¹ and a narrower range is cut on the computer.

Result: `spectrum` (`data`, `xAxis`: 300-3200 cm⁻¹, 2 cm⁻¹ steps, ~1451 points), `spectra785` and `spectra852`
(three spectra each: 1199-3201 and 299-2201 cm⁻¹), `tip` (detected: `vial`, `bag`, ...), `neonReference`,
`neonCorrection`, `ccdOverload`, `validated`, `ovpStatus`, versions, serial, `operatorName`, `scans`,
`totalAcquisitionTime` (ms), `flags`, `error`.

Errors are SOAP faults (`soap:Receiver` with a text and no detail). A refused measurement is always "measurement
failed", answered within about 0.7 s. On 2026-12-10 that was the laser switched off (not armed) at the instrument.
LibreRaman treats a fault "measurement failed" answered within 1.8 s (before any light could have been collected)
as *not armed*, in the same words as Cora's refusal: "Not armed: arm the laser on Molly, then measure again."
(`molly::refused`, `molly::faultMessage`, thrown as `NotArmed`), and shows the LASER tile as *NOT ARMED* until the
next spectrum (*ARMED, at the last spectrum* after one; unknown, shown as *OFF*, before the first attempt). The
device cannot be asked whether it is armed. Whether other refusals (e.g. nothing in front of the tip) give the same
fast fault is not known; untested on the instrument beyond that day's recording.

The status (`GetDeviceStatus`, `GetDeviceStatusUpdate`) holds only serial, versions, model and qualification: no
laser, battery or tip. The tip is known only from a measurement's result. The Maintenance service lists
`ReadTip()` (the tip's memory, binary, format unknown); it has not been recorded and is not used.

## Not used

The device also stores its handheld results, libraries, users and qualification records (Data, Setup, Admin and
OVP services). Qualification (OQ/PQ) by the maker's program measures polystyrene and calcite and then writes a new
record to the device; LibreRaman sends nothing that writes to the device.
