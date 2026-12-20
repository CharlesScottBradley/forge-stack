# forge-stack

Airgapped neuro-symbolic defense Technical Data Package (TDP) compiler (**PrintGuard v3.1**) and C++20 Structure-of-Arrays (SoA) factory sandbox (**ForgeECS** + **forge-view**), unified over a single C++20 **Typed Factory IR (`F-IR`)**.

Built for ITAR / CMMC / airgapped aerospace and defense manufacturing: zero cloud APIs, zero outbound telemetry, deterministic C++20 verification with Z3 SMT proofs and native OpenCascade B-Rep + XDE face-bound STEP AP242 semantic PMI + multi-part assembly + thread/NURBS metrology, an offline 1,976-specification DLA ASSIST SQLite graph (186 curated alloy/NADCAP/routing rules plus 1,790 status/supersession records) layered with zero-code `--custom-specs` prime/Navy overlays, and strictly airgapped local VLM perception (`mlx` on Apple Silicon or local `vllm`/`llamacpp`/`ollama` on Linux).

![End-to-End Demo: Real U.S. Army DEVCOM TDPs to Verified Live Factory](docs/assets/forge_end_to_end_demo.gif)

---

## Real Defects Caught on Published U.S. Army & NIST Drawings

Running `PrintGuard` out of the box on public Distribution-A **U.S. Army DEVCOM Picatinny Arsenal** drawings (`sUPI v3.3`, `19200_13122514` through `13122518`) catches **7 real published defects across 5 drawings** with **0 false STEP geometric drifts**:

![DEVCOM 13122516 Undefined Datum C](docs/assets/devcom_13122516_datum_c_defect.png)

![DEVCOM 13122514 Polymer PBF and Aluminum Anodize Contradiction](docs/assets/devcom_13122514_spec_contradiction.png)

On official **NIST MBE PMI stroked-font drawings** (`nist_ctc-01..05.pdf` and held-out `nist_ftc_06..11.pdf`), where vector PDF extractors return `0` dimensions and `0` GD&T frames, PrintGuard v3 combines a **zero-leakage GD&T ROI detector** (convex 4-gon parallelogram clustering + 100%-synthetic ML classifier + automatic isometric deskewing to upright 400-DPI crops) with offline local `Qwen3-VL-8B-Instruct-4bit` and native C++20 AP242 verification:

- **All 5 NIST CTC drawings (`nist_ctc-01..05.pdf`):** **100.0% AP242 datum recall (`31 / 31`, up from `74.2%` in v2)**, `117` raw extracted slots (`25` verified surviving GD&T frames, up from `11`), driving `nist_ctc-02.pdf` from `3/10` datums and `0` surviving GD&T frames to **`10/10` datums and `6` verified surviving GD&T frames**.
- **6 Held-Out Multi-Page NIST FTC drawings (`nist_ftc_06..11.pdf`):** `6 / 6` extracted (`241` raw slots, `46` verified surviving GD&T frames, `74.5%` datum recall).
- **Zero-Ground-Truth Quarantine (Paired STEP/AP242 Scope):** Across all 11 stroked NIST drawings (`358` raw VLM slots), raw `Qwen3-VL-8B` emitted `56.4%` (`202 / 358`) slots contradicted by paired 3D STEP geometry, AP242 semantic PMI, or ASME Y14.5 grammar; `PrintGuard` C++20 caught and quarantined **202 / 202** deterministically (**0.0%** post-verifier silent errors on slots contradicted by paired 3D STEP geometry, AP242 semantic PMI, or ASME Y14.5 grammar). On 2D-only scans without a paired 3D STEP/AP242 model, syntactically valid numeric VLM misreads (such as `0.005"` misread as `0.050"`) cannot be mathematically refuted by 2D grammar alone; `PrintGuard` tags those surviving 2D-only numeric slots as `Inferred` rather than `Verified` so downstream review is mandatory.

![NIST CTC-02 v3 Zero-Leakage GD&T ROI Detector and 400-DPI Recall Lift](docs/assets/nist_ctc02_v3_roi_recall.png)

---

## Architecture

```text
2D Engineering Drawing (Vector PDF / Stroked CAD PDF / Degraded Scan) + 3D STEP (AP203/AP214/AP242)
  |
  +-> Python Airgapped Perception & Local ML (printguard/python/)
  |     |-- pdf_ingest.py         : PyMuPDF spatial extraction + calibrated crop abstention
  |     |-- raster_pipeline.py    : OpenCV Hough deskew + zone tiling + morphological blot abstention
  |     |-- gdt_roi_detector.py   : Zero-leakage oriented FCF/datum ROI detector + 400-DPI deskewed crops
  |     |-- vlm_backends.py       : Pluggable airgapped VLM backends (mlx | vllm | llamacpp | ollama) + AirgapViolationError
  |     |-- vlm_gdt_extractor.py  : Multi-page 400-DPI ROI + 2x2 VLM extractor + C++20 quarantine gate
  |     +-- tc_dfm_extractor.py   : Local MLX structured extraction (TC-DFM-4B/14B, Qwen3-4B-AR, Hybrid)
  |
  v  Typed Factory IR (F-IR: fir/include/fir/types.hpp, fir_part_spec.schema.json)
  |
  +-> Path 1: PrintGuard v3.1 C++20 Deterministic Core (printguard/cpp/, build/printguard_cli)
  |     |-- y145_validator.*      : ASME Y14.5-1994/2009/2018 (Y145_001-009) + Z3 4.16 SMT (Y145_010-011)
  |     |-- step_checker.*        : Native OpenCascade B-Rep (STEP_001-006), ASME/ISO Threads (STEP_007),
  |     |                           NURBS Integrity (STEP_008), XDE Face-Bound AP242 PMI (PMI_001-004), Assembly NAUO & Clash (ASM_001-003)
  |     |-- weld_bom_validator.*  : AWS A2.4 weldability/spec checks (WELD_001-003) & Parts List (BOM_001-002)
  |     |-- assist_graph.*        : Offline 1,976-spec SQLite DLA ASSIST DB (186 curated alloy/NADCAP rules) + --custom-specs overlays
  |     |-- custom_overlay.*      : Primary prime/Navy custom spec & shop-floor rules (--custom-specs, --shop-rules, SHOP_001-004)
  |     +-- skill_tree.*          : Inherited family-level verification tree (Root -> Machining / Additive / Casting)
  |
  v  Verified F-IR PartSpec + ProcessDAG
  |
  +-> Path 2: ForgeECS C++20 Factory Sandbox + Factory-DFM (forge_ecs/)
        |-- cpp/brick_catalog.*   : 24 parametric OEM aerospace/defense bricks + batch furnaces + NPI Fast-Line + Rework Off-Ramp
        |-- cpp/spatial_checker.* : OBB clearances, 480V kVA power margin, slab load, NPI isolation
        |-- cpp/soa_des_engine.*  : Global min-heap event-driven C++20 SoA DES (4.23 ms/yr 50-station) + changeovers/WIP blocking/operators/batching
        |-- usd_export/*          : OpenUSD (.usda) 3D factory + bottleneck heatmap exporter
        |-- agent/*               : Neuro-Symbolic Factory-DFM + SciPy HiGHS MILP + Cold SA + Qwen3-4B-AR
        +-- viewer/forge_view.cpp : 120 FPS C++20 SDL2 interactive sandbox + clickable station inspector
```

---

## Reconciled Benchmark Summary (Apple Silicon M5 Max, 0 Cloud Calls)

Full details and per-drawing tables are in [docs/TECHNICAL_REPORT.md](docs/TECHNICAL_REPORT.md), with raw JSON outputs in [data/locked/printguard_bench_v3.json](data/locked/printguard_bench_v3.json) and [data/locked/gate2_results.json](data/locked/gate2_results.json).

### PrintGuard Bench v3 (`11 / 11 PASS`)

| Suite | Scope | Verified Result | Latency |
| :--- | :--- | :--- | :--- |
| Suite 1: Deterministic C++20 Core | 136 cases (Y14.5, Z3 SMT, `STEP_001`–`008`, XDE face-bound `PMI_001`–`004`, `ASM_001`–`003` on real `as1-oc-214.stp`, Weld/BOM, ASSIST DB + Navy/SUBSAFE specs, B4 Custom Overlay & `SHOP_001`–`004`) | **100.00% Precision, 100.00% Recall** (`TP=99, FP=0, TN=37, FN=0`) | `87.11 ms` mean |
| Suite 2: Crop & D-Size Raster | 40 rendered crops + 10 full real DEVCOM D-size pages | **0.00% crop silent errors**, **0.008 deg max deskew error**, **5/5 stain abstain recall** | `43.2 ms` / crop |
| Suite 3A (B1): 5 NIST CTC (`01-05`) | Zero-leakage 400-DPI ROI + 2x2 tiles + offline `Qwen3-VL-8B` + C++20 | **100.0% datum recall (`31/31`, up from `74.2%`)**, **117 raw slots / 25 verified GD&T**, `55.6%` raw contradicted -> **0.0% post-verifier (3D/Y14.5-grounded)**, **5/5 DEVCOM BOM** | `38.8 s` VLM / `286 ms` C++ |
| Suite 3B (B1): 6 Held-Out NIST FTC (`06-11`) | Multi-page stroked PDFs (22 pages, 90 ROIs) + paired AP242 STEP | **6/6 extracted**, **74.5% datum recall (`35/47`)**, **241 raw slots / 46 verified GD&T**, `56.9%` raw contradicted -> **0.0% post-verifier (3D/Y14.5-grounded)** | `73.7 s` VLM / `299 ms` C++ |
| Suite 3C (B2): Cross-Platform Airgap | Ephemeral local `127.0.0.1` OpenAI-compat vision server + cloud-API rejection | **4/4 cloud APIs blocked**, LAN gated by flag, **1/1 quarantined**, **0 HTTP calls on ink blot** | `<5 ms` local HTTP |
| Suite 4: Local Structured ML (80 leaves) | `TC-DFM-4B` / `14B-RLVR` / `Qwen3-4B-AR` / `PrintGuard-Hybrid` | `4B`: 90.0% (`599 ms`, 3.38x faster than AR); `14B`: 98.75%; `AR` & `Hybrid`: **100.0%** | `599–2,243 ms` |
| Suite 5: Public Corpus Audit (52 files) | 5 DEVCOM pairs + 17 NIST AP242 models + MBx-IF `as1-oc-214.stp` | **7 real Army defects** (0 false STEP drifts); **17/17 AP242** (**354 GD&T**, **80 NURBS**); `as1-oc-214` **18 leaf solids, 0 interferences** | `10–2,302 ms` |

### ForgeECS & Factory-DFM Gate 2 (`11 / 11 PASS`, Global Min-Heap DES + Shop-Floor Physics)

- **Gate 2A Speed & Queueing Proof:** Global chronological event-driven 50-station 1-year stochastic plant (`10,228` jobs, sequence-dependent SKU changeovers, finite WIP blocking, operator token pool, furnace/oven/NDT batching) runs in **4.23 ms** (`7.45B x` real-time); 4 parallel crisis scenarios run in **5.04 ms**; M/M/4 Erlang-C utilization error is `0.05%` and Little's Law error is `1.93e-16`.
- **Gate 2B Multi-Part Defense BOMs (3 BOMs incl. Real DEVCOM 5-Part TDPs):** `Factory-DFM-NeuroSymbolic` achieves **1,233.12** composite score, **93.7%** worst-case crisis OTD, **$251.70** expected unit cost in **1,189.5 ms** (vs. Static HiGHS MILP `476.79` / `37.9%` crisis OTD, Cold C++20 SA `1,223.27` / `93.0%` in `567.8 ms`, and matched `Qwen3-4B-AR` `408.23` / `70.4%` in `3,608.6 ms`).

---

## Quick Start: Build, Test, and Reproduce

### 1. Install Dependencies

**macOS (Apple Silicon / Homebrew + uv):**

```bash
brew install cmake opencascade z3 sqlite nlohmann-json tesseract sdl2 ffmpeg
uv venv .venv --python 3.12
uv pip install --python .venv/bin/python mlx-vlm mlx mlx-lm pymupdf opencv-python-headless pillow scipy numpy pytest
```

**Linux (Ubuntu 24.04):**

```bash
sudo apt-get update && sudo apt-get install -y \
  build-essential cmake ninja-build pkg-config \
  libocct-foundation-dev libocct-modeling-data-dev libocct-modeling-algorithms-dev libocct-ocaf-dev libocct-data-exchange-dev \
  libfontconfig-dev libtbb-dev libz3-dev libsqlite3-dev nlohmann-json3-dev libsdl2-dev tesseract-ocr python3-venv python3-pip
python3 -m venv .venv
.venv/bin/pip install pymupdf opencv-python-headless pillow scipy numpy pytest
```

**Airgapped Linux Container (`Dockerfile`):**

```bash
docker build -t forge-stack:v3 .
docker run --rm --network=none -v "$(pwd)/data:/opt/forge-stack/data:ro" forge-stack:v3 \
  --inspect-step data/raw/nist-mbe-pmi/as1-oc-214/as1-oc-214.stp
```

### 2. Fetch and SHA-256 Verify the Public Defense / NIST Corpus

```bash
# Download and SHA-256 verify all 52 public Distribution-A files (or pass --subset ci for the 35-file CI set)
.venv/bin/python scripts/fetch_public_corpus.py
.venv/bin/python scripts/fetch_public_corpus.py --verify-only
```

### 3. Build All C++20 Targets (0 Warnings) and Run CTest + Pytest

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DFORGE_STRICT_WARNINGS=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
.venv/bin/pytest -v printguard/tests/test_pipeline.py printguard/tests/test_vlm_v3.py forge_ecs/tests/test_forge_ecs.py
```

### 4. Run PrintGuard CLI (AP242 PMI, Assemblies, Custom Shop Overlays) & Benchmarks

```bash
# Inspect a STEP AP242 PMI model or multi-part AP214 assembly (B-Rep, NURBS, PMI, NAUO hierarchy, clash volume)
./build/printguard_cli --inspect-step data/raw/nist-mbe-pmi/as1-oc-214/as1-oc-214.stp

# Verify an F-IR PartSpec with 3D STEP + 1,976-spec ASSIST DB + custom prime/Navy/shop overlays
./build/printguard_cli --part-json part.json --step model.stp \
  --assist-db data/locked/assist_specs.db \
  --custom-specs data/examples/navy_subsafe_overlay.json \
  --shop-rules data/examples/aerospace_shop_rules.json

# Run full PrintGuard Bench v3 (airgapped local MLX)
.venv/bin/python printguard/bench/run_printguard_bench_v3.py

# Run ForgeECS Gate 2A & 2B benchmark
python3 forge_ecs/bench/run_gate2_bench.py
```

### 5. Launch the 120 FPS Interactive Factory Sandbox (`forge-view`)

```bash
# Keys: [1] 10-Offline  [2] 2x-Surge  [3] Defect Storm  [0] Baseline  [R] Live <2s Re-Opt  [U] Export USD  [Click] Inspect Brick
./build/forge_view --factory data/locked/devcom_compiled_factory.json
```

---

## License

Licensed under the **MIT + NO CLAUDE License (`MITNC-1.0`)** (`SPDX-License-Identifier: LicenseRef-MITNC-1.0`, Copyright 2026 Charles Scott Bradley). See [LICENSE](LICENSE) for full terms.

Third-party libraries and model weights (OpenCascade, Z3, SQLite, nlohmann/json, SDL2, PyMuPDF, OpenCV, Tesseract, MLX, Qwen3/Qwen3-VL) and public Distribution-A government test corpora (U.S. Army DEVCOM, NIST MBE PMI, MBx-IF) retain their respective upstream licenses and notices.
