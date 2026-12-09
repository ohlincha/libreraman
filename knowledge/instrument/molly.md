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
`cpp/src/core/molly.h`. Untested on the instrument so far (simulator only).

- Choice: Instrument > Cora 5000 / Molly, QSettings `instrument/kind` (cora | molly; default Cora). Switching
  reconnects (simulator stays simulator).
- Connection file: `<configDir>/molly.conf` (owner-only). Since 0.5.1 written by the "Connect to Molly" dialog
  (Instrument > Molly connection…, also shown when Molly is chosen without a file): address, user, password; the
  namespace from molly::discoverNamespace (placeholder `urn:libreraman:molly` if the device ignores it, else WSDL or
  fault, each confirmed by GetDeviceStatus); "Load connection file…" imports the owner's file instead. The address
  (Instrument > Molly address…, dock 10.10.0.1) and the remembered certificate live there too, so there is one
  home for each setting. Whether the real device reveals/ignores its namespace is unknown (untested).
- Help > Molly connection test… and `LibreRamanCLI molly-probe` (one core function, molly::runProbe): temporary,
  to be removed in 0.5.2.
- Measure page: "automatic" (ticked by default) sends integration 0 / scans 0; unticked, Exposure (shown as
  Integration) and Scans are sent. Hidden: pre-bleach, background, laser choice, Focus, "laser stays on",
  Acquire until S/N (needs a laser-off background), Signal and Dark level rows. Minimum series interval
  ≈ 2 s + 11 × integration × scans + 0.5 s.
- Status strip: CHANNEL "785 + 852 nm", TIP (detected tip of the last result) instead of COMPARTMENT, LASER on
  while measuring, no ARM. Calibration area: one sentence + OQ/PQ state; no shut-down or closing question.
- Layout at 1229×691 (1536×864, 125 %): the settings column fits exactly without the simulator bar; with the
  simulator bar it scrolls by the bar's height (Cora: 114 px, pre-existing; the window's minimum width is 1289).
