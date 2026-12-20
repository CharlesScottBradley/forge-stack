"""Pytest integration suite for hardened PrintGuard Path 1 (vector PDFs, full-page degraded rasters, C++20 CLI)."""

import glob
import json
import os
import sqlite3
import subprocess
import sys
import tempfile

import cv2
import numpy as np

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
sys.path.insert(0, os.path.join(REPO_ROOT, "printguard/python"))

from pdf_ingest import extract_vector_pdf_to_fir, ocr_crop_with_abstention, render_and_degrade_crop
from pipeline import ASSIST_DB, run_cpp_verifier, verify_pdf_and_step
from raster_pipeline import degrade_full_page_scan, ingest_full_page_raster, render_pdf_page_to_gray
from tc_dfm_extractor import check_extraction_consistency
from vlm_gdt_extractor import _check_tile_occlusion, _parse_json_block

PRINTGUARD_BIN = os.path.join(REPO_ROOT, "build/printguard_cli")

MECH_DIR = os.path.join(REPO_ROOT, "data/raw/devcom-supi/sUPI Mechanicals")
NIST_DIR = os.path.join(REPO_ROOT, "data/raw/nist-mbe-pmi")


def test_devcom_real_paired_tdps():
    pdfs = sorted(glob.glob(os.path.join(MECH_DIR, "19200_1312251[45678]_v3-3.pdf")))
    assert len(pdfs) == 5
    for pdf in pdfs:
        stp = pdf.replace(".pdf", ".stp")
        res = verify_pdf_and_step(pdf, stp)
        assert res["step_drifts"] == 0, f"Unexpected STEP drift on {pdf}: {res['diagnostics']}"
        assert len(res["process_dag"]["nodes"]) >= 3
        if "13122516" in pdf:
            rules = [d["rule_id"] for d in res["diagnostics"]]
            assert "Y145_004" in rules  # Real missing Datum C on Picatinny 13122516


def test_crop_abstention_zero_silent_hallucinations():
    clean_img = render_and_degrade_crop("MIL-PRF-8625 TYPE III", seed=1)
    r_clean = ocr_crop_with_abstention(clean_img)
    assert r_clean["status"] == "PointerCopied", f"Unexpected abstain on clean crop: {r_clean}"
    assert r_clean["text"] == "MIL-PRF-8625 TYPE III"

    stained_img = render_and_degrade_crop("MIL-PRF-8625 TYPE III", seed=2, stain_occlusion=True, blur_sigma=1.2)
    r_stain = ocr_crop_with_abstention(stained_img)
    assert r_stain["status"] == "Abstained"
    assert r_stain["crop"]["valid"] is True


def test_full_page_devcom_deskew_and_stain_abstention():
    pdf = os.path.join(MECH_DIR, "19200_13122514_v3-3.pdf")
    raw = render_pdf_page_to_gray(pdf, page_index=0, dpi=180)

    clean = degrade_full_page_scan(raw, seed=7, skew_deg=1.3, noise_std=5.0, stain_boxes=None)
    rc = ingest_full_page_raster(clean)
    assert abs(rc["estimated_skew_deg"] + 1.3) < 0.35
    assert not any(a["tile"] == "notes_left" for a in rc["abstained_regions"])

    stained = degrade_full_page_scan(raw, seed=8, skew_deg=-1.1, noise_std=8.0, stain_boxes=[(0.08, 0.52, 0.48, 0.88)])
    rs = ingest_full_page_raster(stained)
    assert any(a["tile"] == "notes_left" for a in rs["abstained_regions"])


def test_nist_ctc_real_pdfs_verify_cleanly():
    pdfs = sorted(glob.glob(os.path.join(NIST_DIR, "nist_ctc-*.pdf")))
    assert len(pdfs) == 5
    for pdf in pdfs:
        rep = verify_pdf_and_step(pdf, None)
        assert rep["y145_violations"] == 0, f"Unexpected false Y14.5 violation on {pdf}: {rep['diagnostics']}"
        assert rep["verify_ms"] < 200.0
        assert "process_dag" in rep and isinstance(rep["process_dag"]["nodes"], list)


def test_hybrid_consistency_gate():
    clean_text = (
        "PART NO. 13122515\nDIMENSIONS ARE IN INCHES\nNOTES:\n"
        "1. MATERIAL: 6061-T6 PER ASTM B209.\n2. FINISH: ANODIZE PER MIL-PRF-8625.\n"
    )
    good = {
        "part_id": "13122515",
        "material_alloy": "6061-T6",
        "material_family": "aluminum",
        "unit_system": "INCH",
        "finish_spec": "MIL-PRF-8625",
        "has_anodize": True,
    }
    assert check_extraction_consistency(good, clean_text, ASSIST_DB) == []

    bad = dict(good, unit_system="MM", material_family="nickel", has_anodize=False)
    reasons = check_extraction_consistency(bad, clean_text, ASSIST_DB)
    assert any("unit_conflict" in r for r in reasons)
    assert any("finish_anodize_conflict" in r for r in reasons)
    assert any("alloy_family_conflict" in r for r in reasons)
    assert any("assist_material_conflict" in r for r in reasons)


def test_assist_db_scale_and_integrity():
    conn = sqlite3.connect(ASSIST_DB)
    try:
        assert conn.execute("PRAGMA integrity_check").fetchone()[0] == "ok"
        total = conn.execute("SELECT COUNT(*) FROM specs").fetchone()[0]
        assert total >= 1000, f"Expected >= 1,000 specs in ASSIST DB, found {total}"
        row = conn.execute(
            "SELECT status, superseded_by FROM specs WHERE UPPER(canonical_code) = 'MIL-A-8625'"
        ).fetchone()
        assert row is not None
        assert row[0] == "SUPERSEDED"
        assert "MIL-PRF-8625" in row[1]
    finally:
        conn.close()


def test_ap242_semantic_pmi_cli_inspection():
    stp = os.path.join(NIST_DIR, "nist_pmi_step/NIST-PMI-STEP-Files/nist_ctc_01_asme1_ap242-e1.stp")
    assert os.path.exists(stp)
    out = subprocess.check_output([PRINTGUARD_BIN, "--inspect-step", stp], text=True)
    data = json.loads(out)
    assert data["loaded"] is True
    pmi = data["pmi"]
    assert pmi["schema_name"] == "AP242"
    assert len(pmi["semantic_gdt"]) >= 6
    assert set(["A", "B", "C"]).issubset(set(pmi["embedded_datum_labels"]))


def test_weld_and_bom_cli_verification():
    spec = {
        "part_id": "TRAP-WELD-BOM",
        "title": "TEST BRACKET",
        "material_alloy": "7075-T6",
        "material_family": "aluminum",
        "material_spec": "AMS 4078",
        "process_family": "CNC_MACHINING",
        "unit_system": "MM",
        "defined_datums": ["A"],
        "weld_callouts": [
            {
                "id": "W1",
                "weld_type": "Fillet",
                "process": "GTAW",
                "size_mm": 3.0,
                "filler_alloy": "ER308L",
                "governing_spec": "",
                "source_text": "3MM FILLET WELD GTAW ER308L",
            }
        ],
        "bom_items": [
            {"find_no": 1, "part_number": "TRAP-WELD-BOM", "nomenclature": "BASE", "material": "304 STAINLESS", "quantity": 1},
            {"find_no": 1, "part_number": "13122515", "nomenclature": "COVER", "material": "7075-T6", "quantity": 2},
        ],
    }
    with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as tf:
        json.dump(spec, tf)
        path = tf.name
    try:
        out = subprocess.check_output(
            [PRINTGUARD_BIN, "--part-json", path, "--assist-db", ASSIST_DB],
            text=True,
        )
        rep = json.loads(out)
        rules = {d["rule_id"] for d in rep["diagnostics"]}
        assert "WELD_001" in rules
        assert "WELD_002" in rules
        assert "BOM_001" in rules
        assert "BOM_002" in rules
        assert rep["weld_violations"] >= 2
        assert rep["bom_violations"] >= 2
    finally:
        os.unlink(path)


def test_vlm_tile_occlusion_and_json_parser():
    clean = np.full((300, 300), 255, dtype=np.uint8)
    cv2.putText(clean, "DATUM A 0.05", (20, 150), cv2.FONT_HERSHEY_SIMPLEX, 0.9, 0, 2)
    occluded, reasons = _check_tile_occlusion(clean)
    assert occluded is False and reasons == []

    stained = clean.copy()
    cv2.circle(stained, (150, 150), 90, 20, -1)
    occluded_s, reasons_s = _check_tile_occlusion(stained)
    assert occluded_s is True
    assert any("solid_ink_blot" in r for r in reasons_s)

    parsed, ok = _parse_json_block('<think>checking</think>\n```json\n{"defined_datums": ["A", "B"]}\n```')
    assert ok is True
    assert parsed["defined_datums"] == ["A", "B"]


def test_b3_assembly_step_cli_reconciliation():
    as1_stp = os.path.join(NIST_DIR, "as1-oc-214/as1-oc-214.stp")
    assert os.path.exists(as1_stp)
    clean_asm = {
        "part_id": "AS1-CLI-CLEAN",
        "bom_items": [
            {"find_no": 1, "part_number": "plate", "nomenclature": "plate", "quantity": 1},
            {"find_no": 2, "part_number": "rod", "nomenclature": "rod", "quantity": 1},
            {"find_no": 3, "part_number": "l-bracket", "nomenclature": "l-bracket", "quantity": 2},
            {"find_no": 4, "part_number": "bolt", "nomenclature": "bolt", "quantity": 6},
            {"find_no": 5, "part_number": "nut", "nomenclature": "nut", "quantity": 8},
        ],
    }
    rep_ok = run_cpp_verifier(clean_asm, step_path=as1_stp, assist_db=ASSIST_DB)
    assert rep_ok["assembly_violations"] == 0

    bad_asm = dict(clean_asm)
    bad_asm["bom_items"] = [
        {"find_no": 1, "part_number": "plate", "nomenclature": "plate", "quantity": 1},
        {"find_no": 2, "part_number": "nut", "nomenclature": "nut", "quantity": 3},
        {"find_no": 3, "part_number": "phantom-gasket", "nomenclature": "gasket", "quantity": 1},
    ]
    rep_bad = run_cpp_verifier(bad_asm, step_path=as1_stp, assist_db=ASSIST_DB)
    rules = {d["rule_id"] for d in rep_bad["diagnostics"]}
    assert "ASM_001" in rules and "ASM_002" in rules
    assert rep_bad["assembly_violations"] >= 2


def test_b4_custom_overlay_and_shop_rules_cli():
    overlay = os.path.join(REPO_ROOT, "data/examples/aerospace_shop_overlay.json")
    shop_rules = os.path.join(REPO_ROOT, "data/examples/aerospace_shop_rules.json")
    part = {
        "part_id": "B4-CLI-TEST",
        "material_alloy": "AZ31B",
        "material_family": "magnesium",
        "bbox_mm": {"dx_mm": 620.0, "dy_mm": 200.0, "dz_mm": 100.0, "valid": True},
        "dimensions": [
            {"id": "R1", "dim_type": "Radius", "nominal": 0.5, "tol_plus": 0.01, "tol_minus": 0.01, "unit": "MM"}
        ],
        "mil_specs": [
            {"id": "S1", "raw_code": "MIL-A-8625F", "canonical_code": "MIL-A-8625F", "status": "PointerCopied"},
            {"id": "S2", "raw_code": "EX-PRIME-PASSIVATE-OLD", "canonical_code": "EX-PRIME-PASSIVATE-OLD", "status": "PointerCopied"},
        ],
    }
    rep = run_cpp_verifier(part, assist_db=ASSIST_DB, custom_specs_path=overlay, shop_rules_path=shop_rules)
    rules = {d["rule_id"] for d in rep["diagnostics"]}
    assert {"SHOP_001", "SHOP_002", "SHOP_003", "SHOP_004", "SPEC_001"}.issubset(rules)
    # MIL-A-8625F was waived ACTIVE by aerospace_shop_overlay.json (only EX-PRIME-PASSIVATE-OLD should trigger SPEC_001)
    spec001_msgs = [d["message"] for d in rep["diagnostics"] if d["rule_id"] == "SPEC_001"]
    assert len(spec001_msgs) == 1 and "EX-PRIME-PASSIVATE-OLD" in spec001_msgs[0]


def test_v31_navy_subsafe_curated_specs_and_overlay():
    """Verify curated public Navy/SUBSAFE specs in ASSIST DB and navy_subsafe_overlay.json via CLI."""
    navy_overlay = os.path.join(REPO_ROOT, "data/examples/navy_subsafe_overlay.json")
    assert os.path.exists(navy_overlay)

    # Check curated Navy/SUBSAFE entries directly in assist_specs.db
    conn = sqlite3.connect(ASSIST_DB)
    try:
        for code in [
            "NAVSEA S9074-AQ-GIB-010/248",
            "NAVSEA S9074-AR-GIB-010/278",
            "NAVSEA T9074-AS-GIB-010/271",
            "MIL-STD-271",
            "MIL-STD-2035",
            "MIL-STD-2132",
            "MIL-S-1222",
            "MIL-STD-1689",
            "NAVSEA 0900-LP-003-8000",
        ]:
            row = conn.execute(
                "SELECT status, superseded_by, allowed_materials, process_type, nadcap_required "
                "FROM specs WHERE UPPER(canonical_code) = ?",
                (code.upper(),),
            ).fetchone()
            assert row is not None, f"Missing curated Navy spec: {code}"
            if code == "MIL-STD-271":
                assert row[0] == "SUPERSEDED" and "271" in row[1]
            else:
                assert row[0] == "ACTIVE"
    finally:
        conn.close()

    # Run PrintGuard CLI with Navy/SUBSAFE overlay: MIL-STD-271 -> SPEC_001, EX-SUBSAFE-CASTING-RT on aluminum -> SPEC_002
    part = {
        "part_id": "NAVY-SUBSAFE-TEST",
        "material_alloy": "6061-T6",
        "material_family": "aluminum",
        "mil_specs": [
            {"id": "N1", "raw_code": "MIL-STD-271", "canonical_code": "MIL-STD-271", "status": "PointerCopied"},
            {"id": "N2", "raw_code": "EX-SUBSAFE-CASTING-RT", "canonical_code": "EX-SUBSAFE-CASTING-RT", "status": "PointerCopied"},
        ],
    }
    rep = run_cpp_verifier(part, assist_db=ASSIST_DB, custom_specs_path=navy_overlay)
    rules = {d["rule_id"] for d in rep["diagnostics"]}
    assert "SPEC_001" in rules  # MIL-STD-271 superseded by NAVSEA T9074-AS-GIB-010/271
    assert "SPEC_002" in rules  # EX-SUBSAFE-CASTING-RT restricts to steel/stainless/nickel/copper, not aluminum
