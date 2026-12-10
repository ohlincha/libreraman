---
type: Instrument
title: Molly (handheld dual-laser Raman, network)
description: How LibreRaman drives Molly and how the window adapts to it.
tags: [instrument, molly]
timestamp: 2026-12-09
---
# Molly

Handheld Raman spectrometer, 785 + 852 nm, shifted-excitation fluorescence removal in the device; returns a
finished 300-3200 cm⁻¹ spectrum (2 cm⁻¹ steps, 1451 points). Protocol: `docs/protocols/molly.md`; driver
`cpp/src/core/molly.h`. First used on the instrument 2026-12-10 (0.5.1): connection test passed (the device ignores
the SOAP namespace), spectra recorded without problems.

- Choice: Instrument > Cora 5000 / Molly, QSettings `instrument/kind` (cora | molly; default Cora). Switching
  reconnects (simulator stays simulator).
- Connection file: `<configDir>/molly.conf` (owner-only). Since 0.5.1 written by the "Connect to Molly" dialog
  (Instrument > Molly connection…, also shown when Molly is chosen without a file): address, user, password; the
  namespace from molly::discoverNamespace (placeholder `urn:libreraman:molly` if the device ignores it, else WSDL or
  fault, each confirmed by GetDeviceStatus); "Load connection file…" imports the owner's file instead. The address
  (Instrument > Molly address…, dock 10.10.0.1) and the remembered certificate live there too, so there is one
  home for each setting. Whether the real device reveals/ignores its namespace is unknown (untested).
- Help > Molly connection test… and `LibreRamanCLI molly-probe` (one core function, molly::runProbe): temporary,
  to be removed in a later release (it served on 2026-12-10).
- Measure page: "automatic" (ticked by default) sends integration 0 / scans 0; unticked, Exposure (shown as
  Integration) and Scans are sent. Hidden: pre-bleach, background, laser choice, Focus, "laser stays on",
  Acquire until S/N (needs a laser-off background), Signal and Dark level rows. Minimum series interval
  ≈ 2 s + 11 × integration × scans + 0.5 s.
- Status strip: CHANNEL "785 + 852 nm", TIP (detected tip of the last result, grey, "at the last spectrum")
  instead of COMPARTMENT, LASER on while measuring, no ARM. The device's status holds no tip, laser or battery (WSDL
  of 2026-12-10: serial, versions, model, OVP only), so a tip change shows with the next spectrum; live would need
  `ReadTip` (Maintenance, binary, unrecorded).
- Laser switched off at the device (2026-12-10, user): MeasureSample is refused with the generic fault "measurement
  failed" (~0.7 s, both recorded first attempts too). Since 0.6.1 (Andy: "arming works as a concept for both Molly
  and Cora") a "measurement failed" within 1.8 s is NotArmed, "Not armed: arm the laser on Molly, then measure
  again." (lr::kNotArmedMolly beside kNotArmedCora in errors.h); MollyInstrument::arm() is Unknown until the first
  attempt, NotArmed after such a refusal, Armed after a spectrum; Status.armKnown/armInferred carry it to the LASER
  tile (OFF / NOT ARMED / ARMED "at the last spectrum"); a series never waits for an inferred arming. Later faults
  keep the device's text. Untested on the instrument; a recording with the laser off and with nothing at the tip
  would show whether other refusals look the same. Simulator bar (Molly): tip (vial/bag) and "Laser armed"
  (pushed to each new simulated device on connect). Calibration area: one sentence + OQ/PQ state; no shut-down or closing question.
- Layout at 1229×691 (1536×864, 125 %): the settings column fits exactly without the simulator bar; with the
  simulator bar it scrolls by the bar's height (Cora: 114 px, pre-existing; the window's minimum width is 1289).
