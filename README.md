# forge-stack

Airgapped neuro-symbolic defense Technical Data Package (TDP) compiler (**PrintGuard**) and C++20 Structure-of-Arrays (SoA) factory sandbox (**ForgeECS** + **forge-view**), unified over a single C++20 **Typed Factory IR (`F-IR`)**.

Built for ITAR / CMMC / airgapped aerospace and defense manufacturing: zero cloud APIs, zero outbound telemetry, deterministic C++20 verification with Z3 SMT proofs and native OpenCascade B-Rep + STEP AP242 semantic PMI metrology, an offline 1,969-specification DLA ASSIST SQLite graph, and strictly offline Apple Silicon MLX inference (`HF_HUB_OFFLINE=1`).

![End-to-End Demo: Real U.S. Army DEVCOM TDPs to Verified Live Factory](docs/assets/forge_end_to_end_demo.gif)

---

## Real Defects Automatically Caught on Published U.S. Army Drawings

Running `PrintGuard` out of the box on public Distribution-A **U.S. Army DEVCOM Picatinny Arsenal** drawings (`sUPI v3.3`, `19200_13122514` through `13122518`) catches **7 real published defects across 5 drawings** with **0 false STEP geometric drifts**:

![DEVCOM 13122516 Undefined Datum C](docs/assets/devcom_13122516_datum_c_defect.png)

![DEVCOM 13122514 Polymer PBF and Aluminum Anodize Contradiction](docs/assets/devcom_13122514_spec_contradiction.png)

On official **NIST MBE PMI stroked-font drawings** (`nist_ctc-01.pdf` through `nist_ctc-05.pdf`), where standard vector PDF extractors return `0` dimensions and `0` GD&T frames, offline local `Qwen3-VL-8B-Instruct-4bit` extracts 60 slots across all 5 drawings with a **43.3% raw silent hallucination rate** (26 / 60 slots contradicting authoritative 3D STEP geometry or AP242 semantic PMI). Passing those raw VLM predictions through `PrintGuard` C++20 catches and quarantines all **26 / 26** contradicted slots in ~270 ms mean with zero ground truth, driving post-verifier silent errors to **0.0%**:

![NIST CTC-01 Local Offline VLM vs PrintGuard C++20 AP242 Verifier](docs/assets/nist_ctc01_vlm_vs_printguard.png)

---

## Architecture

```text
2D Engineering Drawing (Vector PDF / Stroked CAD PDF / Degraded Scan) + 3D STEP (AP203/AP214/AP242)
  │
  ├─► Python Airgapped Perception & Local ML (printguard/python/)
  │     ├── pdf_ingest.py         : PyMuPDF spatial extraction + calibrated crop abstention
  │     ├── raster_pipeline.py    : OpenCV Hough deskew + zone tiling + morphological blot abstention
  │     ├── vlm_gdt_extractor.py  : Strictly offline MLX Qwen3-VL-8B tiled GD&T / weld / BOM extractor
  │     └── tc_dfm_extractor.py   : Local MLX structured extraction (TC-DFM-4B/14B, Qwen3-4B-AR, Hybrid)
  │
  ▼  Typed Factory IR (F-IR: fir/include/fir/types.hpp, fir_part_spec.schema.json)
  │
  ├─► Path 1: PrintGuard C++20 Deterministic Core (printguard/cpp/, build/printguard_cli)
  │     ├── y145_validator.*      : ASME Y14.5-1994/2009/2018 (Y145_001-009) + Z3 4.16 SMT (Y145_010-011)
  │     ├── step_checker.*        : Native OpenCascade B-Rep (STEP_001-006) + ISO-10303-21 AP242 PMI (PMI_001-003)
  │     ├── weld_bom_validator.*  : AWS A2.4 weldability/spec checks (WELD_001-003) & Parts List (BOM_001-002)
  │     ├── assist_graph.*        : Offline 1,969-spec SQLite DLA ASSIST/AMS/ASTM/AWS verifier + ProcessDAG compiler
  │     └── skill_tree.*          : Inherited family-level verification tree (Root -> Machining / Additive / Casting)
  │
  ▼  Verified F-IR PartSpec + ProcessDAG
  │
  └─► Path 2: ForgeECS C++20 Factory Sandbox + Factory-DFM (forge_ecs/)
        ├── cpp/brick_catalog.*   : 24 parametric OEM aerospace/defense bricks + NPI Fast-Line + Rework Off-Ramp
        ├── cpp/spatial_checker.* : OBB clearances, 480V kVA power margin, slab load, NPI isolation
        ├── cpp/soa_des_engine.*  : C++20 SoA DES (1.92 ms/yr 50-station) + 4-thread parallel crisis portfolio
        ├── usd_export/*          : OpenUSD (.usda) 3D factory + bottleneck heatmap exporter
        ├── agent/*               : Neuro-Symbolic Factory-DFM + SciPy HiGHS MILP + Cold SA + Qwen3-4B-AR
        └── viewer/forge_view.cpp : 120 FPS C++20 SDL2 interactive sandbox + clickable station inspector
```

---

## Reconciled Benchmark Summary (Apple Silicon M5 Max, 0 Cloud Calls)

Full details and methodology are documented in [docs/TECHNICAL_REPORT.md](docs/TECHNICAL_REPORT.md), with raw JSON outputs in [data/locked/printguard_bench_v2.json](data/locked/printguard_bench_v2.json) and [data/locked/gate2_results.json](data/locked/gate2_results.json).

### PrintGuard Bench v2 (`10 / 10 PASS`)

| Suite | Scope | Verified Result | Latency |
| :--- | :--- | :--- | :--- |
| Deterministic C++20 Core | 124 cases (Y14.5, Z3 SMT, OCCT `STEP_001`–`006`, AP242 `PMI_001`–`003`, `WELD_001`–`003`, `BOM_001`–`002`, 1,969-spec ASSIST) | **100.00% Precision, 100.00% Recall** (`TP=90, FP=0, TN=34, FN=0`) | `27.77 ms` mean |
| Degraded Crop & D-Size Raster | 40 rendered crops + 10 full real DEVCOM D-size pages | **0.00% crop silent errors**, **0.008 deg max deskew error**, **5/5 stain abstain recall** | `44.5 ms` / crop |
| Offline `Qwen3-VL-8B` vs. `+ PrintGuard` | 5 real stroked NIST CTC drawings + DEVCOM `13122513` BOM + stained scan | **5/5 NIST extracted**, **43.3% raw silent errors (26/60) -> 0.0% post-verifier**, **5/5 DEVCOM BOM rows**, stained tile abstained | `14.7 s` VLM / `270 ms` C++ |
| Local Structured Metadata (80 leaves) | `TC-DFM-4B` / `14B-RLVR` / `Qwen3-4B-AR` / `PrintGuard-Hybrid` | `4B`: 90.0% (`599 ms`, 3.38x faster than AR); `14B`: 98.75%; `AR` & `Hybrid`: **100.0%** | `599–2,243 ms` |
| Public Corpus Audit (52 SHA-256 files) | 5 DEVCOM mechanical pairs + 17 official NIST AP242 STEP models | **7 real Army defects caught** (0 false STEP drifts); **17/17 NIST AP242 loaded** (**354 semantic GD&T frames parsed**) | `10–204 ms` |

### ForgeECS & Factory-DFM Gate 2 (`11 / 11 PASS`)

- **Gate 2A Speed & Queueing Proof:** 50-station 1-year stochastic plant (`10,228` jobs) runs in **1.92 ms** (`16.42B x` real-time); 4 parallel crisis scenarios run in **2.58 ms**; M/M/4 Erlang-C utilization error is `0.05%` and Little's Law error is `1.93e-16`.
- **Gate 2B Multi-Part Defense BOMs (3 BOMs incl. Real DEVCOM 5-Part TDPs):** `Factory-DFM-NeuroSymbolic` achieves **1,242.83** composite score, **93.2%** worst-case crisis OTD, **$253.13** expected unit cost in **1,006.5 ms** (vs. Static HiGHS MILP `560.92` / `40.7%` crisis OTD, Cold C++20 SA `1,230.97` / `91.0%`, and matched `Qwen3-4B-AR` `602.38` / `3,539.5 ms`).

---

## Quick Start: Build, Test, and Reproduce

### 1. Install Dependencies (macOS / Homebrew + uv)

```bash
brew install cmake opencascade z3 sqlite nlohmann-json tesseract sdl2 ffmpeg
uv venv .venv --python 3.12
uv pip install --python .venv/bin/python mlx-vlm mlx mlx-lm pymupdf opencv-python-headless pillow scipy numpy pytest
```

### 2. Build All C++20 Targets (0 Warnings) and Run CTest

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

### 3. Run PrintGuard CLI & Benchmarks

```bash
# Inspect a STEP AP242 model (B-Rep geometry + ISO-10303-21 semantic PMI)
./build/printguard_cli --inspect-step data/raw/nist-mbe-pmi/nist_pmi_step/NIST-PMI-STEP-Files/nist_ctc_01_asme1_ap242-e1.stp

# Verify an F-IR PartSpec against 3D STEP + 1,969-spec offline DLA ASSIST DB
./build/printguard_cli --part-json part.json --step model.stp --assist-db data/locked/assist_specs.db

# Run full PrintGuard Bench v2 (airgapped local MLX)
.venv/bin/python printguard/bench/run_printguard_bench_v2.py

# Run ForgeECS Gate 2A & 2B benchmark
python3 forge_ecs/bench/run_gate2_bench.py
```

### 4. Launch the 120 FPS Interactive Factory Sandbox (`forge-view`)

```bash
# Keys: [1] 10-Offline  [2] 2x-Surge  [3] Defect Storm  [0] Baseline  [R] Live <2s Re-Opt  [U] Export USD  [Click] Inspect Brick
./build/forge_view --factory data/locked/devcom_compiled_factory.json
```

---

## License

Licensed under the **MIT + NO CLAUDE License (`MITNC-1.0`)** (`SPDX-License-Identifier: LicenseRef-MITNC-1.0`, Copyright 2026 Charles Scott Bradley). See [LICENSE](LICENSE) for full terms.

Third-party libraries and model weights (OpenCascade, Z3, SQLite, nlohmann/json, SDL2, PyMuPDF, OpenCV, Tesseract, MLX, Qwen3/Qwen3-VL) and public Distribution-A government test corpora (U.S. Army DEVCOM, NIST MBE PMI, MBx-IF) retain their respective upstream licenses and notices.
