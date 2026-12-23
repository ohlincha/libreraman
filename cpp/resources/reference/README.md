# Reference library (shipped with LibreRaman)

Literature Raman band positions with citations and measured spectra from open data sets, added to the default library on first start (and to any library
with *Library ▸ Add reference entries*). Entries are peak lists, not spectra: positions, relative intensities
where the source gives them (0 = unknown), widths where stated, assignments, the source(s) read for each band,
the excitation laser, notes on composition/phase caveats and a confidence (high/medium/low).

Band positions are factual data taken from the cited papers; no spectra or figures are copied. RRUFF spectra are
not included: RRUFF's terms forbid redistribution (RRUFF IDs are listed so users can import them themselves).

| File | Contents | Compiled |
|---|---|---|
| battery.json | 33 battery materials: cathodes, anodes and carbons, binders and cellulose, electrolyte salts and anions, SEI products | 2026-11-23 (research agent, sources opened and read; spot-checked) |
| solvents.json | 26 solvents, ASTM E1840 shift standards and PET; several solvents positions only (intensity 0, from Flanagan & Glavin, Sci. Data 2025) | 2026-11-23 (Sonnet research agent; spot-checked; formic acid and C–H-only PE/PP/PMMA dropped) |
| interphase.json | 7 measured spectra (488 nm): Li2CO3, LiPF6, Li2O, lithium acetate, MnF2, NiF2, PEO. Dryad doi:10.5061/dryad.v15dv421w, **CC0**; Karapin-Springorum et al., Sci. Data 2025. LiF (no first-order Raman) and LiH left out | 2026-11-23 (tools/make_spectra.py) |
| polymers.json | 24 measured spectra (21 at 532 nm, 3 at 780 nm): polymers incl. PE/HDPE/LDPE, PP, PTFE, PVDF, nylon/PA, PET, PMMA, EPS, PI, PEEK, ABS. OSF osf.io/7cqv4, **CC BY 4.0**; Miller et al., Sci. Data 9, 780 (2022), doi:10.1038/s41597-022-01883-5. One spectrum per polymer (most typical replicate). PEEK, PI and PEI were measured at 780 nm; their axis is corrected by +7 cm-1. Withdrawn spectra: see below | 2026-11-23 (tools/make_spectra.py) |
| electrolyte.json | 15 electrolyte entries: EC, PC, DMC, EMC, DEC, FEC, VC; EC and PC coordinated to Li+; LP30; [Li(G4)]+; BF4- free/aggregated and ClO4- contact ion pairs; BOB- in solution; solid LiDFOB. Literature band lists; EMC, DEC (SERS) and FEC (SERS) low confidence | 2026-11-23 (Opus research agent, then papers read directly: Allen 2014, Henderson 2020, Holomb 2006, Han 2013, Dorris 1967) |
| rod.json | 415 measured spectra, mostly minerals and inorganic compounds (quartz, fused silica, corundum, calcite, gypsum, TiO2 polymorphs, iron/cobalt/manganese oxides, Li2CO3, Li3PO4, SiC, ZrO2, CeO2, glasses). Raman Open Database, **CC0**; one spectrum per compound (532 nm preferred, then 514/488, 633, 780/785), at most one point per 2 cm-1, intensity scaled 0-1, as deposited (calibration varies: a few are 4-8 cm-1 off). Depositor and ROD code in each entry. Left out: ROD 3500085 ("cobalt(II) oxide", actually a polystyrene spectrum) | 2026-11-23 (tools/make_spectra.py, full ROD zip, 1133 files) |

Format: an array of `{name, formula, cas, cls, tags, laser_nm, peaks: [{position, intensity, width, label}],
sources: [{ref, doi_or_url, covers}], rruff_id, notes, confidence}`. Bump `kReferenceVersion` in
`src/core/library.cpp` when files change so existing default libraries receive new entries.

Spectra entries carry `"spectrum": {label, processed, x, y}` and their own `"licence"`; LibreRaman picks their peak
tables on import. Attribution for CC BY data is kept in each entry's licence and sources. Regenerate with
`tools/make_spectra.py` from the original downloads (not kept in the repository).

## Check of 2026-12-23 and withdrawn spectra

Every polymer and interphase spectrum was looked at and compared with published bands. Opened sources: PE, PP, PVC, PET, PC, PS, PLA, PMMA
PMC9637219; PLA, PBS doi:10.3390/coatings11111330; PEEK
doi:10.3390/ma17153755; PTFE doi:10.1038/s41467-025-67299-y; ABS doi:10.3390/nano13101588; PCL doi:10.1155/ijbm/9230130;
PE doi:10.3762/bjnano.17.117; NBR doi:10.1155/ijm/7513883; PVDF doi:10.3390/ijms222111373; LiPF6 doi:10.1038/s41597-024-04236-6.
**Not verified against an opened source** (bands fit the structure): POM, PPS, PPO, PI, PEI, PA, nylon, PETG, FEP, and of interphase.json
MnF2, NiF2, lithium acetate, PEO.
The minerals were checked automatically (D and G pair, no bands, broad or high main band, duplicates, position of the main
band of well-known minerals), not one by one.

`withdrawn.json` lists the spectra taken out. On an update LibreRaman removes them from a library; an entry the user has edited
stays and gets the tag "withdrawn" and the reason in its notes. The matcher leaves out these spectra (key and label) in
every library, updated or not.

| Entry | Sample | Reason |
|---|---|---|
| Butadiene rubber (BR) | OSF PLAS226 | the spectrum shows the D and G bands of carbon, not the polymer |
| Cellulose (measured spectrum) | OSF BIOL005 | the spectrum shows the D and G bands of carbon, not cellulose |
| Chitin | OSF BIOL022 | the spectrum shows the D and G bands of carbon, not chitin |
| SBS (styrene butadiene styrene) | OSF PLAS113 | no bands of styrene (1001 cm-1) or butadiene (1665 cm-1) |
| PFA (perfluoroalkoxy alkane) | OSF PLAS216 | the spectrum is polyethylene; the CF2 bands (733, 1381 cm-1) are absent |
| Fluoroelastomer (FPM/FKM) | OSF PLAS031 | the spectrum is polyethylene-like; no bands of a fluoropolymer |
| Polycarbonate (PC) | OSF PLAS236 | the spectrum is a terephthalate polyester (1615 and 1725 cm-1, as PET); the band of polycarbonate at 889 cm-1 is absent |
| PBS (polybutylene succinate) | OSF PLAS137 | the spectrum is a terephthalate polyester (1615 and 1725 cm-1, as PET); PBS has no aromatic ring |
| PBAT (polybutylene adipate terephthalate) | OSF PLAS140 | the spectrum cannot be told from PET: not verified as PBAT |
| Poly(vinyl alcohol) (PVA) | OSF PLAS052 | the spectrum is a terephthalate polyester (1615 and 1725 cm-1, as PET); PVA has neither ring nor carbonyl |
| Poly(lactic acid) (PLA) | OSF PLAS171 | the spectrum is polypropylene with a strong foreign band at 835 cm-1; the band of PLA at 872 cm-1 is absent |
| Poly(vinyl chloride) (PVC) | OSF PLAS151 | the spectrum is that of a phthalocyanine pigment (about 677, 1343 and 1525 cm-1), not of the polymer; the C-Cl bands (636, 695 cm-1) are absent |
| Natural rubber latex | OSF PLAS221 | the spectrum is that of a phthalocyanine pigment (about 677, 1343 and 1525 cm-1), not of the polymer |
| Nitrile rubber (NBR) | OSF PLAS259 | the spectrum is that of a phthalocyanine pigment (about 677, 1343 and 1525 cm-1), not of the polymer (only weak bands of the rubber) |
| Polystyrene (measured spectrum) | OSF PLAS187 | bands of a dye (1224, 1386, 1488 cm-1) beside polystyrene; use the entry Expanded polystyrene (EPS) |
| Polyethylene, ultra-high molecular weight (UHMWPE) | OSF PLAS032 | fluorescence and foreign bands (1321, 1606 cm-1); none of the bands of polyethylene |
| Cellulose acetate (CA) | OSF PLAS163 | fluorescence and artefacts; no bands of cellulose acetate |
| Alginate | OSF BIOL006 | fluorescence only; no bands of alginate |
| Poly(ethylene terephthalate) (PET, measured spectrum) | OSF PLAS115 | fluorescence and artefacts; replaced by the spectrum of another sample |
| Europium oxide | ROD 3500047 | luminescence of Eu(III), not Raman bands |
| Samarium (III) oxide | ROD 3500097 | luminescence of Sm(III), not Raman bands |
| Tungsten dioxide | ROD 3500019 | the spectrum is WO3 (807, 713, 270 cm-1), not WO2 |
| Vanadium (IV) oxide | ROD 3500098 | the spectrum is V2O5 (140, 282, 991 cm-1), not VO2 (194, 224, 613 cm-1) |
| Lithium metaborate | ROD 3500090 | the strongest bands (1089, 94, 192, 155 cm-1) are those of lithium carbonate |
| Pyrite | ROD 1000267 | bands at 321, 342 and 362 cm-1; pyrite has 343, 379 and 430 cm-1 |
| Cobalt (II) oxide | ROD 3500085 | the spectrum is polystyrene, not cobalt oxide |
