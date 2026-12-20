"""Pytest suite for PrintGuard v3 B1 (zero-leakage GD&T ROI detector) & B2 (airgapped multi-backend VLM)."""

import json
import os
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import cv2
import numpy as np
import pymupdf as fitz
import pytest

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
sys.path.insert(0, os.path.join(REPO_ROOT, "printguard/python"))

from gdt_roi_detector import (
    SyntheticFCFClassifier,
    detect_gdt_rois_on_gray,
    render_400dpi_roi_crops,
)
from pipeline import ASSIST_DB
from vlm_backends import AirgapViolationError, create_vlm_backend, validate_airgapped_endpoint
from vlm_gdt_extractor import LocalVLMExtractor, verify_and_filter_vlm_spec

NIST_DIR = os.path.join(REPO_ROOT, "data/raw/nist-mbe-pmi")


def test_b1_zero_leakage_roi_detector_on_ctc02_isometric():
    clf = SyntheticFCFClassifier.load_or_train()
    pdf = os.path.join(NIST_DIR, "nist_ctc-02.pdf")
    doc = fitz.open(pdf)
    pix = doc[2].get_pixmap(matrix=fitz.Matrix(300 / 72.0, 300 / 72.0))
    arr = np.frombuffer(pix.samples, dtype=np.uint8).reshape(pix.height, pix.width, pix.n)
    bgr = cv2.cvtColor(arr, cv2.COLOR_RGBA2BGR if pix.n == 4 else cv2.COLOR_RGB2BGR)
    gray = cv2.cvtColor(bgr, cv2.COLOR_BGR2GRAY)
    doc.close()

    rois = detect_gdt_rois_on_gray(gray, page_index=2, classifier=clf)
    assert len(rois) >= 7, f"Expected >= 7 FCF clusters on dense isometric CTC-02 p3, got {len(rois)}"
    # Must detect both -30 deg and +30 deg isometric orientations
    has_neg = any(r.angle_deg < -15.0 for r in rois)
    has_pos = any(r.angle_deg > 15.0 for r in rois)
    assert has_neg and has_pos

    out_dir = os.path.join(REPO_ROOT, "data/cache/test_b1_crops")
    saved = render_400dpi_roi_crops(pdf, 2, rois[:2], out_dir, "test_ctc02", dpi=400)
    assert len(saved) == 2
    for _roi, path, _box in saved:
        assert os.path.exists(path)
        im = cv2.imread(path)
        assert im is not None and im.shape[0] > 80 and im.shape[1] > 80


def test_b2_airgap_endpoint_guardrail():
    # Permitted loopback endpoints
    assert validate_airgapped_endpoint("http://127.0.0.1:8080/v1")
    assert validate_airgapped_endpoint("http://localhost:8000/v1/chat/completions")
    assert validate_airgapped_endpoint("http://[::1]:11434/v1")

    # Public cloud APIs MUST be unconditionally blocked even with allow_lan=True
    for bad in [
        "https://api.openai.com/v1/chat/completions",
        "https://api.anthropic.com/v1/messages",
        "https://generativelanguage.googleapis.com/v1beta/models",
        "http://8.8.8.8:8000/v1",
    ]:
        with pytest.raises(AirgapViolationError):
            validate_airgapped_endpoint(bad, allow_lan=False)
        with pytest.raises(AirgapViolationError):
            validate_airgapped_endpoint(bad, allow_lan=True)

    # Private RFC-1918 LAN server blocked by default, permitted ONLY with allow_lan=True
    with pytest.raises(AirgapViolationError):
        validate_airgapped_endpoint("http://192.168.10.42:8000/v1", allow_lan=False)
    assert validate_airgapped_endpoint("http://192.168.10.42:8000/v1", allow_lan=True)


def test_b2_openai_compat_local_server_parity_and_quarantine():
    """Spin up an ephemeral local 127.0.0.1 OpenAI-compatible vision server and verify end-to-end extraction & quarantine."""
    received_requests = []

    class MockVisionHandler(BaseHTTPRequestHandler):
        def do_POST(self):
            length = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(length)
            body = json.loads(raw.decode("utf-8"))
            received_requests.append(body)
            # Return 1 valid AP242 frame (Flatness 0.2) + 1 hallucinated frame (ProfileOfLine 0.99 A)
            canned = {
                "unit_system": "MM",
                "defined_datums": ["A", "B", "C"],
                "gdt_frames": [
                    {
                        "characteristic": "Flatness",
                        "tolerance_val": 0.2,
                        "diameter_zone": False,
                        "material_condition": "RFS",
                        "datums": [],
                        "source_text": "FLATNESS 0.2",
                    },
                    {
                        "characteristic": "ProfileOfLine",
                        "tolerance_val": 0.99,
                        "diameter_zone": False,
                        "material_condition": "RFS",
                        "datums": ["A"],
                        "source_text": "HALLUCINATED 0.99 A",
                    },
                ],
                "dimensions": [],
                "weld_callouts": [],
                "bom_items": [],
            }
            resp = {
                "id": "chatcmpl-local-test",
                "choices": [{"index": 0, "message": {"role": "assistant", "content": json.dumps(canned)}}],
            }
            encoded = json.dumps(resp).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(encoded)))
            self.end_headers()
            self.wfile.write(encoded)

        def log_message(self, format, *args):
            pass

    server = ThreadingHTTPServer(("127.0.0.1", 0), MockVisionHandler)
    port = server.server_address[1]
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()

    try:
        endpoint = f"http://127.0.0.1:{port}/v1"
        ext = LocalVLMExtractor(backend="vllm", model_id="Qwen/Qwen3-VL-8B-Instruct", endpoint_url=endpoint)
        assert ext.backend_name == "vllm"

        pdf = os.path.join(NIST_DIR, "nist_ctc-01.pdf")
        stp = os.path.join(NIST_DIR, "nist_pmi_step/NIST-PMI-STEP-Files/nist_ctc_01_asme1_ap242-e1.stp")
        res = ext.extract_from_pdf_or_image(pdf, "NIST_CTC_01_LOCAL_VLLM", page_index=0, use_tiles=False, use_roi_detector=False)
        assert res["backend"] == "vllm"
        assert len(received_requests) == 1
        # Verify multimodal image_url payload was properly sent
        msg_content = received_requests[0]["messages"][0]["content"]
        assert any(p.get("type") == "image_url" and p["image_url"]["url"].startswith("data:image/png;base64,") for p in msg_content)

        ver = verify_and_filter_vlm_spec(res["part_spec"], stp, ASSIST_DB)
        # Valid Flatness 0.2 survives; hallucinated ProfileOfLine 0.99 A is quarantined by C++20 AP242 PMI
        assert ver["quarantined_gdt_count"] == 1
        surv = [g for g in ver["filtered_part_spec"]["gdt_frames"] if g["status"] == "Verified"]
        assert len(surv) == 1
        assert surv[0]["characteristic"] == "Flatness" and abs(surv[0]["tolerance_val"] - 0.2) < 1e-4

        # Verify pre-VLM ink-blot abstention works identically on openai-compat backend (0 HTTP calls made on occluded image)
        before_calls = len(received_requests)
        stained = np.full((600, 600), 255, dtype=np.uint8)
        cv2.circle(stained, (300, 300), 190, 15, -1)
        res_s = ext.extract_from_pdf_or_image(pdf, "STAINED_TEST", page_index=0, use_tiles=False, use_roi_detector=False, override_gray_image=stained)
        assert len(res_s["abstained_tiles"]) == 1
        assert len(received_requests) == before_calls  # Zero VLM requests sent for occluded tile
    finally:
        server.shutdown()
        server.server_close()


def test_v31_honest_2d_only_inferred_scoping():
    """Without a paired 3D STEP/AP242 model, surviving numeric slots must be tagged Inferred (not Verified)."""
    part_spec = {
        "schema_version": "0.1.0",
        "part_id": "LEGACY_2D_SCAN",
        "material_alloy": "6061-T6",
        "material_family": "aluminum",
        "unit_system": "MM",
        "defined_datums": ["A", "B", "C"],
        "dimensions": [
            {
                "id": "D1",
                "dim_type": "Diameter",
                "nominal": 25.0,
                "tol_plus": 0.05,
                "tol_minus": 0.05,
                "unit": "MM",
                "quantity": 1,
                "is_basic": False,
                "is_reference": False,
                "target_feature_type": "CylinderHole",
                "source_text": "25.0 +/- 0.05",
                "confidence": 0.9,
                "status": "Inferred",
            }
        ],
        "gdt_frames": [
            {
                "id": "G1",
                "characteristic": "Flatness",
                "tolerance_val": 0.2,
                "unit": "MM",
                "diameter_zone": False,
                "material_condition": "RFS",
                "datums": [],
                "target_feature_type": "Plane",
                "source_text": "FLATNESS 0.2",
                "confidence": 0.9,
                "status": "Inferred",
            },
            {
                "id": "G2_BAD_SYNTAX",
                "characteristic": "Flatness",
                "tolerance_val": 0.1,
                "unit": "MM",
                "diameter_zone": False,
                "material_condition": "RFS",
                "datums": [{"label": "A", "modifier": "RFS"}],  # Illegal Y145_001: form tolerance with datum
                "target_feature_type": "Plane",
                "source_text": "FLATNESS 0.1 A",
                "confidence": 0.9,
                "status": "Inferred",
            },
        ],
        "mil_specs": [],
        "weld_callouts": [],
        "bom_items": [],
        "notes": [],
    }

    # Case 1: 2D-only (step_path=None) -> illegal syntax is quarantined, surviving numeric slots stay Inferred
    ver_2d = verify_and_filter_vlm_spec(part_spec, step_path=None, assist_db=ASSIST_DB)
    assert ver_2d["has_3d_grounding"] is False
    assert ver_2d["quarantined_gdt_count"] == 1
    gdt_2d = {g["id"]: g["status"] for g in ver_2d["filtered_part_spec"]["gdt_frames"]}
    assert gdt_2d["G1"] == "Inferred"
    assert gdt_2d["G2_BAD_SYNTAX"] == "Abstained"
    assert ver_2d["filtered_part_spec"]["dimensions"][0]["status"] == "Inferred"

    # Case 2: Paired 3D STEP/AP242 (nist_ctc_01) -> matched Flatness 0.2 & Dia 25.0 upgrade to Verified
    stp = os.path.join(NIST_DIR, "nist_pmi_step/NIST-PMI-STEP-Files/nist_ctc_01_asme1_ap242-e1.stp")
    ver_3d = verify_and_filter_vlm_spec(part_spec, step_path=stp, assist_db=ASSIST_DB)
    assert ver_3d["has_3d_grounding"] is True
    assert ver_3d["quarantined_gdt_count"] == 1
    gdt_3d = {g["id"]: g["status"] for g in ver_3d["filtered_part_spec"]["gdt_frames"]}
    assert gdt_3d["G1"] == "Verified"
    assert gdt_3d["G2_BAD_SYNTAX"] == "Abstained"
    assert ver_3d["filtered_part_spec"]["dimensions"][0]["status"] == "Verified"
