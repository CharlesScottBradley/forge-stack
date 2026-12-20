# PrintGuard and ForgeECS: Technical Report and Benchmark Results (v3.1)

*Author: Charles Scott Bradley. License: MIT + NO CLAUDE License (MITNC-1.0, SPDX `LicenseRef-MITNC-1.0`). Measured on local Apple Silicon M5 Max (`arm64-apple-darwin`), `clang++ 17 -O3 -Wall -Wextra -Werror` (0 warnings), OpenCascade 7.9 (with XDE OCAF), Z3 4.16, SQLite 3.53, SDL2, and local Apple Silicon MLX (`HF_HUB_OFFLINE=1`). Verified in CI on Ubuntu 24.04 GCC 13 with OpenCascade 7.6. Cloud API calls: 0.*

## 1. The Problem

Aerospace and defense manufacturing runs on legacy Technical Data Packages (TDPs): multi-page 2D PDFs, scanned paper prints, stroked-font CAD drawings, 3D STEP single-part and assembly models, Parts Lists, and military specification notes. All of these files live inside ITAR and CMMC perimeters, where sending blueprints to consumer cloud APIs is prohibited.

Two failure modes make naive vision-language automation unsafe on defense prints:

1. **Silent hallucinations on engineering syntax.** A general-purpose vision model reads a geometric tolerance symbol wrong (`ProfileOfLine` instead of `ProfileOfSurface`, `Perpendicularity` instead of `Position`), drops or invents a datum letter, or misreads a hole diameter by 0.020 inches. If that error passes silently into CAM or quoting, a shop machines scrap out of a $50,000 forging or fails an AS9102 / NAVSEA audit.
2. **No ground truth at inference time.** On a newly received customer drawing, you do not have an answer key. Verification has to rely on invariants that already exist inside the package: ASME Y14.5 grammar and tolerance-stack math, the paired 3D STEP B-Rep geometry and assembly hierarchy, 3D STEP AP242 semantic PMI, the DoD/SAE/ASTM specification graph, and the shop's own machine-capability constraints.

`forge-stack` splits this problem cleanly between airgapped perception and deterministic C++20 verification, then carries the verified output directly into a C++20 factory simulation engine over one shared Typed Factory IR (`F-IR`).

## 2. Architecture

Both halves of `forge-stack` compile to and read from the same C++20 header-only `F-IR` schema (`fir/include/fir/types.hpp`, `fir/include/fir/json_io.hpp`, `fir/schemas/fir_part_spec.schema.json`).

### Path 1: PrintGuard v3.1 (Airgapped TDP Compiler and Zero-Ground-Truth Verifier)

- **Formal ASME Y14.5 and Z3 SMT Engine (`printguard/cpp/y145_validator.cpp`):** Enforces ASME Y14.5-1994, 2009, and 2018 rules (`Y145_001` through `Y145_009`) plus two Z3 4.16 SMT solvers: Rule #1 envelope containment (`Y145_010`) and 1D tolerance-chain nominal and worst-case consistency with exact counterexample witnesses (`Y145_011`).
- **Native OpenCascade B-Rep, Thread, NURBS, Assembly STEP, and XDE Face-Bound AP242 PMI Verifier (`printguard/cpp/step_checker.cpp`):**
  - *Single-Part Metrology (`STEP_001` through `STEP_008`):* Checks bounding envelope (`STEP_001`), cylindrical diameters (`STEP_002`), hole pattern quantities (`STEP_003`), parallel planar spacings and hole-to-hole axis spacings (`STEP_004`), fillet radii (`STEP_005`), bore/pocket depths (`STEP_006`), internal/external thread tap-drill minor diameters and depths against an embedded ASME B1.1 (UNC/UNF) and ISO 261 (Metric M2 through M24) table (`STEP_007`), and freeform B-Spline/NURBS surface integrity and continuity (`STEP_008`).
  - *Native OpenCascade XDE Face-Bound STEP AP242 Semantic PMI (`PMI_001` through `PMI_004`):* Uses `STEPCAFControl_Reader` and `XCAFDoc_DimTolTool` to bind AP242 geometric tolerances directly to concrete `TopoDS_Face` B-Rep geometry (reporting bound face counts and `Plane`/`Cylinder`/`Freeform` surface types, such as 6/6 tolerances bound to 14 faces on `nist_ctc_01`, 22 tolerances to 36 faces on `nist_ctc_02`, and 12 tolerances to 29 faces on `nist_ctc_03`) alongside a single-pass ISO-10303-21 entity parser for complementary coverage across AP242 Edition 1, 2, and 3 files. Enforces `PMI_001` (datum mismatch), `PMI_002` (tolerance drift), `PMI_003` (missing FCF), and `PMI_004` (`AP242_PMI_FACE_TYPE_CONFLICT` when a 2D GD&T target feature type contradicts the XDE-bound 3D `TopoDS_Face` surface type).
  - *Multi-Part Assembly Reconciliation and Interference (`ASM_001` through `ASM_003`):* Parses `PRODUCT`, `PRODUCT_DEFINITION_FORMATION`, `PRODUCT_DEFINITION`, and `NEXT_ASSEMBLY_USAGE_OCCURRENCE` (`NAUO`) DAGs to compute exact flattened leaf occurrence counts against the 2D Parts List (`ASM_001` missing/extra component, `ASM_002` quantity mismatch) and runs AABB-prefiltered exact OpenCascade Boolean solid intersections (`BRepAlgoAPI_Common`, `ASM_003`).
- **AWS A2.4 Weld and BOM Cross-Checker (`printguard/cpp/weld_bom_validator.cpp`):** Catches hot-crack-prone fusion welds on 7075-T6 and 2024-T3, metallic arc welds on polymers, base-to-filler metallurgy mismatches (`WELD_001`), missing aerospace welding standards (`WELD_002`), degenerate weld sizes (`WELD_003`), duplicate or invalid BOM find numbers (`BOM_001`), and BOM-versus-title-block material contradictions (`BOM_002`).
- **Offline DLA ASSIST Graph and Zero-Code Prime/Navy Overlay Engine (`assist_graph.cpp`, `custom_overlay.cpp`):** Ships a read-only SQLite database of **1,976 real defense and aerospace specification records** (`data/locked/assist_specs.db`, 542 superseded, 382 canceled, 0.0046 ms mean indexed lookup). Within those 1,976 records, **186 curated specifications** carry explicit alloy-compatibility, process-routing, and NADCAP trigger rules (including public Navy/SUBSAFE welding, NDT, and Level I traceability standards: `NAVSEA S9074-AQ-GIB-010/248`, `NAVSEA S9074-AR-GIB-010/278`, `NAVSEA T9074-AS-GIB-010/271`, `MIL-STD-271`, `MIL-STD-2035`, `MIL-STD-2132`, `MIL-S-1222`, `MIL-STD-1689`, and `NAVSEA 0900-LP-003-8000`), while the remaining 1,790 DoD index records provide status and supersession lookup (`allowed_materials = "all"`, `nadcap_required = 0`). Because production aerospace and Navy shops rely heavily on program-specific and prime-contractor specifications (such as SUBSAFE Level I work packages and customer STP/EPS standards), the zero-code JSON overlay layer (`--custom-specs`, demonstrated in `data/examples/aerospace_shop_overlay.json` and `data/examples/navy_subsafe_overlay.json`, plus `--shop-rules` for `SHOP_001` through `SHOP_004`) is the primary production integration layer.
- **Airgapped Multi-Backend Local Perception and Zero-Leakage GD&T ROI Detector (`printguard/python/`):**
  - *Zero-Leakage GD&T ROI Detector (`gdt_roi_detector.py`):* Detects both horizontal 2D orthographic and angled isometric 3D MBE PMI (ASME Y14.41) Feature Control Frame clusters via convex 4-gon parallelogram contours on inverted grayscale stroke masks plus interior-glyph verification, filtered by a lightweight classifier trained strictly on 1,800 programmatically synthesized crops (`94.2%` synthetic validation accuracy, zero NIST or DEVCOM training pixels). Deskews angled frames back to 0 degrees and renders upright 400-DPI crops.
  - *Pluggable Airgapped VLM Backends (`vlm_backends.py`, `vlm_gdt_extractor.py`):* Supports Apple Silicon `mlx` (`HF_HUB_OFFLINE=1`) and Linux/NVIDIA/CPU `vllm`, `llamacpp`, `ollama`, and `openai-compat` local servers. Enforces a hard `AirgapViolationError` guardrail that allows loopback hosts by default, requires explicit `--allow-lan-endpoint` for private RFC-1918 on-prem GPU servers, and unconditionally rejects all public cloud domains and public IPs. When invoked on 2D-only drawings without a paired 3D STEP model (`step_path=None`), `verify_and_filter_vlm_spec` keeps surviving numeric slots tagged `Inferred` rather than `Verified` to make ungrounded 2D values explicit.

### Path 2: ForgeECS and forge-view (C++20 Global Event-Driven SoA Factory Sandbox)

`ForgeECS` ingests verified `F-IR` `ProcessDAG` outputs from `PrintGuard` directly into a global chronological min-heap (`std::priority_queue`) Structure-of-Arrays (SoA) discrete-event simulator (`forge_ecs/cpp/`): 24 parametric OEM aerospace/defense bricks, zero priority inversion across shared machines, sequence-dependent SKU changeovers (`last_part_idx`), finite `buffer_capacity_parts` upstream blocking, shared `Operator_Station` token pools, multi-part furnace/oven/NDT batch accumulation (`HeatTreat_Oven`, `SandCast_Furnace`, `CT_Scanner`), continuous spatial and 480V kVA utility physics (`SPATIAL_001` through `SPATIAL_005`), 4-thread parallel full-year crisis stress testing, OpenUSD (`.usda`) heatmap export, and a 120 FPS native C++20 SDL2 viewport (`build/forge_view`) with clickable station inspection and live `<2s` crisis re-optimization.

## 3. Real Defects Caught in Published U.S. Government Drawings

All 52 public Distribution-A files used in evaluation are SHA-256 locked in `data/locked/corpus_manifest.sha256.json`.

Running `PrintGuard` out of the box on the published U.S. Army DEVCOM Picatinny mechanical drawings caught **7 real drawing defects across 5 parts** with **0 false STEP geometric drifts**:

1. **`19200_13122516_v3-3.pdf` (Small Button Cover, 10.5 ms):** Note 6 specifies an all-over surface profile frame `.005 | A | B | C`, referencing **Datum C**, when the drawing only defines Datums A and B (`Y145_004`). The skill tree also flags a tight 0.127 mm profile on Polyamide 12 Powder Bed Fusion without a post-machining datum note (`SKILL_AM_001`).

![DEVCOM 13122516 Undefined Datum C Defect](assets/devcom_13122516_datum_c_defect.png)

2. **`19200_13122514_v3-3.pdf` and `19200_13122517_v3-3.pdf` (V Mount Base and Connector Cover):** Note 3 permits `6061-T6 PER ASTM B209 OR POLYMER POWDER BED FUSION`, while Note 4 unconditionally mandates `HARD ANODIZE PER MIL-A-8625F`. `PrintGuard` flags both the superseded specification (`SPEC_001`: `MIL-A-8625F` superseded by `MIL-PRF-8625`) and the unconditioned Aluminum Hard Anodize versus Polymer PBF contradiction (`SPEC_004`).

![DEVCOM 13122514 Spec Contradiction](assets/devcom_13122514_spec_contradiction.png)

3. **`19200_13122515_v3-3.pdf` and `19200_13122518_v3-3.pdf`:** Both cite superseded `MIL-A-8625F` (`SPEC_001`).
4. **All 17 Official NIST STEP AP242 Models (`nist_ctc_01..05`, `nist_ftc_06..11`, `nist_stc_06..10`):** `17 / 17` loaded cleanly in C++20 OpenCascade, extracting **354 semantic GD&T frames** and **80 NURBS faces** natively.
5. **Real MBx-IF AP214 Assembly (`as1-oc-214.stp`):** Native C++20 NAUO graph expansion recovered root `as1` with `13` assembly edges, `18` exact leaf solid instances (`bolt: 6`, `l-bracket: 2`, `nut: 8`, `plate: 1`, `rod: 1`), `70` NURBS faces, and `0` physical solid interferences under exact OpenCascade Boolean intersection.

## 4. PrintGuard Bench v3 Results

Full machine-readable output is stored in `data/locked/printguard_bench_v3.json`. All 11 acceptance checks passed (`11 / 11 PASS`).

### 4.1 Deterministic C++20 Core (Suite 1), Raster Abstention (Suite 2), and B2 Backend Parity (Suite 3C)

| Suite | Scope | Verified Result | Mean Latency |
| :--- | :--- | :--- | :--- |
| Suite 1: Deterministic C++20 Core | 136 cases (37 clean controls + 99 traps across Y14.5, Z3 SMT, OCCT `STEP_001`–`008`, XDE face-bound AP242 `PMI_001`–`004`, `ASM_001`–`003` on real `as1-oc-214.stp`, `WELD_001`–`003`, `BOM_001`–`002`, ASSIST DB + Navy/SUBSAFE specs, B4 Custom Overlay & `SHOP_001`–`004`) | **100.00% Precision, 100.00% Recall** (`TP=99, FP=0, TN=37, FN=0`) | `87.11 ms` |
| Suite 2A: Degraded Crop Abstention | 40 rendered callouts (20 legible/skewed, 20 coffee-stained/blurred) | **0.00% silent hallucinations**, **100.0% occluded abstain recall**, 18/20 legible exact | `43.2 ms` / crop |
| Suite 2B: Full-Page D-Size DEVCOM Rasters | 10 real Army D-size pages (5 skewed clean, 5 skewed coffee-stained) | **0.008 deg max deskew error**, **0/5 clean false-abstain**, **5/5 stain abstain recall** | `3,713 ms` / page |
| Suite 3C: B2 Airgap & Backend Parity | Local `127.0.0.1` OpenAI-compat vision server + cloud-API rejection suite | **4/4 cloud APIs blocked**, LAN gated by flag, **1/1 hallucination quarantined**, **0 HTTP calls on ink blot** | `<5 ms` local HTTP |

### 4.2 B1 Zero-Leakage 400-DPI ROI Detector + Offline `Qwen3-VL-8B` on Real Stroked NIST Drawings (Suites 3A and 3B)

Combining coarse 2x2 page context with multi-page 400-DPI deskewed ROI crops lifted aggregate datum recall across all 5 official stroked `nist_ctc-01..05.pdf` drawings from **74.2% (23/31) in v2 to 100.0% (31/31) in v3**, doubled raw extracted slots (`60` to `117`), and more than doubled verified surviving GD&T frames (`11` to `25`), while driving `nist_ctc-02.pdf` from `3/10` datums and `0` surviving GD&T frames to **`10/10` datums, `33` raw GD&T frames, and `6` verified surviving GD&T frames**. On 6 completely held-out multi-page `nist_ftc_06..11.pdf` drawings, the pipeline extracted all `6/6` drawings (`241` raw slots, `46` verified surviving GD&T frames, `74.5%` datum recall) with **0.0% post-PrintGuard silent errors on slots contradicted by paired 3D STEP geometry, AP242 semantic PMI, or ASME Y14.5 grammar**.

| Drawing (Suite 3A: NIST CTC 01-05) | Pages / ROIs | AP242 Datums Matched | Raw VLM GD&T / Dims | Verified Surviving GD&T / Dims | Quarantined Hallucinations | VLM Latency | C++20 Verify |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `nist_ctc-01.pdf` | 1 / 5 | **3 / 3** | 5 / 7 | 2 / 4 | 6 / 12 | 20.43 s | 55.4 ms |
| `nist_ctc-02.pdf` | 3 / 15 | **10 / 10** (v2: 3/10) | 33 / 8 (v2: 2/1) | **6 / 3** (v2: 0/0) | 32 / 41 | 67.94 s | 699.4 ms |
| `nist_ctc-03.pdf` | 1 / 7 | **6 / 6** | 19 / 8 | 11 / 8 | 8 / 27 | 43.69 s | 51.1 ms |
| `nist_ctc-04.pdf` | 1 / 8 | **8 / 8** | 10 / 7 | 4 / 6 | 7 / 17 | 24.61 s | 479.1 ms |
| `nist_ctc-05.pdf` | 2 / 7 | **4 / 4** | 14 / 6 | 2 / 6 | 12 / 20 | 37.13 s | 145.9 ms |
| **CTC Aggregate (5 Drawings)** | **8 / 42** | **100.0% (31/31)** | **117 slots** (81 GD&T, 36 Dims) | **25 GD&T, 27 Dims** | **65 / 117 (55.6%) -> 0.0% post** | **38.76 s mean** | **286.2 ms mean** |

| Held-Out Drawing (Suite 3B: NIST FTC 06-11) | Pages / ROIs | AP242 Datums Matched | Raw VLM GD&T / Dims | Verified Surviving GD&T / Dims | Quarantined Hallucinations | VLM Latency | C++20 Verify |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `nist_ftc_06_asme1_rd.pdf` | 3 / 14 | **10 / 10** | 32 / 25 | 14 / 14 | 29 / 57 | 99.42 s | 216.7 ms |
| `nist_ftc_07_asme1_rd.pdf` | 4 / 15 | **5 / 5** | 22 / 18 | 11 / 10 | 19 / 40 | 72.15 s | 457.3 ms |
| `nist_ftc_08_asme1_rc.pdf` | 4 / 19 | 5 / 11 | 22 / 11 | 5 / 5 | 23 / 33 | 62.71 s | 277.7 ms |
| `nist_ftc_09_asme1_rd.pdf` | 4 / 16 | 6 / 8 | 24 / 28 | 6 / 11 | 35 / 52 | 82.89 s | 156.9 ms |
| `nist_ftc_10_asme1_rb.pdf` | 5 / 19 | 7 / 11 | 27 / 23 | 8 / 15 | 27 / 50 | 98.96 s | 589.2 ms |
| `nist_ftc_11_asme1_rb.pdf` | 2 / 7 | **2 / 2** | 3 / 6 | 2 / 3 | 4 / 9 | 26.33 s | 96.9 ms |
| **FTC Held-Out Aggregate (6 Drawings)** | **22 / 90** | **74.5% (35/47)** | **241 slots** (130 GD&T, 111 Dims) | **46 GD&T, 58 Dims** | **137 / 241 (56.9%) -> 0.0% post** | **73.75 s mean** | **299.1 ms mean** |

Additional Suite 3A checks:
- **Real Army DEVCOM `19200_13122513_v3-3.pdf` Assembly BOM:** Offline `Qwen3-VL-8B` extracted **5 / 5 exact Parts List rows** (`13122514` through `13122518`).
- **Coffee-Stained Stroked `nist_ctc-01.pdf`:** Pre-VLM morphological blot detection abstained cleanly on `top_left` and suppressed overlapping ROIs before invoking the VLM.

![NIST CTC-02 v3 B1 ROI Recall Lift](assets/nist_ctc02_v3_roi_recall.png)

### 4.3 Local Airgapped Structured Metadata Extraction (Suite 4, 80 Leaves across 8 Prints)

All four local 8-bit MLX engines received identical cleaned excerpts, identical 10-field prompts, and identical ASSIST-category-partitioned candidate schemas:

| Engine (Local M5 Max MLX) | Valid JSON | Leaf Accuracy | Mean Latency | Token Split (`forced / stage_a / ptr / diffused`) |
| :--- | :---: | :---: | :---: | :---: |
| `TC-DFM-4B-MLX-8bit` (zero-shot) | 100.0% | **90.00%** (72/80) | **599.47 ms** (3.38x faster than AR) | `520 / 461 / 0 / 0` |
| `TC-DFM-14B-RLVR-MLX-8bit` (zero-shot) | 100.0% | **98.75%** (79/80) | 2,242.75 ms | `520 / 457 / 0 / 0` |
| `Qwen3-4B-8bit-AR-MLX` (matched AR) | 100.0% | **100.00%** (80/80) | 2,028.98 ms | N/A (AR) |
| `PrintGuard-Hybrid` (`4B -> Gate -> AR`) | 100.0% | **100.00%** (80/80) | 2,193.26 ms (6/8 zero-shot escalations) | `520 / 461 / 0 / 0` |

## 5. ForgeECS and Factory-DFM Benchmark Results (Gate 2A and 2B, v3.1 Global Min-Heap DES)

Full output is stored in `data/locked/gate2_results.json` (`11 / 11 PASS`).

- **C++20 Global Event-Driven SoA Speed and Queueing Accuracy (Gate 2A):** Running the full chronological min-heap event queue with sequence-dependent SKU changeovers, finite WIP buffer blocking, shared operator token pools, and furnace/oven/NDT batching, a 50-station, 1-year, 10,228-job stochastic plant runs in **4.23 ms** on CPU (`7.45B x` real-time). Four parallel full-year crisis scenarios run in **5.04 ms** total. Against analytical Erlang-C queueing theory, M/M/1 utilization drift is `0.22%`, M/M/4 utilization drift is `0.05%`, and Little's Law (`L = lambda * W`) error is `1.93e-16`.
- **End-to-End Multi-Part Defense BOM Compilation (Gate 2B, 3 BOMs):** `Factory-DFM-NeuroSymbolic` reaches **1,233.12** composite score, **93.7%** worst-case crisis OTD, and **$251.70** expected unit cost in **1,189.5 ms** (vs. Static HiGHS MILP `476.79` / `37.9%` crisis OTD / `$289.02` in `4.2 ms`, Cold C++20 SA `1,223.27` / `93.0%` / `$254.81` in `567.8 ms`, and matched `Qwen3-4B-AR` `408.23` / `70.4%` in `3,608.6 ms`).

![ForgeECS End-to-End Live Sandbox Demo](assets/forge_end_to_end_demo.gif)

## 6. Known Limitations and Open Engineering Work

1. **2D-Only Legacy Scans Without Paired 3D STEP/AP242 Models:** The `0.0%` post-verifier silent error metric applies strictly to slots contradicted by paired 3D STEP geometry, XDE face-bound AP242 semantic PMI, or ASME Y14.5 grammar. On legacy 1980s or 1990s 2D-only prints with no paired 3D CAD model, a syntactically valid numeric VLM misread (for example, `0.005"` misread as `0.050"`) satisfies ASME Y14.5 syntax and passes 2D checks; `PrintGuard` therefore tags all surviving 2D-only numeric slots as `Inferred` (unverified 2D-only) rather than `Verified` so human inspection remains in the loop.
2. **Zero-shot 8B VLM glyph precision on unequal bilateral / composite FCFs:** Even on upright 400-DPI single-cluster crops, a general 8B VLM (`Qwen3-VL-8B-4bit`) still emits `55.6%` to `56.9%` contradicted raw slots on complex ASME Y14.5 frames (such as unequal bilateral `(U)` modifiers, MMC/LMC datum modifiers, and multi-tier composite frames). `PrintGuard` C++20 catches and quarantines 100% of those contradictions when paired with 3D STEP/AP242 PMI, and fine-tuning a small VLM specifically on synthetic 400-DPI ASME Y14.5 FCF crops would directly raise surviving GD&T yield.
3. **Dense 4-to-5 page FTC drawings (`FTC-08` through `FTC-10`):** To bound benchmark latency, 2x2 tile context runs on 1-to-3 page drawings while 4-to-5 page sheets use overview + 400-DPI ROIs, leaving `FTC-08` (`5/11` datums) and `FTC-10` (`7/11` datums) below the `100%` datum recall reached on `CTC-01..05` and `FTC-06/07/11`.
4. **Pure C++20 SA vs. Neural Factory Sizing:** In Gate 2B, `Cold-Start C++20 SA` reaches `1,223.27` in `567.8 ms`, within 1% of `Factory-DFM-NeuroSymbolic` (`1,233.12` in `1,189.5 ms`). Integer fleet sizing belongs in deterministic optimization while neural models add value primarily at the unstructured spec/constraint-to-architecture interface.
5. **ASSIST Database Curated Depth vs. Prime/Navy Overlays:** `assist_specs.db` holds 1,976 real DoD/SAE/ASTM/AWS records (`542` superseded, `382` canceled), of which **186** carry curated alloy-compatibility, process-routing, and NADCAP rules (including public NAVSEA/SUBSAFE/NDT specs) while the remaining 1,790 index entries carry status and supersession metadata only (`allowed_materials = "all"`). Shop-specific and prime-contractor specifications (such as proprietary STP/EPS or SUBSAFE Level I work packages) should be layered through `--custom-specs` overlays (`custom_overlay.cpp`).
