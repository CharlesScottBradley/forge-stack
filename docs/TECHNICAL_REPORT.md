# PrintGuard and ForgeECS: Technical Report and Benchmark Results

*Author: Charles Scott Bradley. License: MIT + NO CLAUDE License (MITNC-1.0, SPDX `LicenseRef-MITNC-1.0`). Measured on local Apple Silicon M5 Max (`arm64-apple-darwin`), `clang++ 17 -O3 -Wall -Wextra` (0 warnings), OpenCascade 7.9, Z3 4.16, SQLite 3.53, SDL2, and local Apple Silicon MLX (`HF_HUB_OFFLINE=1`). Cloud API calls: 0.*

## 1. The Problem

Aerospace and defense manufacturing runs on legacy Technical Data Packages (TDPs): multi-page 2D PDFs, scanned paper prints, stroked-font CAD drawings, 3D STEP models, Parts Lists, and military specification notes. All of these files live inside ITAR and CMMC perimeters, where sending blueprints to consumer cloud APIs is prohibited.

Two failure modes make naive vision-language automation unsafe on defense prints:

1. **Silent hallucinations on engineering syntax.** A general-purpose vision model reads a geometric tolerance symbol wrong (`ProfileOfLine` instead of `ProfileOfSurface`, `Perpendicularity` instead of `Position`), invents a datum letter, or misreads a hole diameter by 0.020 inches. If that error passes silently into CAM or quoting, a shop machines scrap out of a $50,000 forging or fails an AS9102 / NAVSEA audit.
2. **No ground truth at inference time.** On a newly received customer drawing, you do not have an answer key. Verification has to rely on invariants that already exist inside the package: ASME Y14.5 grammar and tolerance-stack math, the paired 3D STEP B-Rep geometry, 3D STEP AP242 semantic PMI, and the DoD/SAE/ASTM specification graph.

`forge-stack` splits this problem cleanly between perception and deterministic verification, then carries the verified output directly into a C++20 factory simulation engine over one shared Typed Factory IR (`F-IR`).

## 2. Architecture

Both halves of `forge-stack` compile to and read from the same C++20 header-only `F-IR` schema (`fir/include/fir/types.hpp`, `fir/include/fir/json_io.hpp`, `fir/schemas/fir_part_spec.schema.json`).

### Path 1: PrintGuard (Airgapped TDP Compiler and Zero-Ground-Truth Verifier)

- **Formal ASME Y14.5 and Z3 SMT Engine (`printguard/cpp/y145_validator.cpp`):** Enforces ASME Y14.5-1994, 2009, and 2018 rules (`Y145_001` through `Y145_009`: illegal datums on form controls, missing datums on orientation/runout/location, illegal MMC/LMC modifiers on non-features-of-size, undefined/duplicate/prohibited `I/O/Q` datums, illegal diameter zone symbols, composite refinement order, removed 2018 concentricity/symmetry, abstention propagation) plus two Z3 4.16 SMT solvers: Rule #1 envelope containment (`Y145_010`) and 1D tolerance-chain nominal and worst-case consistency with exact counterexample witnesses (`Y145_011`).
- **Native OpenCascade B-Rep and STEP AP242 Semantic PMI Verifier (`printguard/cpp/step_checker.cpp`):** Parses paired STEP files directly in C++20 without Python CAD wrappers. Checks overall bounding envelope (`STEP_001`), cylindrical diameters (`STEP_002`), hole pattern quantities (`STEP_003`), parallel planar face spacings and hole-to-hole axis spacings (`STEP_004`), fillet radii (`STEP_005`), and bore/pocket depths (`STEP_006`). For STEP AP242 Edition 1, 2, and 3 files, a single-pass ISO-10303-21 entity graph parser resolves `DATUM`, `DATUM_REFERENCE_COMPARTMENT`, `DATUM_SYSTEM`, unit-converted `LENGTH_MEASURE`, and compound `GEOMETRIC_TOLERANCE` records to run 3-way cross-checks (`PMI_001` through `PMI_003`) across 2D PDF, 3D B-Rep geometry, and 3D semantic PMI.
- **AWS A2.4 Weld and BOM Cross-Checker (`printguard/cpp/weld_bom_validator.cpp`):** Catches hot-crack-prone fusion welds on 7075-T6 and 2024-T3, metallic arc welds on polymers, base-to-filler metallurgy mismatches (`WELD_001`), missing aerospace welding standards such as AWS D17.1 or NAVSEA S9074 (`WELD_002`), degenerate weld sizes (`WELD_003`), duplicate or invalid BOM find numbers (`BOM_001`), and BOM-versus-title-block material contradictions (`BOM_002`).
- **Offline DLA ASSIST / SAE AMS / ASTM / AWS SQLite Graph (`data/locked/assist_specs.db`):** Contains **1,969 real defense and aerospace specifications** (177 hand-curated core aerospace/defense specs with fine-grained alloy/NADCAP/process metadata merged with 1,792 harvested public DoD/NASA MIL-STD, MIL-PRF, MIL-DTL, MIL-HDBK, and FED-STD records, including 540 superseded and 382 canceled chains). Mean indexed lookup time is 0.0046 ms (4.6 microseconds). Compiles verified specs directly into an `F-IR` `ProcessDAG`.
- **Airgapped Local Perception (`printguard/python/`):** Combines PyMuPDF vector extraction, OpenCV Hough deskew and morphological `23x23` ellipse ink-blot abstention, local offline MLX `Qwen3-VL-8B-Instruct-4bit` tiled vision extraction for stroked-font and scanned PDFs, and local MLX structured extraction (`TC-DFM-4B`, `TC-DFM-14B-RLVR`, `Qwen3-4B-AR`, and a deterministic self-consistency hybrid router).

### Path 2: ForgeECS and forge-view (C++20 SoA Factory Sandbox)

`ForgeECS` ingests verified `F-IR` `ProcessDAG` outputs from `PrintGuard` directly into a Structure-of-Arrays (SoA) discrete-event simulator (`forge_ecs/cpp/`):

- **24 Parametric OEM Bricks:** Haas, DMG MORI, Makino, Mazak, FANUC, ZEISS, Nikon CT, Lincoln Weld, EOS LPBF, Meltio DED, Inductotherm Sand-Cast, Seco/Warwick Vacuum Heat-Treat, Eaton 480V power drops, Kardex AS/RS buffers, dedicated **Rework Freeway Off-Ramp** cells, and physically isolated **NPI Fast-Line** cells.
- **Continuous Spatial and Utility Physics:** Verifies OBB clearance collisions (`SPATIAL_002`), shell containment (`SPATIAL_001`), 480V kVA power margin (`SPATIAL_003`), slab load limits (`SPATIAL_004`), and NPI physical corridor isolation (`SPATIAL_005`).
- **Multi-Scenario Crisis Stress Testing and OpenUSD Export:** Evaluates 4 full-year stochastic regimes (`Baseline`, `2x Demand Surge`, `10 Machines Offline`, `Vendor Lot Defect Storm`) in parallel across C++20 threads, exports `#usda 1.0` 3D scenes with bottleneck heatmaps (`forge_ecs/usd_export/`), and animates live in a 120 FPS native C++20 SDL2 sandbox (`build/forge_view`) with clickable station inspection and live `<2s` re-optimization.

## 3. Real Defects Caught in Published U.S. Government Drawings

All 52 public Distribution-A files used in evaluation (12 U.S. Army DEVCOM Picatinny Arsenal sUPI v3.3 mechanical PDFs and STEP models, 8 DEVCOM electrical drawings, 12 official NIST MBE PMI 2D drawings, 17 official NIST STEP AP242 Edition 1/2/3 PMI models, 2 NIST PMI CSV tables, and 1 MBx-IF AP214 assembly) are SHA-256 locked in `data/locked/corpus_manifest.sha256.json`.

Running `PrintGuard` out of the box on the published U.S. Army DEVCOM Picatinny mechanical drawings caught **7 real drawing defects across 5 parts** with **0 false STEP geometric drifts**:

1. **`19200_13122516_v3-3.pdf` (Small Button Cover, verified in 10.3 ms):** Note 6 specifies an all-over surface profile frame `.005 | A | B | C`, referencing **Datum C**, when the drawing only defines Datums A and B (`Y145_004`). The skill tree also flags a tight 0.127 mm profile called out on Polyamide 12 Powder Bed Fusion without a post-machining datum note (`SKILL_AM_001`).

![DEVCOM 13122516 Undefined Datum C Defect](assets/devcom_13122516_datum_c_defect.png)

2. **`19200_13122514_v3-3.pdf` and `19200_13122517_v3-3.pdf` (V Mount Base and Connector Cover):** Note 3 permits `6061-T6 PER ASTM B209 OR POLYMER POWDER BED FUSION`, while Note 4 unconditionally mandates `HARD ANODIZE PER MIL-A-8625F`. `PrintGuard` flags both the superseded specification (`SPEC_001`: `MIL-A-8625F` superseded by `MIL-PRF-8625`) and the unconditioned Aluminum Hard Anodize versus Polymer PBF contradiction (`SPEC_004`).

![DEVCOM 13122514 Spec Contradiction](assets/devcom_13122514_spec_contradiction.png)

3. **`19200_13122515_v3-3.pdf` and `19200_13122518_v3-3.pdf`:** Both cite superseded `MIL-A-8625F` (`SPEC_001`).
4. **All 17 Official NIST STEP AP242 Models (`nist_ctc_01..05`, `nist_ftc_06..11`, `nist_stc_06..10`):** `17 / 17` loaded cleanly in C++20 OpenCascade, extracting **354 semantic GD&T Feature Control Frames** natively from ISO-10303-21 entity graphs.

## 4. PrintGuard Bench v2 Results

Full machine-readable output is stored in `data/locked/printguard_bench_v2.json`. All 10 acceptance checks passed (`10 / 10 PASS`).

### 4.1 Deterministic C++20 Verifier (Suite 1) and Degraded Raster Abstention (Suite 2)

| Suite | Scope | Verified Result | Mean Latency |
| :--- | :--- | :--- | :--- |
| Suite 1: Deterministic C++20 Core | 124 cases (34 clean controls + 90 traps across Y14.5, Z3 SMT, OCCT `STEP_001`–`006`, AP242 `PMI_001`–`003`, `WELD_001`–`003`, `BOM_001`–`002`, 1,969-spec ASSIST) | **100.00% Precision, 100.00% Recall** (`TP=90, FP=0, TN=34, FN=0`) | `27.77 ms` |
| Suite 2A: Degraded Crop Abstention | 40 rendered callouts (20 legible/skewed, 20 coffee-stained/blurred) | **0.00% silent hallucinations**, **100.0% occluded abstain recall**, 18/20 legible exact (2 cautious abstains, 0 wrong emissions) | `44.52 ms` / crop |
| Suite 2B: Full-Page D-Size DEVCOM Rasters | 10 real Army D-size pages (5 skewed clean, 5 skewed coffee-stained) | **0.008 deg max deskew error** (0.005 deg mean), **0/5 clean false-abstain**, **5/5 stain abstain recall** | `3,713.26 ms` / page |

### 4.2 Raw Local VLM vs. Local VLM + PrintGuard C++20 on Stroked-Font NIST Drawings (Suite 3)

Official `nist_ctc-01.pdf` through `nist_ctc-05.pdf` use stroked CAD vector paths rather than selectable PDF text; vector PDF extraction returns `0` dimensions and `0` GD&T frames on all 5 drawings. We ran **`mlx-community/Qwen3-VL-8B-Instruct-4bit`** strictly offline (`HF_HUB_OFFLINE=1`, loaded in `503 ms`) across 2x2 high-resolution tiles on all 5 drawings, then cross-verified every extracted slot against the paired official NIST STEP AP242 semantic PMI models and B-Rep geometry using `PrintGuard` C++20.

| Drawing | AP242 Datums Matched | Raw VLM GD&T / Dims Extracted | Silent Errors Caught by PrintGuard | Rules Triggered | VLM Latency | C++20 Verify |
| :--- | :---: | :---: | :---: | :--- | :---: | :---: |
| `nist_ctc-01.pdf` | 3 / 3 | 3 GD&T, 7 Dims | **2 / 10** (1 GD&T, 1 Dim) | `PMI_003`, `STEP_004` | 14.22 s | 48.6 ms |
| `nist_ctc-02.pdf` | 3 / 10 | 2 GD&T, 1 Dim | **3 / 3** (2 GD&T, 1 Dim) | `PMI_002`, `PMI_003`, `STEP_002` | 7.07 s | 592.1 ms |
| `nist_ctc-03.pdf` | 6 / 6 | 12 GD&T, 8 Dims | **6 / 20** (6 GD&T, 0 Dim) | `PMI_002`, `PMI_003` | 21.86 s | 57.5 ms |
| `nist_ctc-04.pdf` | 7 / 8 | 7 GD&T, 7 Dims | **7 / 14** (6 GD&T, 1 Dim) | `PMI_002`, `PMI_003`, `STEP_002` | 15.93 s | 501.0 ms |
| `nist_ctc-05.pdf` | 4 / 4 | 10 GD&T, 3 Dims | **8 / 13** (8 GD&T, 0 Dim) | `PMI_002`, `PMI_003`, `Y145_001` | 14.50 s | 150.5 ms |
| **Aggregate (5 Stroked Drawings)** | **74.2% (23/31)** | **60 slots** (34 GD&T, 26 Dims) | **26 / 60 (43.3%) -> 0.0% post-verifier** | `Y145`, `STEP`, `PMI` | **14.71 s mean** | **269.9 ms mean** |

Additional Suite 3 checks:
- **Real Army DEVCOM `19200_13122513_v3-3.pdf` Assembly BOM:** Offline `Qwen3-VL-8B` extracted **5 / 5 exact Parts List rows** (`13122514` through `13122518`) with exact find numbers and quantities.
- **Coffee-Stained Stroked `nist_ctc-01.pdf`:** Pre-VLM morphological blot detection abstained cleanly on `top_left` before invoking the VLM, preventing hallucination through occlusion.

![NIST CTC-01 Local VLM vs PrintGuard C++20 AP242 Verifier](assets/nist_ctc01_vlm_vs_printguard.png)

### 4.3 Local Airgapped Structured Metadata Extraction (Suite 4, 80 Leaves across 8 Prints)

All four local 8-bit MLX engines received identical cleaned excerpts, identical 10-field prompts, and identical ASSIST-category-partitioned candidate schemas:

| Engine (Local M5 Max MLX) | Valid JSON | Leaf Accuracy | Mean Latency | Token Split (`forced / stage_a / ptr / diffused`) |
| :--- | :---: | :---: | :---: | :---: |
| `TC-DFM-4B-MLX-8bit` (zero-shot) | 100.0% | **90.00%** (72/80) | **599.47 ms** (3.38x faster than AR) | `520 / 461 / 0 / 0` |
| `TC-DFM-14B-RLVR-MLX-8bit` (zero-shot) | 100.0% | **98.75%** (79/80) | 2,242.75 ms | `520 / 457 / 0 / 0` |
| `Qwen3-4B-8bit-AR-MLX` (matched AR) | 100.0% | **100.00%** (80/80) | 2,028.98 ms | N/A (AR) |
| `PrintGuard-Hybrid` (`4B -> Gate -> AR`) | 100.0% | **100.00%** (80/80) | 2,193.26 ms (6/8 zero-shot escalations) | `520 / 461 / 0 / 0` |

## 5. ForgeECS and Factory-DFM Benchmark Results (Gate 2A and 2B)

Full output is stored in `data/locked/gate2_results.json` (`11 / 11 PASS`).

- **C++20 SoA Speed and Queueing Accuracy (Gate 2A):** A 50-station, 1-year, 10,228-job stochastic plant runs in **1.92 ms** on CPU (`16.42B x` real-time). Four parallel full-year crisis scenarios run in **2.58 ms** total. Against analytical Erlang-C queueing theory, M/M/1 utilization drift is `0.22%`, M/M/4 utilization drift is `0.05%`, and Little's Law (`L = lambda * W`) error is `1.93e-16`.
- **End-to-End Multi-Part Defense BOM Compilation (Gate 2B, 3 BOMs: Real DEVCOM 5-Part TDPs + Unseen Drone Propulsion + Unseen Naval Cast Manifold):**

| Compiler / Baseline | Mean Composite Score | Worst-Case Crisis OTD | Expected Unit Cost | Mean Compile Latency | Valid & Within CapEx |
| :--- | :---: | :---: | :---: | :---: | :---: |
| Static MILP (SciPy HiGHS) | 560.92 | 40.7% | $289.03 | 1.2 ms | Yes |
| Cold-Start C++20 SA (80 iters / 320 yr-sims) | 1,230.97 | 91.0% | $253.44 | 217.8 ms | Yes |
| `Qwen3-4B-8bit-AR-MLX` (zero-shot) | 602.38 | 86.4% | $579.82 | 3,539.5 ms | Valid JSON (1/3 over CapEx) |
| `Factory-DFM-4B` (zero-shot, 0 diffused) | 477.14 | 73.4% | $582.93 | 1,099.8 ms | Yes |
| `Factory-DFM-4B + Verifier-Refined` | 949.32 | 97.0% | $429.21 | 1,195.8 ms | Yes (100%) |
| `Factory-DFM-14B-RLVR + Verifier-Refined` | 936.36 | **100.0%** | $459.92 | 4,196.0 ms | Yes (100%) |
| **`Factory-DFM-NeuroSymbolic`** | **1,242.83** | **93.2%** | **$253.13** | **1,006.5 ms** | **Yes (100%)** |

![ForgeECS End-to-End Live Sandbox Demo](assets/forge_end_to_end_demo.gif)

## 6. Known Limitations and Open Engineering Work

1. **Zero-shot VLM recall on dense multi-datum drawings:** Offline `Qwen3-VL-8B-Instruct-4bit` extracted non-zero GD&T across all 5 stroked NIST drawings, and `PrintGuard` caught 100% of its contradicted emissions (`26 / 26`), yet raw VLM recall on dense sheets like `nist_ctc-02` (3/10 datums, 2/21 GD&T frames) shows that a general 8B VLM misses small callouts without dedicated symbol-region detection (e.g. a fine-tuned YOLO/RT-DETR Feature Control Frame detector feeding zoomed 400-DPI single-frame crops).
2. **Pure C++20 SA vs. Neural Factory Sizing:** In Gate 2B, `Cold-Start C++20 SA` reaches `1,230.97` in `217.8 ms`, within 1% of `Factory-DFM-NeuroSymbolic` (`1,242.83` in `1,006.5 ms`). Because the C++20 SoA simulator is already sub-2ms per plant-year, integer fleet sizing belongs in deterministic optimization while neural models add value primarily at the unstructured spec/constraint-to-architecture interface.
3. **ASSIST Database Coverage:** Scaling from 177 to 1,969 real DoD/SAE/ASTM/AWS specifications covers core manufacturing standards and 540 real supersession chains, whereas the complete DoD ASSIST catalog exceeds 100,000 documents across all Federal Supply Classes.
4. **B-Rep Feature Coverage:** OpenCascade metrology currently verifies envelopes, cylinders, patterns, planar spacings, fillets, and depths (`STEP_001`–`006`), plus AP242 semantic PMI (`PMI_001`–`003`). Freeform NURBS surface profile deviations and thread minor-diameter callouts remain future extensions.
