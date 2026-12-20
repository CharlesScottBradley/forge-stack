# forge-stack

Airgapped neuro-symbolic defense Technical Data Package (TDP) compiler (**PrintGuard**, Path 1) and C++20 vectorized industrial-economics factory sandbox (**ForgeECS**, Path 2, gated behind Path 1), unified over a shared C++20 **Typed Factory IR (`F-IR`)**.

Designed for ITAR / CUI / airgapped aerospace and defense manufacturing environments: zero external cloud APIs, zero outbound telemetry, deterministic C++20 verification with formal SMT proofs and native 3D B-Rep STEP metrology, and local Apple Silicon MLX inference.

---

## Architecture

```
2D Engineering Drawing (Vector PDF / Degraded Scan) + 3D STEP (AP203/AP214/AP242)
  │
  ├─► Python Airgapped Perception & Local ML (printguard/python/)
  │     ├── pdf_ingest.py         : PyMuPDF spatial extraction + crop abstention
  │     ├── raster_pipeline.py    : OpenCV Hough deskew + zone tiling + blot abstention
  │     └── tc_dfm_extractor.py   : Local MLX structured TDP extraction
  │                                 (TC-DFM-4B fast path, TC-DFM-14B-RLVR, Qwen3-4B-AR,
  │                                  and PrintGuard-Hybrid verifier-gated router)
  │
  ▼  Typed Factory IR (F-IR: fir/include/fir/types.hpp, fir_part_spec.schema.json)
  │
  ├─► C++20 Deterministic Core (printguard/cpp/, build/printguard_cli)
  │     ├── y145_validator.{hpp,cpp} : ASME Y14.5-1994/2009/2018 rules (Y145_001–009)
  │     │                              + Z3 4.16 SMT solvers for Rule #1 (Y145_010)
  │     │                              & 1D tolerance chains with counterexample witnesses (Y145_011)
  │     ├── step_checker.{hpp,cpp}   : Native OpenCascade (OCCT) B-Rep metrology
  │     │                              envelope (STEP_001), diameters (STEP_002),
  │     │                              hole pattern counts (STEP_003), planar spacings (STEP_004),
  │     │                              fillet radii (STEP_005), hole/pocket depths (STEP_006),
  │     │                              AP203/AP214/AP242 schema & PMI header inspection
  │     ├── assist_graph.{hpp,cpp}   : Signed offline SQLite DLA ASSIST / SAE AMS / ASTM / AWS
  │     │                              spec verifier (177 specs: SPEC_001–004) + ProcessDAG compiler
  │     └── skill_tree.{hpp,cpp}     : Inherited family-level verification tree
  │                                    (Root -> Machining / Additive / Casting)
  │
  ▼  Verified F-IR PartSpec + ProcessDAG
  │
  ├─► Path 2: ForgeECS C++20 Factory Sandbox + Factory-DFM (forge_ecs/)
  │     ├── cpp/brick_catalog.{hpp,cpp}    : 24 parametric OEM defense/aerospace bricks
  │     ├── cpp/spatial_checker.{hpp,cpp}  : OBB clearances, 480V kVA power, slab load, NPI lane
  │     ├── cpp/soa_des_engine.{hpp,cpp}   : C++20 SoA DES (1.9ms/yr 50-station) + parallel portfolio + SA
  │     ├── usd_export/usd_exporter.*      : OpenUSD (.usda) 3D factory + bottleneck heatmap exporter
  │     ├── agent/factory_compiler.py      : Neuro-Symbolic Factory-DFM + HiGHS MILP + AR baselines
  │     └── viewer/forge_view.cpp          : 120 FPS C++20 SDL2 interactive sandbox + live crisis keys
```

---

## Gate 1.5 Hardened Benchmark Results (Path 1: PrintGuard v1.0)

Reproducible end-to-end verification recorded in `data/locked/gate1_results.json` on Apple Silicon M5 Max (`clang++ 17 -O3 -Wall -Wextra`, 0 warnings, Z3 4.16, OpenCascade 7.9, SQLite 3.53, local 8-bit MLX) against SHA-256-locked public Distribution-A U.S. Army DEVCOM Picatinny Arsenal paired `.stp`/`.pdf` TDPs (`19200_13122514..18_v3-3`) and NIST MBE PMI test cases (`CTC-FTC-Test-Cases.csv`, `nist_ctc-01..05.pdf`, `as1-oc-214.stp`).

**Verdict: `PASS` (12 / 12 Gate 1.5 checks)**

### Suite A, B, D, E Summary

| Suite | Scope | Result | Latency |
| :--- | :--- | :--- | :--- |
| **Suite A: Deterministic C++20 Verifier** | 104 cases (30 clean controls incl. DEVCOM/NIST + 74 Y14.5 / Z3 SMT / OCCT STEP / ASSIST traps) | **100.00% Precision, 100.00% Recall** (`TP=74, FP=0, TN=30, FN=0`) | `26.78 ms` mean (`155.46 ms` max) |
| **Suite B: Degraded Crop Abstention** | 40 rendered legacy callouts (20 legible/skewed, 20 coffee-stained/blurred) | **0.00% silent hallucinations**, **100.0% occluded abstain recall**, **20/20 legible exact** | `43.28 ms` mean / crop |
| **Suite D: Real DEVCOM `F-IR` Handoff** | 5 paired U.S. Army DEVCOM `.stp` + `.pdf` TDPs | **5/5 complete `ProcessDAG`**, **0 false STEP drifts**, caught real defects in published Army drawings | `10.3–151.5 ms` / part |
| **Suite E: Full-Page D-Size Raster** | 10 real DEVCOM D-size pages (5 skewed clean + 5 skewed coffee-stained) | **0.006 deg max deskew error** (`0.003 deg` mean), **0/5 clean false-abstain**, **5/5 stain abstain recall** | `3,994.01 ms` mean / page |

### Suite C: Matched Local Airgapped ML Comparison (M5 Max MLX, 80 Leaves across 8 Prints)

All models receive the exact same cleaned excerpt, general 10-field prompt, and ASSIST-category-partitioned candidate schema.

| Engine (Local 8-bit MLX) | Valid JSON | Leaf Accuracy | Mean Latency | Token Split (`forced / stage_a / ptr / diffused`) | Notes |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **`TC-DFM-4B-MLX-8bit`** (zero-shot) | 100.0% | **90.00%** (`72/80`) | **599.47 ms** | `520 / 461 / 0 / 0` | **3.38x faster** than matched 4B AR |
| **`TC-DFM-14B-RLVR-MLX-8bit`** (zero-shot) | 100.0% | **98.75%** (`79/80`) | 2,242.75 ms | `520 / 457 / 0 / 0` | Schema-guaranteed diffusion |
| **`Qwen3-4B-8bit-AR-MLX`** (matched AR) | 100.0% | **100.00%** (`80/80`) | 2,028.98 ms | N/A (AR) | Exact-accuracy 4B baseline |
| **`PrintGuard-Hybrid`** (`4B -> Gate -> AR`) | 100.0% | **100.00%** (`80/80`) | 2,193.26 ms | `520 / 461 / 0 / 0` | Escalated `6/8` zero-shot; caught 100% of 4B errors |

### Real Defects Detected in Published U.S. Army Picatinny Drawings (`devcom-supi`)

- `19200_13122516_v3-3.pdf`: Feature control frame `⌓.005 A B C` references undefined **Datum C** (`Y145_004`) when only Datums A and B exist on the drawing, and calls a tight `0.127 mm` profile on polymer PBF without post-machining (`SKILL_AM_001`).
- `19200_13122514_v3-3.pdf` & `19200_13122517_v3-3.pdf`: Notes specify both **Polymer Powder Bed Fusion** and **Aluminum Hard Anodize (`MIL-A-8625F`, superseded by `MIL-PRF-8625`)** without conditional scoping (`SPEC_001`, `SPEC_004`).

---

## Gate 2A & 2B Benchmark Results (Path 2: ForgeECS + Factory-DFM v1.0)

Reproducible end-to-end verification recorded in `data/locked/gate2_results.json` on Apple Silicon M5 Max (`clang++ 17 -O3 -Wall -Wextra`, 0 warnings).

**Verdict: `PASS` (11 / 11 Gate 2A & 2B checks)**

### Gate 2A: C++20 SoA Engine Speed & Analytical Queueing Proof

| Metric | Measured Result | Gate 2A Threshold |
| :--- | :--- | :--- |
| **50-Station 1-Year Stochastic Factory (`10,228` jobs)** | **`1.92 ms`** mean (`16.42B x` real-time) | `< 5.0 ms` |
| **4-Scenario Parallel Crisis Portfolio** (`Baseline`, `2x Surge`, `10 Machines Offline`, `Vendor Storm`) | **`2.58 ms`** total (4 threads) | — |
| **Analytical M/M/1 & M/M/4 Erlang-C Utilization Drift** | **`0.22%`** (`M/M/1`), **`0.05%`** (`M/M/4`) | `< 1.0%` |
| **Little's Law Identity (`L = lambda * W`) Drift** | **`1.50e-16`** (`M/M/1`), **`1.93e-16`** (`M/M/4`) | `0.0%` (`< 1e-6`) |
| **OpenUSD (`.usda`) Export** | Valid `#usda 1.0` scene (`data/locked/devcom_compiled_factory.usda`) | Valid export |

### Gate 2B: End-to-End BOM-to-Factory Compilation (3 Multi-Part Defense BOMs)

Evaluated across (1) Real U.S. Army DEVCOM 5-part paired TDPs compiled live via Path 1 `PrintGuard`, (2) Unseen Tactical Drone Propulsion & Valve BOM, and (3) Unseen Naval Cast-and-Machine Manifold BOM under the exact same 4-scenario stochastic C++20 `ForgeECS` oracle:

| Compiler / Baseline | Mean Composite Score | Worst-Case Crisis OTD | Expected Unit Cost | Mean Compile Latency | Valid & Within CapEx |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **Static MILP** (`SciPy HiGHS`) | `560.92` | `40.7%` | `$289.03` | `1.2 ms` | Yes |
| **Cold-Start C++20 SA** (`80 iters / 320 yr-sims`) | `1,230.97` | `91.0%` | `$253.44` | `217.8 ms` | Yes |
| **`Qwen3-4B-8bit-AR-MLX`** (zero-shot) | `602.38` | `86.4%` | `$579.82` | `3,539.5 ms` | Valid JSON (1/3 over CapEx) |
| **`Factory-DFM-4B`** (zero-shot, `stage_b_diffused=0`) | `477.14` | `73.4%` | `$582.93` | `1,099.8 ms` (`3.22x` faster than AR) | Yes |
| **`Factory-DFM-4B + Verifier-Refined`** | `949.32` | `97.0%` | `$429.21` | `1,195.8 ms` | Yes (`100%`) |
| **`Factory-DFM-14B-RLVR + Verifier-Refined`** | `936.36` | **`100.0%`** | `$459.92` | `4,196.0 ms` | Yes (`100%`) |
| **`Factory-DFM-NeuroSymbolic`** (`TC-DFM-4B` arch + analytical sizing + `ForgeECS` polish) | **`1,242.83`** | **`93.2%`** | **`$253.13`** | **`1,006.5 ms`** (`3.52x` faster than AR) | **Yes (`100%`)** |

---

## Build, Test, and Run

### Prerequisites (macOS / Homebrew)

```bash
brew install cmake opencascade z3 sqlite nlohmann-json tesseract sdl2
```

### Build C++20 Core & Run Unit Tests

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

### Run CLI Directly

```bash
# Inspect 3D STEP B-Rep metrology (envelope, holes, planar spacings, fillets, depths, AP schema)
./build/printguard_cli --inspect-step data/raw/devcom-supi/sUPI\ Mechanicals/19200_13122514_v3-3.stp

# Verify an F-IR PartSpec JSON against a STEP model and offline DLA ASSIST SQLite DB
./build/printguard_cli \
  --part-json path/to/part_spec.json \
  --step path/to/model.stp \
  --assist-db data/locked/assist_specs.db
```

### Run Python Integration Tests & Gate 1.5 Benchmark

```bash
# Rebuild offline 177-spec DLA ASSIST SQLite database (optional; prebuilt in data/locked/)
python3 printguard/bench/build_assist_db.py

# Run end-to-end DEVCOM verification pipeline
python3 printguard/python/pipeline.py

# Run full 5-suite Gate 1.5 torture benchmark (requires local MLX models)
python3 printguard/bench/run_gate1_bench.py

# Run Gate 2A & 2B ForgeECS + Factory-DFM benchmark (PrintGuard -> F-IR -> ForgeECS -> OpenUSD)
python3 forge_ecs/bench/run_gate2_bench.py

# Launch 120 FPS C++20 SDL2 interactive factory sandbox on the compiled DEVCOM factory
# Keys: [1] 10-Offline  [2] 2x-Surge  [3] Vendor Storm  [0] Baseline  [R] Live <2s Re-Opt  [U] Export USD
./build/forge_view --factory data/locked/devcom_compiled_factory.json
```

---

## Repository Layout

- `fir/` — Shared C++20 Typed Factory IR headers (`types.hpp`, `json_io.hpp`) and Draft 2020-12 JSON Schema (`fir_part_spec.schema.json`).
- `printguard/cpp/` — Hardened C++20 deterministic verifier library (`libprintguard_core.a`) and CLI (`printguard_cli`).
- `printguard/python/` — Airgapped PDF vector ingestion, full-page raster deskew/abstention, local MLX extractors, and verifier-gated hybrid router.
- `printguard/bench/` — Offline DLA ASSIST DB generator and 5-suite Gate 1.5 benchmark harness.
- `printguard/tests/` — C++20 CTest suite (`test_printguard_cpp.cpp`) and Python integration tests (`test_pipeline.py`).
- `forge_ecs/cpp/` — C++20 SoA discrete-event engine (`soa_des_engine.*`), 24-brick OEM catalog (`brick_catalog.*`), continuous spatial/power/slab checker (`spatial_checker.*`), and CLI (`forge_ecs_cli`).
- `forge_ecs/usd_export/` — OpenUSD (`.usda`) 3D factory scene & bottleneck heatmap exporter.
- `forge_ecs/agent/` — Airgapped `Factory-DFM` compiler (`TC-DFM-4B/14B`, Neuro-Symbolic architecture compiler, HiGHS MILP & Qwen3-4B-AR baselines).
- `forge_ecs/viewer/` — 120 FPS C++20 SDL2 interactive factory sandbox (`forge_view`) with live crisis injection & `<2s` re-optimization.
- `forge_ecs/bench/` & `forge_ecs/tests/` — Gate 2A/2B torture benchmark, C++20 CTest suite, and Python integration tests.
- `data/locked/` — SHA-256 corpus manifest, prebuilt 177-spec SQLite DLA ASSIST DB, reconciled `gate1_results.json` & `gate2_results.json`, and exported DEVCOM `.json`/`.usda` factory artifacts.

---

## License

Licensed under the **MIT + NO CLAUDE License (`MITNC-1.0`)** (`SPDX-License-Identifier: LicenseRef-MITNC-1.0`). See [`LICENSE`](LICENSE) for full terms.

Third-party dependencies (OpenCascade, Z3, SQLite, nlohmann/json, PyMuPDF, OpenCV, Tesseract, MLX, Qwen3 weights) and public Distribution-A government test corpora (U.S. Army DEVCOM, NIST MBE PMI) retain their respective upstream licenses and notices.
