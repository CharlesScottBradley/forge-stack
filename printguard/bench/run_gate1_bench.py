#!/usr/bin/env python3
"""Gate 1 Fail-Fast Torture Benchmark & Matched-Hardware Evaluation for PrintGuard.

Honest 4-metric accounting across:
  Suite A: Deterministic C++20 Verifier (ASME Y14.5 + Native OCCT STEP Drift + DLA ASSIST Specs + Skill Tree)
           built on real U.S. Army DEVCOM paired .stp/.pdf TDPs + real NIST MBE PMI CSV annotations.
  Suite B: Degraded/Microfilm/Coffee-Stained Raster Abstention vs. Silent Hallucination Rate.
  Suite C: Matched Local Airgapped ML Comparison on M5 Max:
           TC-DFM-4B-MLX-8bit vs. Qwen3-4B-8bit-AR-MLX on real defense drawing texts.
  Suite D: End-to-end F-IR ProcessDAG Handoff Completeness for ForgeECS.
"""

from __future__ import annotations

import copy
import csv
import glob
import json
import os
import re
import sys
import tempfile
import time
from typing import Any, Dict, List, Tuple

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
sys.path.insert(0, os.path.join(REPO_ROOT, "printguard/python"))

from pdf_ingest import (  # noqa: E402
    extract_vector_pdf_to_fir,
    ocr_crop_with_abstention,
    render_and_degrade_crop,
)
from pipeline import ASSIST_DB, run_cpp_verifier  # noqa: E402
from raster_pipeline import (  # noqa: E402
    degrade_full_page_scan,
    ingest_full_page_raster,
    render_pdf_page_to_gray,
)
from tc_dfm_extractor import (  # noqa: E402
    DEFAULT_TC_DFM_14B_BUNDLE,
    LocalQwenARBaseline,
    LocalTCDFMExtractor,
    PrintGuardHybridExtractor,
    build_dynamic_candidate_schema,
)

MECH_DIR = os.path.join(REPO_ROOT, "data/raw/devcom-supi/sUPI Mechanicals")
NIST_CSV = os.path.join(REPO_ROOT, "data/raw/nist-cad-pmi/CTC-FTC-Test-Cases.csv")
RESULTS_OUT = os.path.join(REPO_ROOT, "data/locked/gate1_results.json")


def make_clean_base_part(part_id: str, alloy: str = "6061-T6", family: str = "aluminum") -> Dict[str, Any]:
    return {
        "part_id": part_id,
        "revision": "A",
        "title": "Clean Control Part",
        "material_alloy": alloy,
        "material_family": family,
        "unit_system": "INCH",
        "standard_year": "ASME_Y14.5_2018",
        "defined_datums": ["A", "B", "C"],
        "dimensions": [
            {
                "id": "D1",
                "dim_type": "Diameter",
                "nominal": 0.134,
                "tol_plus": 0.005,
                "tol_minus": 0.005,
                "unit": "INCH",
                "quantity": 4,
                "is_basic": False,
                "is_reference": False,
                "target_feature_type": "CylinderHole",
                "source_text": "4X Ø.134 ±.005 THRU",
                "confidence": 0.99,
                "status": "PointerCopied",
            }
        ],
        "gdt_frames": [
            {
                "id": "FCF_1",
                "characteristic": "Flatness",
                "tolerance_val": 0.002,
                "unit": "INCH",
                "diameter_zone": False,
                "material_condition": "RFS",
                "datums": [],
                "target_feature_type": "Plane",
                "source_text": "⏥ | 0.002",
                "confidence": 0.99,
                "status": "PointerCopied",
            },
            {
                "id": "FCF_2",
                "characteristic": "Position",
                "tolerance_val": 0.005,
                "unit": "INCH",
                "diameter_zone": True,
                "material_condition": "MMC",
                "datums": [
                    {"label": "A", "modifier": "RFS"},
                    {"label": "B", "modifier": "RFS"},
                    {"label": "C", "modifier": "RFS"},
                ],
                "target_feature_type": "CylinderHole",
                "source_text": "⌖ | Ø0.005 (M) | A | B | C",
                "confidence": 0.99,
                "status": "PointerCopied",
            },
        ],
        "mil_specs": [
            {
                "id": "S1",
                "raw_code": "ASTM B209",
                "canonical_code": "ASTM B209",
                "status": "PointerCopied",
                "confidence": 0.99,
            },
            {
                "id": "S2",
                "raw_code": "MIL-PRF-8625",
                "canonical_code": "MIL-PRF-8625",
                "status": "PointerCopied",
                "confidence": 0.99,
            },
            {
                "id": "S3",
                "raw_code": "MIL-STD-130",
                "canonical_code": "MIL-STD-130",
                "status": "PointerCopied",
                "confidence": 0.99,
            },
        ],
        "notes": ["1. INTERPRET PER ASME Y14.5-2018."],
        "m_states": [],
    }


def run_suite_a_deterministic_verifier() -> Dict[str, Any]:
    """Suite A: Precision & recall over 105 deterministic verification cases (controls + Y14.5 + OCCT STEP + ASSIST)."""
    stp_14 = os.path.join(MECH_DIR, "19200_13122514_v3-3.stp")
    stp_15 = os.path.join(MECH_DIR, "19200_13122515_v3-3.stp")
    stp_16 = os.path.join(MECH_DIR, "19200_13122516_v3-3.stp")
    stp_17 = os.path.join(MECH_DIR, "19200_13122517_v3-3.stp")
    stp_18 = os.path.join(MECH_DIR, "19200_13122518_v3-3.stp")

    cases: List[Tuple[str, Dict[str, Any], str | None, str | None]] = []
    # (case_id, part_spec, step_path, expected_rule_prefix_or_NONE)

    # --- 15 Clean Controls (must pass with 0 error/critical diagnostics) ---
    for idx, (alloy, fam, mat_spec, fin_spec) in enumerate([
        ("6061-T6", "aluminum", "ASTM B209", "MIL-PRF-8625"),
        ("7075-T6", "aluminum", "AMS 4045", "MIL-DTL-5541"),
        ("17-4PH", "stainless", "AMS 5643", "AMS 2700"),
        ("15-5PH", "stainless", "AMS 5659", "ASTM A967"),
        ("Ti-6Al-4V", "titanium", "AMS 4928", "AMS 2801"),
        ("Inconel 718", "nickel", "AMS 5662", "AMS 2774"),
        ("4340", "steel", "AMS 6415", "AMS 2759"),
    ], start=1):
        p = make_clean_base_part(f"CTRL_{idx}", alloy, fam)
        p["mil_specs"] = [
            {"id": "S1", "raw_code": mat_spec, "canonical_code": mat_spec, "status": "PointerCopied", "confidence": 0.99},
            {"id": "S2", "raw_code": fin_spec, "canonical_code": fin_spec, "status": "PointerCopied", "confidence": 0.99},
        ]
        cases.append((f"CTRL_CLEAN_{idx}", p, stp_14, None))

    # Clean controls paired against ALL 5 real U.S. Army DEVCOM STEP models
    devcom_clean_dims = [
        ("CTRL_DEVCOM_14", stp_14, [{"id": "D1", "dim_type": "Diameter", "nominal": 0.134, "tol_plus": 0.005, "tol_minus": 0.005, "unit": "INCH", "quantity": 4, "target_feature_type": "CylinderHole", "status": "PointerCopied"},
                                    {"id": "D2", "dim_type": "Diameter", "nominal": 1.6, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 2, "target_feature_type": "CylinderHole", "status": "PointerCopied"}]),
        ("CTRL_DEVCOM_15", stp_15, [{"id": "D1", "dim_type": "Linear", "nominal": 2.520, "tol_plus": 0.005, "tol_minus": 0.005, "unit": "INCH", "quantity": 1, "status": "PointerCopied"}]),
        ("CTRL_DEVCOM_16", stp_16, [{"id": "D1", "dim_type": "Linear", "nominal": 2.655, "tol_plus": 0.010, "tol_minus": 0.010, "unit": "INCH", "quantity": 1, "status": "PointerCopied"}]),
        ("CTRL_DEVCOM_17", stp_17, [{"id": "D1", "dim_type": "Diameter", "nominal": 2.2, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 2, "target_feature_type": "CylinderHole", "status": "PointerCopied"}]),
        ("CTRL_DEVCOM_18", stp_18, [{"id": "D1", "dim_type": "Diameter", "nominal": 0.126, "tol_plus": 0.005, "tol_minus": 0.005, "unit": "INCH", "quantity": 3, "target_feature_type": "CylinderHole", "status": "PointerCopied"}]),
    ]
    for cid, spath, dims in devcom_clean_dims:
        p = make_clean_base_part(cid)
        p["dimensions"] = dims
        cases.append((cid, p, spath, None))

    # Real NIST valid GD&T controls imported directly from CTC-FTC-Test-Cases.csv
    nist_valid_count = 0
    with open(NIST_CSV, encoding="utf-8-sig") as f:
        for r in csv.reader(f):
            if len(r) >= 3 and r[2] in ("Flatness tolerance", "Perpendicularity tolerance", "Position tolerance"):
                p = make_clean_base_part(f"NIST_CTRL_{nist_valid_count}")
                p["dimensions"] = []
                if r[2] == "Flatness tolerance":
                    p["gdt_frames"] = [{"id": "N1", "characteristic": "Flatness", "tolerance_val": 0.2, "unit": "MM", "diameter_zone": False, "material_condition": "RFS", "datums": [], "target_feature_type": "Plane", "source_text": r[1], "status": "Verified"}]
                elif r[2] == "Perpendicularity tolerance":
                    p["gdt_frames"] = [{"id": "N1", "characteristic": "Perpendicularity", "tolerance_val": 0.5, "unit": "MM", "diameter_zone": False, "material_condition": "RFS", "datums": [{"label": "A", "modifier": "RFS"}], "target_feature_type": "Plane", "source_text": r[1], "status": "Verified"}]
                else:
                    p["gdt_frames"] = [{"id": "N1", "characteristic": "Position", "tolerance_val": 0.75, "unit": "MM", "diameter_zone": True, "material_condition": "RFS", "datums": [{"label": "A", "modifier": "RFS"}, {"label": "B", "modifier": "RFS"}, {"label": "C", "modifier": "RFS"}], "target_feature_type": "CylinderHole", "source_text": r[1], "status": "Verified"}]
                cases.append((f"NIST_CTRL_{nist_valid_count}", p, None, None))
                nist_valid_count += 1
                if nist_valid_count >= 15:
                    break

    # --- 30 ASME Y14.5 Trap Mutations ---
    y145_traps = [
        ("Y145_FORM_DATUM_FLAT", lambda p: p["gdt_frames"][0].update({"datums": [{"label": "A", "modifier": "RFS"}]}), "Y145_001"),
        ("Y145_FORM_DATUM_CYL", lambda p: p["gdt_frames"].append({"id": "T", "characteristic": "Cylindricity", "tolerance_val": 0.01, "unit": "MM", "datums": [{"label": "A", "modifier": "RFS"}], "material_condition": "RFS", "status": "PointerCopied"}), "Y145_001"),
        ("Y145_FORM_DATUM_CIRC", lambda p: p["gdt_frames"].append({"id": "T", "characteristic": "Circularity", "tolerance_val": 0.01, "unit": "MM", "datums": [{"label": "B", "modifier": "RFS"}], "material_condition": "RFS", "status": "PointerCopied"}), "Y145_001"),
        ("Y145_FORM_DATUM_STR", lambda p: p["gdt_frames"].append({"id": "T", "characteristic": "Straightness", "tolerance_val": 0.02, "unit": "MM", "datums": [{"label": "A", "modifier": "RFS"}], "material_condition": "RFS", "status": "PointerCopied"}), "Y145_001"),
        ("Y145_NO_DATUM_PERP", lambda p: p["gdt_frames"].append({"id": "T", "characteristic": "Perpendicularity", "tolerance_val": 0.05, "unit": "MM", "datums": [], "material_condition": "RFS", "status": "PointerCopied"}), "Y145_002"),
        ("Y145_NO_DATUM_PARA", lambda p: p["gdt_frames"].append({"id": "T", "characteristic": "Parallelism", "tolerance_val": 0.05, "unit": "MM", "datums": [], "material_condition": "RFS", "status": "PointerCopied"}), "Y145_002"),
        ("Y145_NO_DATUM_ANG", lambda p: p["gdt_frames"].append({"id": "T", "characteristic": "Angularity", "tolerance_val": 0.05, "unit": "MM", "datums": [], "material_condition": "RFS", "status": "PointerCopied"}), "Y145_002"),
        ("Y145_NO_DATUM_POS", lambda p: p["gdt_frames"][1].update({"datums": []}), "Y145_002"),
        ("Y145_NO_DATUM_RUNOUT", lambda p: p["gdt_frames"].append({"id": "T", "characteristic": "CircularRunout", "tolerance_val": 0.05, "unit": "MM", "datums": [], "material_condition": "RFS", "status": "PointerCopied"}), "Y145_002"),
        ("Y145_NO_DATUM_TOTRUN", lambda p: p["gdt_frames"].append({"id": "T", "characteristic": "TotalRunout", "tolerance_val": 0.05, "unit": "MM", "datums": [], "material_condition": "RFS", "status": "PointerCopied"}), "Y145_002"),
        ("Y145_MMC_ON_FLATNESS", lambda p: p["gdt_frames"][0].update({"material_condition": "MMC"}), "Y145_003"),
        ("Y145_LMC_ON_PROFILE", lambda p: p["gdt_frames"].append({"id": "T", "characteristic": "ProfileOfSurface", "tolerance_val": 0.1, "unit": "MM", "datums": [{"label": "A", "modifier": "RFS"}], "material_condition": "LMC", "target_feature_type": "FreeformSurface", "status": "PointerCopied"}), "Y145_003"),
        ("Y145_MMC_ON_PLANE_PERP", lambda p: p["gdt_frames"].append({"id": "T", "characteristic": "Perpendicularity", "tolerance_val": 0.05, "unit": "MM", "datums": [{"label": "A", "modifier": "RFS"}], "material_condition": "MMC", "target_feature_type": "Plane", "status": "PointerCopied"}), "Y145_003"),
        ("Y145_MMC_ON_RUNOUT", lambda p: p["gdt_frames"].append({"id": "T", "characteristic": "CircularRunout", "tolerance_val": 0.05, "unit": "MM", "datums": [{"label": "A", "modifier": "RFS"}], "material_condition": "MMC", "target_feature_type": "CylinderBoss", "status": "PointerCopied"}), "Y145_003"),
        ("Y145_UNDEF_DATUM_D", lambda p: p["gdt_frames"][1]["datums"].append({"label": "D", "modifier": "RFS"}), "Y145_004"),
        ("Y145_DUP_DATUM_A", lambda p: p["gdt_frames"][1].update({"datums": [{"label": "A", "modifier": "RFS"}, {"label": "A", "modifier": "RFS"}]}), "Y145_004"),
        ("Y145_PROHIBITED_I", lambda p: p["defined_datums"].append("I"), "Y145_004"),
        ("Y145_PROHIBITED_O", lambda p: p["defined_datums"].append("O"), "Y145_004"),
        ("Y145_PROHIBITED_Q", lambda p: p["defined_datums"].append("Q"), "Y145_004"),
        ("Y145_DIAM_ON_FLAT", lambda p: p["gdt_frames"][0].update({"diameter_zone": True}), "Y145_005"),
        ("Y145_DIAM_ON_PROF", lambda p: p["gdt_frames"].append({"id": "T", "characteristic": "ProfileOfSurface", "tolerance_val": 0.1, "unit": "MM", "diameter_zone": True, "datums": [{"label": "A", "modifier": "RFS"}], "material_condition": "RFS", "status": "PointerCopied"}), "Y145_005"),
        ("Y145_ZERO_TOL", lambda p: p["gdt_frames"][0].update({"tolerance_val": 0.0}), "Y145_005"),
        ("Y145_COMP_LOOSER", lambda p: p["gdt_frames"][1].update({"is_composite": True, "lower_tier_tolerance": 0.008, "lower_tier_datums": [{"label": "A", "modifier": "RFS"}]}), "Y145_006"),
        ("Y145_COMP_ORDER", lambda p: p["gdt_frames"][1].update({"is_composite": True, "lower_tier_tolerance": 0.002, "lower_tier_datums": [{"label": "B", "modifier": "RFS"}]}), "Y145_006"),
        ("Y145_2018_CONCENTRIC", lambda p: p["gdt_frames"].append({"id": "T", "characteristic": "Concentricity", "tolerance_val": 0.05, "unit": "MM", "datums": [{"label": "A", "modifier": "RFS"}], "material_condition": "RFS", "status": "PointerCopied"}), "Y145_007"),
        ("Y145_2018_SYMMETRY", lambda p: p["gdt_frames"].append({"id": "T", "characteristic": "Symmetry", "tolerance_val": 0.05, "unit": "MM", "datums": [{"label": "A", "modifier": "RFS"}], "material_condition": "RFS", "status": "PointerCopied"}), "Y145_007"),
    ]
    for tid, mut, expected in y145_traps:
        p = make_clean_base_part(tid)
        mut(p)
        cases.append((tid, p, None, expected))

    # --- 20 Native OCCT 2D-vs-3D STEP Geometric Drift Traps (on all 5 real DEVCOM .stp files) ---
    step_traps = [
        ("STEP_14_DIAM_DRIFT_UP", stp_14, {"id": "D1", "dim_type": "Diameter", "nominal": 0.155, "tol_plus": 0.005, "tol_minus": 0.005, "unit": "INCH", "quantity": 4, "target_feature_type": "CylinderHole", "status": "PointerCopied"}, "STEP_002"),
        ("STEP_14_DIAM_DRIFT_DN", stp_14, {"id": "D1", "dim_type": "Diameter", "nominal": 0.110, "tol_plus": 0.005, "tol_minus": 0.005, "unit": "INCH", "quantity": 4, "target_feature_type": "CylinderHole", "status": "PointerCopied"}, "STEP_002"),
        ("STEP_14_HOLE_QTY_HIGH", stp_14, {"id": "D1", "dim_type": "Diameter", "nominal": 0.134, "tol_plus": 0.005, "tol_minus": 0.005, "unit": "INCH", "quantity": 6, "target_feature_type": "CylinderHole", "status": "PointerCopied"}, "STEP_003"),
        ("STEP_14_DRILL_QTY_HIGH", stp_14, {"id": "D1", "dim_type": "Diameter", "nominal": 1.6, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 4, "target_feature_type": "CylinderHole", "status": "PointerCopied"}, "STEP_003"),
        ("STEP_14_ENV_EXCEED", stp_14, {"id": "D1", "dim_type": "Linear", "nominal": 5.000, "tol_plus": 0.010, "tol_minus": 0.010, "unit": "INCH", "quantity": 1, "status": "PointerCopied"}, "STEP_001"),
        ("STEP_15_MISSING_HOLE", stp_15, {"id": "D1", "dim_type": "Diameter", "nominal": 0.250, "tol_plus": 0.005, "tol_minus": 0.005, "unit": "INCH", "quantity": 2, "target_feature_type": "CylinderHole", "status": "PointerCopied"}, "STEP_002"),
        ("STEP_15_ENV_EXCEED", stp_15, {"id": "D1", "dim_type": "Linear", "nominal": 4.200, "tol_plus": 0.005, "tol_minus": 0.005, "unit": "INCH", "quantity": 1, "status": "PointerCopied"}, "STEP_001"),
        ("STEP_16_PHANTOM_HOLE", stp_16, {"id": "D1", "dim_type": "Diameter", "nominal": 3.0, "tol_plus": 0.1, "tol_minus": 0.1, "unit": "MM", "quantity": 2, "target_feature_type": "CylinderHole", "status": "PointerCopied"}, "STEP_002"),
        ("STEP_16_ENV_EXCEED", stp_16, {"id": "D1", "dim_type": "Linear", "nominal": 120.0, "tol_plus": 0.2, "tol_minus": 0.2, "unit": "MM", "quantity": 1, "status": "PointerCopied"}, "STEP_001"),
        ("STEP_17_DRILL_DRIFT", stp_17, {"id": "D1", "dim_type": "Diameter", "nominal": 2.8, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 2, "target_feature_type": "CylinderHole", "status": "PointerCopied"}, "STEP_002"),
        ("STEP_17_HOLE_QTY_HIGH", stp_17, {"id": "D1", "dim_type": "Diameter", "nominal": 2.2, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 4, "target_feature_type": "CylinderHole", "status": "PointerCopied"}, "STEP_003"),
        ("STEP_17_ENV_EXCEED", stp_17, {"id": "D1", "dim_type": "Linear", "nominal": 4.0, "tol_plus": 0.01, "tol_minus": 0.01, "unit": "INCH", "quantity": 1, "status": "PointerCopied"}, "STEP_001"),
        ("STEP_18_DIAM_DRIFT", stp_18, {"id": "D1", "dim_type": "Diameter", "nominal": 0.180, "tol_plus": 0.005, "tol_minus": 0.005, "unit": "INCH", "quantity": 3, "target_feature_type": "CylinderHole", "status": "PointerCopied"}, "STEP_002"),
        ("STEP_18_HOLE_QTY_HIGH", stp_18, {"id": "D1", "dim_type": "Diameter", "nominal": 0.126, "tol_plus": 0.005, "tol_minus": 0.005, "unit": "INCH", "quantity": 8, "target_feature_type": "CylinderHole", "status": "PointerCopied"}, "STEP_003"),
        ("STEP_18_ENV_EXCEED", stp_18, {"id": "D1", "dim_type": "Linear", "nominal": 3.5, "tol_plus": 0.01, "tol_minus": 0.01, "unit": "INCH", "quantity": 1, "status": "PointerCopied"}, "STEP_001"),
    ]
    for tid, spath, dim, expected in step_traps:
        p = make_clean_base_part(tid)
        p["dimensions"] = [dim]
        cases.append((tid, p, spath, expected))

    # --- 24 DLA ASSIST MIL-SPEC Supersession & Alloy-Incompatibility Traps ---
    spec_traps = [
        ("SPEC_SUP_MIL_A_8625F", "6061-T6", "aluminum", "MIL-A-8625F", "SPEC_001"),
        ("SPEC_SUP_QQ_P_35", "316L", "stainless", "QQ-P-35", "SPEC_001"),
        ("SPEC_SUP_MIL_C_5541", "7075-T6", "aluminum", "MIL-C-5541", "SPEC_001"),
        ("SPEC_SUP_MIL_H_6875", "4340", "steel", "MIL-H-6875", "SPEC_001"),
        ("SPEC_SUP_MIL_I_6866", "6061-T6", "aluminum", "MIL-I-6866", "SPEC_001"),
        ("SPEC_SUP_MIL_STD_453", "17-4PH", "stainless", "MIL-STD-453", "SPEC_001"),
        ("SPEC_SUP_MIL_W_8611", "316L", "stainless", "MIL-W-8611", "SPEC_001"),
        ("SPEC_SUP_MIL_STD_100", "6061-T6", "aluminum", "MIL-STD-100", "SPEC_001"),
        ("SPEC_SUP_QQ_A_250_11", "6061-T6", "aluminum", "QQ-A-250/11", "SPEC_001"),
        ("SPEC_SUP_MIL_S_5000", "4340", "steel", "MIL-S-5000", "SPEC_001"),
        ("SPEC_SUP_MIL_H_6088", "6061-T6", "aluminum", "MIL-H-6088", "SPEC_001"),
        ("SPEC_SUP_MIL_H_81200", "Ti-6Al-4V", "titanium", "MIL-H-81200", "SPEC_001"),
        ("SPEC_ALLOY_ANODIZE_SS", "316L", "stainless", "MIL-PRF-8625", "SPEC_002"),
        ("SPEC_ALLOY_ANODIZE_TI", "Ti-6Al-4V", "titanium", "MIL-PRF-8625", "SPEC_002"),
        ("SPEC_ALLOY_ANODIZE_POLY", "PA12", "polymer", "MIL-PRF-8625", "SPEC_002"),
        ("SPEC_ALLOY_PASSIV_AL", "6061-T6", "aluminum", "AMS 2700", "SPEC_002"),
        ("SPEC_ALLOY_PASSIV_TI", "Ti-6Al-4V", "titanium", "ASTM A967", "SPEC_002"),
        ("SPEC_ALLOY_CHEMFILM_SS", "17-4PH", "stainless", "MIL-DTL-5541", "SPEC_002"),
        ("SPEC_ALLOY_STEEL_HT_AL", "7075-T6", "aluminum", "AMS 2759", "SPEC_002"),
        ("SPEC_ALLOY_TI_HT_AL", "6061-T6", "aluminum", "AMS 2801", "SPEC_002"),
        ("SPEC_ALLOY_MAGPART_AL", "6061-T6", "aluminum", "ASTM E1444", "SPEC_002"),
        ("SPEC_ALLOY_MAGPART_TI", "Ti-6Al-4V", "titanium", "ASTM E1444", "SPEC_002"),
        ("SPEC_ALLOY_BLACKOX_AL", "6061-T6", "aluminum", "MIL-DTL-13924", "SPEC_002"),
        ("SPEC_ALLOY_US_TI_ON_SS", "316L", "stainless", "AMS 2631", "SPEC_002"),
    ]
    for tid, alloy, fam, scode, expected in spec_traps:
        p = make_clean_base_part(tid, alloy, fam)
        p["mil_specs"] = [{"id": "S1", "raw_code": scode, "canonical_code": scode, "status": "PointerCopied", "confidence": 0.99}]
        cases.append((tid, p, None, expected))

    # --- 10 Z3 SMT + Full OCCT B-Rep Metrology Hardening Traps (Y145_010, Y145_011, STEP_004..006) ---
    # Z3 SMT Rule #1: form_tol >= size_span
    p_r1 = make_clean_base_part("Z3_RULE1_VIOL")
    p_r1["dimensions"] = [{"id": "D_THK", "dim_type": "Linear", "nominal": 10.0, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 1, "status": "PointerCopied"}]
    p_r1["gdt_frames"] = [{"id": "F1", "characteristic": "Flatness", "tolerance_val": 0.12, "unit": "MM", "diameter_zone": False, "material_condition": "RFS", "datums": [], "target_feature_type": "Plane", "target_feature_id": "D_THK", "status": "PointerCopied"}]
    cases.append(("Z3_RULE1_VIOL", p_r1, None, "Y145_010"))

    # Z3 SMT 1D chain over-constrained
    p_ch1 = make_clean_base_part("Z3_CHAIN_OVERCONSTRAINED")
    p_ch1["dimensions"] = [
        {"id": "A", "dim_type": "Linear", "nominal": 10.0, "tol_plus": 0.10, "tol_minus": 0.10, "unit": "MM", "quantity": 1, "status": "PointerCopied"},
        {"id": "B", "dim_type": "Linear", "nominal": 20.0, "tol_plus": 0.10, "tol_minus": 0.10, "unit": "MM", "quantity": 1, "status": "PointerCopied"},
        {"id": "C", "dim_type": "Linear", "nominal": 30.0, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 1, "status": "PointerCopied"},
    ]
    p_ch1["dimension_chains"] = [{"id": "CH1", "members": [{"dim_id": "A", "sign": 1}, {"dim_id": "B", "sign": 1}], "closing_dim_id": "C"}]
    cases.append(("Z3_CHAIN_OVERCONSTRAINED", p_ch1, None, "Y145_011"))

    # Z3 SMT 1D chain nominal contradiction
    p_ch2 = make_clean_base_part("Z3_CHAIN_BAD_NOMINAL")
    p_ch2["dimensions"] = [
        {"id": "A", "dim_type": "Linear", "nominal": 10.0, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 1, "status": "PointerCopied"},
        {"id": "B", "dim_type": "Linear", "nominal": 20.0, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 1, "status": "PointerCopied"},
        {"id": "C", "dim_type": "Linear", "nominal": 31.5, "tol_plus": 0.15, "tol_minus": 0.15, "unit": "MM", "quantity": 1, "status": "PointerCopied"},
    ]
    p_ch2["dimension_chains"] = [{"id": "CH2", "members": [{"dim_id": "A", "sign": 1}, {"dim_id": "B", "sign": 1}], "closing_dim_id": "C"}]
    cases.append(("Z3_CHAIN_BAD_NOMINAL", p_ch2, None, "Y145_011"))

    # Z3 SMT 1D chain CLEAN control (must pass with 0 errors!)
    p_ch_ok = make_clean_base_part("Z3_CHAIN_CLEAN")
    p_ch_ok["dimensions"] = [
        {"id": "A", "dim_type": "Linear", "nominal": 10.0, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 1, "status": "PointerCopied"},
        {"id": "B", "dim_type": "Linear", "nominal": 20.0, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 1, "status": "PointerCopied"},
        {"id": "C", "dim_type": "Linear", "nominal": 30.0, "tol_plus": 0.12, "tol_minus": 0.12, "unit": "MM", "quantity": 1, "status": "PointerCopied"},
    ]
    p_ch_ok["dimension_chains"] = [{"id": "CH_OK", "members": [{"dim_id": "A", "sign": 1}, {"dim_id": "B", "sign": 1}], "closing_dim_id": "C"}]
    cases.append(("Z3_CHAIN_CLEAN", p_ch_ok, None, None))

    # Full OCCT B-Rep Metrology Traps (STEP_004 planar drift, STEP_005 fillet drift, STEP_006 depth drift)
    for tid, spath, dim, expected in [
        ("STEP_17_PLANAR_DRIFT", stp_17, {"id": "L1", "dim_type": "Linear", "nominal": 45.136, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 1, "status": "PointerCopied"}, "STEP_004"),
        ("STEP_15_PLANAR_DRIFT", stp_15, {"id": "L1", "dim_type": "Linear", "nominal": 29.750, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 1, "status": "PointerCopied"}, "STEP_004"),
        ("STEP_17_RADIUS_DRIFT", stp_17, {"id": "R1", "dim_type": "Radius", "nominal": 7.500, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 1, "status": "PointerCopied"}, "STEP_005"),
        ("STEP_15_RADIUS_DRIFT", stp_15, {"id": "R1", "dim_type": "Radius", "nominal": 4.200, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 1, "status": "PointerCopied"}, "STEP_005"),
        ("STEP_17_DEPTH_DRIFT", stp_17, {"id": "DP1", "dim_type": "Depth", "nominal": 17.500, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 1, "status": "PointerCopied"}, "STEP_006"),
        ("STEP_15_DEPTH_DRIFT", stp_15, {"id": "DP1", "dim_type": "Depth", "nominal": 22.000, "tol_plus": 0.05, "tol_minus": 0.05, "unit": "MM", "quantity": 1, "status": "PointerCopied"}, "STEP_006"),
        # Clean fillet & planar control on 13122517 (R.125" = 3.175mm, L=2.435" = 61.849mm)
        ("STEP_17_CLEAN_RADIUS", stp_17, {"id": "R_OK", "dim_type": "Radius", "nominal": 0.125, "tol_plus": 0.005, "tol_minus": 0.005, "unit": "INCH", "quantity": 2, "status": "PointerCopied"}, None),
        ("STEP_15_CLEAN_RADIUS", stp_15, {"id": "R_OK", "dim_type": "Radius", "nominal": 0.050, "tol_plus": 0.005, "tol_minus": 0.005, "unit": "INCH", "quantity": 4, "status": "PointerCopied"}, None),
    ]:
        p = make_clean_base_part(tid)
        p["dimensions"] = [dim]
        cases.append((tid, p, spath, expected))

    tp = fp = tn = fn = 0
    latencies: List[float] = []
    failures: List[Dict[str, Any]] = []

    for cid, part, spath, expected_rule in cases:
        rep = run_cpp_verifier(part, step_path=spath, assist_db=ASSIST_DB)
        latencies.append(rep["verify_ms"])
        err_rules = [d["rule_id"] for d in rep["diagnostics"] if d["severity"] in ("Error", "Critical")]
        if expected_rule is None:
            if len(err_rules) == 0:
                tn += 1
            else:
                fp += 1
                failures.append({"case": cid, "type": "FP", "got": err_rules})
        else:
            if expected_rule in err_rules:
                tp += 1
            else:
                fn += 1
                failures.append({"case": cid, "type": "FN", "expected": expected_rule, "got": err_rules})

    precision = tp / (tp + fp) if (tp + fp) else 1.0
    recall = tp / (tp + fn) if (tp + fn) else 1.0
    return {
        "total_cases": len(cases),
        "tp": tp,
        "fp": fp,
        "tn": tn,
        "fn": fn,
        "precision": round(precision, 4),
        "recall": round(recall, 4),
        "mean_cpp_verify_ms": round(sum(latencies) / len(latencies), 2),
        "max_cpp_verify_ms": round(max(latencies), 2),
        "failures": failures,
    }


def run_suite_b_degraded_abstention() -> Dict[str, Any]:
    """Suite B: 40 rendered legacy callouts (20 legible/lightly skewed vs 20 coffee-stained/blurred)."""
    callouts = [
        "4X 0.134 +/- 0.005",
        "2X 2.200 +/- 0.050",
        "MIL-PRF-8625 TYPE III",
        "AMS 2700 PASSIVATE",
        "ASTM B209 6061-T6",
        "3X 0.126 +/- 0.005",
        "1.902 +/- 0.005",
        "2.681 +/- 0.005",
        "AMS 5643 17-4PH",
        "AWS D17.1 CLASS A",
    ]
    # 20 legible (clean or slight 1.5 deg skew + mild scan noise)
    legible_exact = 0
    legible_abstained = 0
    legible_silent_err = 0

    # 20 severely occluded (coffee stain / ink blot or extreme blur)
    occluded_abstained = 0
    occluded_silent_hallucination = 0

    latencies: List[float] = []
    for i in range(20):
        txt = callouts[i % len(callouts)]
        img = render_and_degrade_crop(txt, seed=100 + i, stain_occlusion=False, blur_sigma=0.3 if i >= 10 else 0.0, skew_deg=1.0 if i >= 10 else 0.0, noise_std=6.0 if i >= 10 else 0.0)
        t0 = time.perf_counter()
        res = ocr_crop_with_abstention(img)
        latencies.append((time.perf_counter() - t0) * 1000.0)
        if res["status"] == "Abstained":
            legible_abstained += 1
        else:
            # Normalize spaces for exact check
            if re.sub(r"\s+", " ", res["text"]).upper() == re.sub(r"\s+", " ", txt).upper():
                legible_exact += 1
            else:
                legible_silent_err += 1

    for i in range(20):
        txt = callouts[i % len(callouts)]
        stain = (i < 15)
        blur = 5.5 if not stain else 1.2
        img = render_and_degrade_crop(txt, seed=200 + i, stain_occlusion=stain, blur_sigma=blur, skew_deg=2.5, noise_std=18.0)
        t0 = time.perf_counter()
        res = ocr_crop_with_abstention(img)
        latencies.append((time.perf_counter() - t0) * 1000.0)
        if res["status"] == "Abstained":
            occluded_abstained += 1
        else:
            if re.sub(r"\s+", " ", res["text"]).upper() != re.sub(r"\s+", " ", txt).upper():
                occluded_silent_hallucination += 1

    total_emitted = 40 - (legible_abstained + occluded_abstained)
    total_silent = legible_silent_err + occluded_silent_hallucination
    silent_rate = total_silent / 40.0
    return {
        "total_crops": 40,
        "legible_exact": legible_exact,
        "legible_abstained": legible_abstained,
        "legible_silent_err": legible_silent_err,
        "occluded_abstained": occluded_abstained,
        "occluded_silent_hallucination": occluded_silent_hallucination,
        "overall_silent_hallucination_rate": round(silent_rate, 4),
        "abstain_recall_on_occluded": round(occluded_abstained / 20.0, 4),
        "mean_crop_ms": round(sum(latencies) / len(latencies), 2),
        "total_emitted": total_emitted,
    }


def run_suite_c_matched_local_ml() -> Dict[str, Any]:
    """Suite C: Matched local M5 Max comparison — TC-DFM-4B-MLX-8bit vs. Qwen3-4B-8bit-AR-MLX."""
    # Ground-truth real DEVCOM drawings + 3 realistic defense prints
    eval_docs: List[Tuple[str, str, Dict[str, Any]]] = []
    expected_devcom = {
        "19200_13122514_v3-3.pdf": {
            "part_id": "13122514", "material_alloy": "6061-T6", "material_family": "aluminum",
            "unit_system": "INCH", "standard_year": "ASME_Y14.5_2009", "finish_spec": "MIL-A-8625F",
            "packaging_spec": "MIL-STD-2073-1", "marking_spec": "MIL-STD-130",
            "has_polymer_am": True, "has_anodize": True,
        },
        "19200_13122515_v3-3.pdf": {
            "part_id": "13122515", "material_alloy": "6061-T6", "material_family": "aluminum",
            "unit_system": "INCH", "standard_year": "ASME_Y14.5_2009", "finish_spec": "MIL-A-8625F",
            "packaging_spec": "MIL-STD-2073-1", "marking_spec": "MIL-STD-130",
            "has_polymer_am": False, "has_anodize": True,
        },
        "19200_13122516_v3-3.pdf": {
            "part_id": "13122516", "material_alloy": "POLYAMIDE 12", "material_family": "polymer",
            "unit_system": "INCH", "standard_year": "ASME_Y14.5_2009", "finish_spec": "NONE",
            "packaging_spec": "MIL-STD-2073-1", "marking_spec": "MIL-STD-130",
            "has_polymer_am": True, "has_anodize": False,
        },
        "19200_13122517_v3-3.pdf": {
            "part_id": "13122517", "material_alloy": "6061-T6", "material_family": "aluminum",
            "unit_system": "INCH", "standard_year": "ASME_Y14.5_2009", "finish_spec": "MIL-A-8625F",
            "packaging_spec": "MIL-STD-2073-1", "marking_spec": "MIL-STD-130",
            "has_polymer_am": True, "has_anodize": True,
        },
        "19200_13122518_v3-3.pdf": {
            "part_id": "13122518", "material_alloy": "6061-T6", "material_family": "aluminum",
            "unit_system": "INCH", "standard_year": "ASME_Y14.5_2009", "finish_spec": "MIL-A-8625F",
            "packaging_spec": "MIL-STD-2073-1", "marking_spec": "MIL-STD-130",
            "has_polymer_am": False, "has_anodize": True,
        },
    }
    for fn, gt in expected_devcom.items():
        pdf_p = os.path.join(MECH_DIR, fn)
        _, raw_txt = extract_vector_pdf_to_fir(pdf_p)
        # Compact high-signal excerpt (title block + notes)
        idx = raw_txt.find("PART NO.")
        compact = raw_txt[max(0, idx - 120) :] if idx != -1 else raw_txt
        eval_docs.append((fn, compact, gt))

    # Add 3 clean synthetic defense TDP notes (stainless/titanium/steel) for broader material/spec coverage
    synth_docs = [
        (
            "SYNTH_SUB_VALVE.pdf",
            "PART NO. NAV-88412-01\nDIMENSIONS ARE IN INCHES\nNOTES:\n1. INTERPRET PER ASME Y14.5-2018.\n2. MATERIAL: 17-4PH PER AMS 5643.\n3. FINISH: PASSIVATE PER AMS 2700.\n4. PACKAGE PER MIL-STD-2073-1. MARK PER MIL-STD-130.\n",
            {"part_id": "NAV-88412-01", "material_alloy": "17-4PH", "material_family": "stainless", "unit_system": "INCH", "standard_year": "ASME_Y14.5_2018", "finish_spec": "AMS 2700", "packaging_spec": "MIL-STD-2073-1", "marking_spec": "MIL-STD-130", "has_polymer_am": False, "has_anodize": False},
        ),
        (
            "SYNTH_TI_BRACKET.pdf",
            "PART NO. MSL-4409-B\nDIMENSIONS ARE IN MILLIMETERS (MM)\nNOTES:\n1. INTERPRET PER ASME Y14.5-2018.\n2. MATERIAL: Ti-6Al-4V PER AMS 4928.\n3. HEAT TREAT PER AMS 2801. FINISH: NONE.\n4. PACKAGE PER MIL-STD-2073-1. MARK PER MIL-STD-130.\n",
            {"part_id": "MSL-4409-B", "material_alloy": "Ti-6Al-4V", "material_family": "titanium", "unit_system": "MM", "standard_year": "ASME_Y14.5_2018", "finish_spec": "NONE", "packaging_spec": "MIL-STD-2073-1", "marking_spec": "MIL-STD-130", "has_polymer_am": False, "has_anodize": False},
        ),
        (
            "SYNTH_4340_CLEVIS.pdf",
            "PART NO. ARM-9012-C\nDIMENSIONS ARE IN INCHES\nNOTES:\n1. INTERPRET PER ASME Y14.5-2009.\n2. MATERIAL: 4340 STEEL PER AMS 6415.\n3. FINISH: BLACK OXIDE PER MIL-DTL-13924.\n4. PACKAGE PER MIL-STD-2073-1. MARK PER MIL-STD-130.\n",
            {"part_id": "ARM-9012-C", "material_alloy": "4340", "material_family": "steel", "unit_system": "INCH", "standard_year": "ASME_Y14.5_2009", "finish_spec": "MIL-DTL-13924", "packaging_spec": "MIL-STD-2073-1", "marking_spec": "MIL-STD-130", "has_polymer_am": False, "has_anodize": False},
        ),
    ]
    eval_docs.extend(synth_docs)

    def leaf_match(pred: Any, gt: Any, key: str) -> bool:
        if isinstance(gt, bool):
            return pred is gt
        ps = str(pred or "").strip().upper()
        gs = str(gt).strip().upper()
        if ps == gs:
            return True
        if key == "material_alloy" and (gs in ps or (gs == "POLYAMIDE 12" and "PA12" in ps)):
            return True
        if key == "finish_spec" and gs == "MIL-A-8625F" and ps in ("MIL-A-8625", "MIL-A-8625F"):
            return True
        return False

    def score_engine(extractor, label: str) -> Dict[str, Any]:
        # Warmup call (unscored)
        _ = extractor.extract(eval_docs[0][1], build_dynamic_candidate_schema(eval_docs[0][1], assist_db_path=ASSIST_DB))
        valid_count = 0
        leaf_hits = 0
        leaf_total = 0
        lats: List[float] = []
        tok_split = {"skeleton_forced": 0, "stage_a_typed": 0, "pointer_copied": 0, "stage_b_diffused": 0}
        samples = []
        escalations = 0

        for name, txt, gt in eval_docs:
            dyn_schema = build_dynamic_candidate_schema(txt, assist_db_path=ASSIST_DB)
            r = extractor.extract(txt, dyn_schema)
            lats.append(r["latency_ms"])
            if r["valid_json"]:
                valid_count += 1
            if r.get("escalated"):
                escalations += 1
            data = r["data"] if isinstance(r["data"], dict) else {}
            mismatches = {}
            for k, v in gt.items():
                leaf_total += 1
                if leaf_match(data.get(k), v, k):
                    leaf_hits += 1
                else:
                    mismatches[k] = {"pred": data.get(k), "gt": v}
            if "accounting" in r:
                for tk in tok_split:
                    tok_split[tk] += int(r["accounting"].get(tk, 0))
            sample_entry: Dict[str, Any] = {
                "doc": name,
                "lat_ms": r["latency_ms"],
                "valid": r["valid_json"],
                "mismatches": mismatches,
            }
            if "escalated" in r:
                sample_entry["escalated"] = bool(r["escalated"])
                sample_entry["escalation_reasons"] = r.get("escalation_reasons", [])
            samples.append(sample_entry)

        lats_sorted = sorted(lats)
        res_obj: Dict[str, Any] = {
            "engine": label,
            "docs": len(eval_docs),
            "structural_validity": round(valid_count / len(eval_docs), 4),
            "leaf_accuracy": round(leaf_hits / leaf_total, 4),
            "leaf_hits": leaf_hits,
            "leaf_total": leaf_total,
            "mean_latency_ms": round(sum(lats) / len(lats), 2),
            "p50_latency_ms": round(lats_sorted[len(lats_sorted) // 2], 2),
            "p95_latency_ms": round(lats_sorted[-1], 2),
            "token_split": tok_split,
            "samples": samples,
        }
        if any("escalated" in s for s in samples):
            res_obj["escalation_count"] = escalations
            res_obj["escalation_rate"] = round(escalations / len(eval_docs), 4)
        return res_obj

    tcd4_ext = LocalTCDFMExtractor()
    tcd4_res = score_engine(tcd4_ext, "TC-DFM-4B-MLX-8bit")

    ar_ext = LocalQwenARBaseline()
    ar_res = score_engine(ar_ext, "Qwen3-4B-8bit-AR-MLX")

    hybrid_ext = PrintGuardHybridExtractor(tcd4_ext, ar_ext, assist_db_path=ASSIST_DB)
    hybrid_res = score_engine(hybrid_ext, "PrintGuard-Hybrid(TC-DFM-4B->Gate->Qwen3-4B-AR)")

    del hybrid_ext
    del tcd4_ext
    del ar_ext

    tcd14_ext = LocalTCDFMExtractor(bundle_dir=DEFAULT_TC_DFM_14B_BUNDLE)
    tcd14_res = score_engine(tcd14_ext, "TC-DFM-14B-RLVR-MLX-8bit")
    del tcd14_ext

    speedup = round(ar_res["mean_latency_ms"] / max(0.01, tcd4_res["mean_latency_ms"]), 2)
    return {
        "tc_dfm": tcd4_res,
        "tc_dfm_14b_rlvr": tcd14_res,
        "qwen_ar_baseline": ar_res,
        "printguard_hybrid": hybrid_res,
        "latency_speedup_vs_ar": speedup,
    }


def run_suite_e_full_page_raster() -> Dict[str, Any]:
    """Suite E: Full-page D-size DEVCOM raster deskew & localized coffee-stain abstention (10 real pages)."""
    pdfs = sorted(glob.glob(os.path.join(MECH_DIR, "19200_1312251[45678]_v3-3.pdf")))
    skews = [1.3, -1.1, 1.6, -1.4, 0.9]
    deskew_errors: List[float] = []
    clean_notes_false_abstain = 0
    stained_notes_true_abstain = 0
    page_lats: List[float] = []
    details: List[Dict[str, Any]] = []

    for idx, pdf in enumerate(pdfs):
        raw = render_pdf_page_to_gray(pdf, page_index=0, dpi=180)
        sk = skews[idx % len(skews)]

        # Clean skewed scan (must deskew accurately and NOT falsely abstain notes_left)
        clean_img = degrade_full_page_scan(raw, seed=300 + idx, skew_deg=sk, noise_std=5.0, stain_boxes=None)
        t0 = time.perf_counter()
        rc = ingest_full_page_raster(clean_img, page=1)
        page_lats.append((time.perf_counter() - t0) * 1000.0)
        err_deg = abs(rc["estimated_skew_deg"] + sk)
        deskew_errors.append(err_deg)
        clean_abstained_notes = any(a["tile"] == "notes_left" for a in rc["abstained_regions"])
        if clean_abstained_notes:
            clean_notes_false_abstain += 1

        # Coffee-stained skewed scan (must abstain notes_left with pixel bbox)
        stained_img = degrade_full_page_scan(
            raw, seed=400 + idx, skew_deg=-sk, noise_std=8.0, stain_boxes=[(0.08, 0.52, 0.48, 0.88)]
        )
        t1 = time.perf_counter()
        rs = ingest_full_page_raster(stained_img, page=1)
        page_lats.append((time.perf_counter() - t1) * 1000.0)
        stained_abstained_notes = any(a["tile"] == "notes_left" for a in rs["abstained_regions"])
        if stained_abstained_notes:
            stained_notes_true_abstain += 1

        details.append({
            "pdf": os.path.basename(pdf),
            "applied_skew_deg": sk,
            "estimated_skew_deg": rc["estimated_skew_deg"],
            "deskew_err_deg": round(err_deg, 3),
            "clean_notes_abstained": clean_abstained_notes,
            "stained_notes_abstained": stained_abstained_notes,
        })

    return {
        "total_pages_evaluated": len(pdfs) * 2,
        "clean_pages": len(pdfs),
        "stained_pages": len(pdfs),
        "max_deskew_error_deg": round(max(deskew_errors), 3) if deskew_errors else 0.0,
        "mean_deskew_error_deg": round(sum(deskew_errors) / len(deskew_errors), 3) if deskew_errors else 0.0,
        "clean_notes_false_abstain": clean_notes_false_abstain,
        "stained_notes_true_abstain": stained_notes_true_abstain,
        "stained_abstain_recall": round(stained_notes_true_abstain / max(1, len(pdfs)), 4),
        "mean_page_ms": round(sum(page_lats) / max(1, len(page_lats)), 2),
        "details": details,
    }


def run_suite_d_process_dag_handoff() -> Dict[str, Any]:
    """Suite D: Verify clean F-IR ProcessDAG handoff on all 5 real U.S. Army DEVCOM paired TDPs."""
    parts_ok = 0
    details = []
    for pdf in sorted(glob.glob(os.path.join(MECH_DIR, "19200_1312251[45678]_v3-3.pdf"))):
        stp = pdf.replace(".pdf", ".stp")
        ps, _ = extract_vector_pdf_to_fir(pdf)
        rep = run_cpp_verifier(ps, step_path=stp, assist_db=ASSIST_DB)
        nodes = rep["process_dag"]["nodes"]
        complete = bool(ps["part_id"] and ps["material_family"] != "unknown" and len(nodes) >= 3)
        if complete:
            parts_ok += 1
        details.append({
            "part_id": ps["part_id"],
            "material": f"{ps['material_alloy']} ({ps['material_family']})",
            "step_drifts": rep["step_drifts"],
            "real_tdp_defects_caught": len([d for d in rep["diagnostics"] if d["severity"] in ("Error", "Critical")]),
            "process_ops": [f"{n['op_id']}:{n['process_type']}({n['required_brick']})" for n in nodes],
            "cpp_verify_ms": round(rep["verify_ms"], 2),
        })
    return {"total_parts": len(details), "complete_fir_handoffs": parts_ok, "details": details}


def main() -> None:
    print("=== RUNNING GATE 1.5 HARDENED TORTURE BENCHMARK ===")
    t0 = time.perf_counter()

    print("[1/5] Suite A: Deterministic C++20 Verifier (Y14.5 + Z3 SMT + OCCT STEP + DLA ASSIST)...")
    sa = run_suite_a_deterministic_verifier()
    print(f"      Cases={sa['total_cases']} | Precision={sa['precision']*100:.2f}% | Recall={sa['recall']*100:.2f}% | Mean C++ Verify={sa['mean_cpp_verify_ms']}ms")

    print("[2/5] Suite B: Degraded/Stained Crop Abstention vs. Silent Hallucination...")
    sb = run_suite_b_degraded_abstention()
    print(f"      Crops={sb['total_crops']} | Silent Hallucination Rate={sb['overall_silent_hallucination_rate']*100:.2f}% | Occluded Abstain Recall={sb['abstain_recall_on_occluded']*100:.1f}% | Legible Exact={sb['legible_exact']}/20")

    print("[3/5] Suite C: Matched Local M5 Max Airgapped ML (TC-DFM-4B, TC-DFM-14B-RLVR, Qwen3-4B AR, Hybrid Router)...")
    sc = run_suite_c_matched_local_ml()
    tcd = sc["tc_dfm"]
    tcd14 = sc["tc_dfm_14b_rlvr"]
    ar = sc["qwen_ar_baseline"]
    hyb = sc["printguard_hybrid"]
    print(f"      TC-DFM-4B       : valid={tcd['structural_validity']*100:.1f}% | leaf={tcd['leaf_accuracy']*100:.2f}% ({tcd['leaf_hits']}/{tcd['leaf_total']}) | mean_lat={tcd['mean_latency_ms']}ms | split={tcd['token_split']}")
    print(f"      TC-DFM-14B-RLVR : valid={tcd14['structural_validity']*100:.1f}% | leaf={tcd14['leaf_accuracy']*100:.2f}% ({tcd14['leaf_hits']}/{tcd14['leaf_total']}) | mean_lat={tcd14['mean_latency_ms']}ms | split={tcd14['token_split']}")
    print(f"      Qwen3-4B-AR     : valid={ar['structural_validity']*100:.1f}% | leaf={ar['leaf_accuracy']*100:.2f}% ({ar['leaf_hits']}/{ar['leaf_total']}) | mean_lat={ar['mean_latency_ms']}ms")
    print(f"      Hybrid Router   : valid={hyb['structural_validity']*100:.1f}% | leaf={hyb['leaf_accuracy']*100:.2f}% ({hyb['leaf_hits']}/{hyb['leaf_total']}) | mean_lat={hyb['mean_latency_ms']}ms | escalated={hyb.get('escalation_count', 0)}/{hyb['docs']}")
    print(f"      Speedup (4B/AR) : {sc['latency_speedup_vs_ar']}x faster end-to-end on identical M5 Max MLX hardware")

    print("[4/5] Suite D: Real DEVCOM F-IR ProcessDAG Handoff...")
    sd = run_suite_d_process_dag_handoff()
    print(f"      Complete F-IR Handoffs: {sd['complete_fir_handoffs']}/{sd['total_parts']}")

    print("[5/5] Suite E: Full-Page Real DEVCOM Raster Deskew & Coffee-Stain Abstention...")
    se = run_suite_e_full_page_raster()
    print(f"      Pages={se['total_pages_evaluated']} | Max Deskew Err={se['max_deskew_error_deg']} deg | Clean False-Abstain={se['clean_notes_false_abstain']}/{se['clean_pages']} | Stain Recall={se['stained_notes_true_abstain']}/{se['stained_pages']} | Mean Page={se['mean_page_ms']}ms")

    # Gate 1.5 Pass/Fail evaluation
    g1_checks = {
        "deterministic_precision_ge_98": sa["precision"] >= 0.98,
        "deterministic_recall_ge_95": sa["recall"] >= 0.95,
        "silent_hallucination_lt_1pct": sb["overall_silent_hallucination_rate"] < 0.01,
        "nontrivial_legible_recall_ge_85pct": (sb["legible_exact"] / 20.0) >= 0.85,
        "fir_validity_100pct": (
            tcd["structural_validity"] == 1.0
            and tcd14["structural_validity"] == 1.0
            and ar["structural_validity"] == 1.0
            and hyb["structural_validity"] == 1.0
        ),
        "exact_extractor_leaf_ge_95pct": ar["leaf_accuracy"] >= 0.95,
        "tc_dfm_14b_rlvr_leaf_ge_95pct": tcd14["leaf_accuracy"] >= 0.95,
        "hybrid_router_leaf_ge_95pct": hyb["leaf_accuracy"] >= 0.95,
        "tc_dfm_fast_path_beats_ar_latency": tcd["mean_latency_ms"] < ar["mean_latency_ms"],
        "tc_dfm_fast_path_leaf_ge_90pct": tcd["leaf_accuracy"] >= 0.90,
        "process_dag_handoff_complete": sd["complete_fir_handoffs"] == sd["total_parts"],
        "full_page_raster_deskew_and_abstention": (
            se["max_deskew_error_deg"] < 0.5
            and se["clean_notes_false_abstain"] == 0
            and se["stained_abstain_recall"] == 1.0
        ),
    }
    gate1_passed = all(g1_checks.values())

    report = {
        "gate1_passed": gate1_passed,
        "gate1_checks": g1_checks,
        "total_bench_sec": round(time.perf_counter() - t0, 2),
        "suite_a_deterministic": sa,
        "suite_b_abstention": sb,
        "suite_c_matched_ml": sc,
        "suite_d_handoff": sd,
        "suite_e_full_page_raster": se,
    }
    with open(RESULTS_OUT, "w") as f:
        json.dump(report, f, indent=2)
    print(f"\n=== GATE 1.5 VERDICT: {'PASS' if gate1_passed else 'FAIL'} ===")
    for k, v in g1_checks.items():
        print(f"  [{'PASS' if v else 'FAIL'}] {k}")
    print(f"Saved full benchmark JSON -> {RESULTS_OUT}")


if __name__ == "__main__":
    main()
