"""Pytest integration suite for hardened PrintGuard Path 1 (vector PDFs, full-page degraded rasters, C++20 CLI)."""

import glob
import os
import sys

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
sys.path.insert(0, os.path.join(REPO_ROOT, "printguard/python"))

from pdf_ingest import extract_vector_pdf_to_fir, ocr_crop_with_abstention, render_and_degrade_crop
from pipeline import ASSIST_DB, verify_pdf_and_step
from raster_pipeline import degrade_full_page_scan, ingest_full_page_raster, render_pdf_page_to_gray
from tc_dfm_extractor import check_extraction_consistency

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
    assert r_clean["status"] == "PointerCopied"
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
