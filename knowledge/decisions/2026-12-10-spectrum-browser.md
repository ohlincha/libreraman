---
type: Decision
title: Spectrum browser, two plot tabs and the raw-data rule
description: How several spectra are shown and processed in the Measure area, and how raw files are protected.
tags: [gui, files, decision]
timestamp: 2026-12-10
---
# Spectrum browser (0.6.0)

Asked by the user after using Molly (2026-12-10), modelled on the file browser of older instrument software.

- The Measure plot has two tabs: *Latest* (newest spectrum, display processing from the baseline strip) and *All
  loaded* (every shown spectrum of the browser, each with its own colour, width and processing).
- Browser (*Spectra* + *Details*) in the side column under the area buttons, Measure area only (200 px). The area
  stack's minimum size is that of the shown area (AreaStack), so the other areas keep their width.
- Right-click per spectrum: colour, line width, hide/show, Process (baseline from the strip, normalise max/area,
  Savitzky-Golay 9, remove spikes, undo), save, save as, unload, unload all. Processing applies to that spectrum only;
  each step is listed in Details and saved as `# processing_steps:` (" | " between steps).
- Modified = any processing step (pencil icon); unsaved = `*` after the name.
- Raw-data rule (core/loadedset.h `Set::saveAction`): a processed spectrum whose file holds the recorded raw data is
  never overwritten without the question "This is no longer the recorded raw data. Save under a new name, or
  overwrite?" (default: new name `<file>_processed.csv`). A file that already holds processed data is overwritten
  without asking. Unload and closing warn about unsaved changes.
- Comment: free text beside the sample name, stored as `# comment:` in every spectrum measured (single and series).
- Copy plot / Save plot… (PNG 2000 px, SVG) in both plots' context menus.
- Reusable for LibreIR: core/loadedset.* has no widgets or instrument knowledge; gui/spectrumbrowser.* takes the
  baseline and folder from the host. The Data area keeps its own list (fitting, export, heat map).
