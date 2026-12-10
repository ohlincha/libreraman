---
type: Index
title: LibreRaman knowledge bundle
description: Facts, methods and decisions behind LibreRaman, in Open Knowledge Format (OKF v0.1).
timestamp: 2026-11-23
---
# LibreRaman knowledge

Format: [OKF v0.1](https://github.com/GoogleCloudPlatform/knowledge-catalog/tree/main/okf): one concept per
Markdown file, YAML frontmatter (`type` required), plain links between files. Add a file when a fact or decision
would otherwise live only in a chat or a head; record changes in [log.md](log.md).

- Instrument: [Cora 5000](instrument/cora-5000.md), [Molly](instrument/molly.md); other lab instruments and PCs: shared bundle in the parent folder (`../knowledge/`, outside this repo)
- Processing: [baselines](processing/baselines.md), [intensity response](processing/intensity-response.md),
  [acquisition checks: laser damage, until S/N, repeats](processing/acquisition-checks.md)
- Formats: [spectrum CSV](formats/spectrum-csv.md)
- Build: [toolchain and tests](build/toolchain.md)
- Decisions: [Python package unmaintained](decisions/2026-11-23-python-unmaintained.md),
  [532 nm only](decisions/2026-11-23-532-only.md), [spectrum browser and raw-data rule](decisions/2026-12-10-spectrum-browser.md), [arPLS 6 default](decisions/2026-11-23-arpls-default.md) (supersedes [SNIP 4th order default](decisions/2026-11-23-snip4-default.md),
  [snip4 for library matching](decisions/2026-11-23-snip4-matching.md))
- Reviews: [codex + Gemini of 0.6.0, verdicts (2026-12-10)](review-2026-12-10.md)
