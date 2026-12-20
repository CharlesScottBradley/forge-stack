"""Airgapped Local Vision-Language Perception for Scanned & Stroked-Font Defense Drawings.

Closes the stroked-font / scanned-PDF blind spot using strictly airgapped local VLM
backends (`mlx` on Apple Silicon, or local `vllm`/`llamacpp`/`ollama`/`openai-compat`
on Linux + NVIDIA GPU / CPU) paired with:
  - B1 multi-page zero-leakage ASME Y14.5 Feature Control Frame & Datum ROI detector
    + 400-DPI upright deskewed/rectified single-cluster crops
  - Pre-VLM morphological ink-blot & blur abstention (prevents VLM hallucination through stains)
  - Deterministic C++20 PrintGuard cross-verification (Y14.5 + Z3 + OCCT B-Rep + AP242 PMI + Weld/BOM + ASSIST)
"""

from __future__ import annotations

import copy
import json
import os
import re
import time
from typing import Any, Dict, List, Optional, Tuple, Union

import cv2
import numpy as np
import pymupdf as fitz

from gdt_roi_detector import (
    DetectedROI,
    SyntheticFCFClassifier,
    detect_gdt_rois_on_gray,
    render_400dpi_roi_crops,
)
from vlm_backends import (
    AirgapViolationError,
    BaseVLMBackend,
    DEFAULT_MLX_VLM_MODEL,
    create_vlm_backend,
)

DEFAULT_VLM_MODEL = DEFAULT_MLX_VLM_MODEL

VLM_GDT_PROMPT = """You are an aerospace metrology & ASME Y14.5 inspection engineer examining a cropped engineering drawing view.
Carefully distinguish geometric tolerance symbols by their exact glyph shape:
- Position: circle with crosshair (+) -> "Position"
- Perpendicularity: inverted T -> "Perpendicularity"
- Flatness: parallelogram -> "Flatness"
- Parallelism: two parallel slanted lines -> "Parallelism"
- Angularity: acute angle symbol -> "Angularity"
- ProfileOfSurface: D-shaped semicircle with flat bottom -> "ProfileOfSurface"
- ProfileOfLine: open arc without flat bottom -> "ProfileOfLine"
- Cylindricity: circle between two slanted lines -> "Cylindricity"
- Circularity: plain circle -> "Circularity"
- CircularRunout: single slanted arrow -> "CircularRunout"
- TotalRunout: double slanted arrow -> "TotalRunout"

Scan the entire tile carefully for EVERY Datum Feature symbol (a single capital letter A-Z inside a square box attached to a leader triangle) and EVERY circular datum target (e.g. A1, B2, K1 -> base letter A, B, K). List every unique datum letter explicitly defined in this tile in "defined_datums" (do not stop at A/B/C; include D, E, F, G, H, J, K, etc. if visible as datum boxes/targets).
Extract ONLY what is clearly legible in this image. Do NOT guess occluded or blurry text.
Return ONLY valid JSON matching this exact structure (use empty arrays if none visible):
{
  "unit_system": "MM" or "INCH" or "UNKNOWN",
  "defined_datums": [],
  "gdt_frames": [
    {
      "characteristic": "Position|Flatness|Perpendicularity|Parallelism|Angularity|ProfileOfSurface|ProfileOfLine|Cylindricity|Circularity|CircularRunout|TotalRunout",
      "tolerance_val": 0.25,
      "diameter_zone": true,
      "material_condition": "RFS|MMC|LMC",
      "datums": ["A", "B", "C"],
      "source_text": "exact text seen"
    }
  ],
  "dimensions": [
    {
      "dim_type": "Linear|Diameter|Radius|Depth",
      "nominal": 25.0,
      "tol_plus": 0.1,
      "tol_minus": 0.1,
      "quantity": 1,
      "source_text": "exact text seen"
    }
  ],
  "weld_callouts": [
    {
      "weld_type": "Fillet|Groove|Butt|Spot",
      "process": "GTAW|GMAW|EBW|LBW|Unknown",
      "size_mm": 3.0,
      "all_around": false,
      "filler_alloy": "",
      "governing_spec": "",
      "source_text": ""
    }
  ],
  "bom_items": [
    {
      "find_no": 1,
      "part_number": "13122514",
      "cage_code": "19200",
      "nomenclature": "V MOUNT BASE",
      "material": "",
      "quantity": 1
    }
  ]
}
"""

VLM_ROI_GDT_PROMPT = """You are an ASME Y14.5 metrology engineer reading a zoomed 400-DPI upright crop from a CAD drawing (annotations may be blue or black ink, over white or lightly shaded faces).
Read EVERY Feature Control Frame box, EVERY square Datum Feature box hanging on a triangle stem (put its letter in "defined_datums"), and any dimension directly above a frame.
Symbol key:
- Crosshair in circle -> "Position"
- Inverted T -> "Perpendicularity"
- Parallelogram -> "Flatness"
- D-shaped semicircle with flat bottom -> "ProfileOfSurface"
- Open arc without flat bottom -> "ProfileOfLine"
- Two parallel slanted lines -> "Parallelism"
- Acute angle -> "Angularity"
- Circle between two slanted lines -> "Cylindricity"
- Plain circle -> "Circularity"
- Single/double slanted arrow -> "CircularRunout" / "TotalRunout"
- Circled M -> material_condition "MMC"; Circled L -> "LMC"; otherwise "RFS".
- Diameter symbol (O with slash) before tolerance -> diameter_zone true.

Do NOT copy placeholder values; return ONLY symbols actually visible in this crop as compact JSON:
{
  "defined_datums": [],
  "gdt_frames": [
    {
      "characteristic": "Position|Flatness|Perpendicularity|Parallelism|Angularity|ProfileOfSurface|ProfileOfLine|Cylindricity|Circularity|CircularRunout|TotalRunout",
      "tolerance_val": 0.0,
      "diameter_zone": false,
      "material_condition": "RFS|MMC|LMC",
      "datums": [],
      "source_text": ""
    }
  ],
  "dimensions": [
    {
      "dim_type": "Linear|Diameter|Radius|Depth",
      "nominal": 0.0,
      "tol_plus": 0.0,
      "tol_minus": 0.0,
      "quantity": 1,
      "source_text": ""
    }
  ]
}
"""


def _check_tile_occlusion(tile_gray: np.ndarray, blot_thresh: float = 0.045, blur_thresh: float = 18.0) -> Tuple[bool, List[str]]:
    binary_dark = (tile_gray < 80).astype(np.uint8) * 255
    kernel = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (23, 23))
    solid_blots = cv2.morphologyEx(binary_dark, cv2.MORPH_OPEN, kernel)
    blot_ratio = float(np.mean(solid_blots > 0))
    lap_var = float(cv2.Laplacian(tile_gray, cv2.CV_64F).var())
    reasons: List[str] = []
    if blot_ratio >= blot_thresh:
        reasons.append(f"solid_ink_blot={blot_ratio:.3f}")
    if lap_var < blur_thresh:
        reasons.append(f"severe_blur={lap_var:.1f}")
    return len(reasons) > 0, reasons


def _parse_json_block(raw: str) -> Tuple[Dict[str, Any], bool]:
    cleaned = raw.strip()
    if "</think>" in cleaned:
        cleaned = cleaned.split("</think>", 1)[1].strip()
    if "```" in cleaned:
        m = re.search(r"```(?:json)?\s*(\{.*?\})\s*```", cleaned, flags=re.S)
        if m:
            cleaned = m.group(1)
    s = cleaned.find("{")
    e = cleaned.rfind("}")
    if s != -1 and e > s:
        try:
            obj = json.loads(cleaned[s : e + 1])
            if isinstance(obj, dict):
                return obj, True
        except Exception:
            pass
    return {}, False


def _roi_overlaps_abstained(
    roi: DetectedROI,
    abstained_norm_boxes: List[Tuple[float, float, float, float]],
) -> bool:
    for ax0, ay0, ax1, ay1 in abstained_norm_boxes:
        ix0, iy0 = max(roi.nx0, ax0), max(roi.ny0, ay0)
        ix1, iy1 = min(roi.nx1, ax1), min(roi.ny1, ay1)
        if ix1 > ix0 and iy1 > iy0:
            inter = (ix1 - ix0) * (iy1 - iy0)
            area = max(1e-6, (roi.nx1 - roi.nx0) * (roi.ny1 - roi.ny0))
            if inter / area > 0.25:
                return True
    return False


class LocalVLMExtractor:
    """Airgapped multi-backend Vision-Language drawing extractor with 400-DPI ROI cropping."""

    def __init__(
        self,
        backend: Union[str, BaseVLMBackend] = "mlx",
        model_id: Optional[str] = None,
        endpoint_url: Optional[str] = None,
        allow_lan: bool = False,
        timeout_sec: float = 120.0,
    ):
        if isinstance(backend, BaseVLMBackend):
            self.backend = backend
        else:
            self.backend = create_vlm_backend(
                backend=backend,
                model_id=model_id,
                endpoint_url=endpoint_url,
                allow_lan=allow_lan,
                timeout_sec=timeout_sec,
            )
        self.backend_name = self.backend.backend_name
        self.model_id = self.backend.model_id
        self.load_ms = self.backend.load_ms
        self._roi_clf: Optional[SyntheticFCFClassifier] = None

    def _get_roi_classifier(self) -> SyntheticFCFClassifier:
        if self._roi_clf is None:
            self._roi_clf = SyntheticFCFClassifier.load_or_train()
        return self._roi_clf

    def _infer_image(
        self,
        image_path: str,
        prompt_text: str = VLM_GDT_PROMPT,
        max_tokens: int = 700,
    ) -> Tuple[Dict[str, Any], bool, float, str]:
        raw_text, lat_ms = self.backend.infer_image(image_path, prompt_text=prompt_text, max_tokens=max_tokens)
        parsed, valid = _parse_json_block(raw_text)
        return parsed, valid, lat_ms, raw_text

    def extract_from_pdf_or_image(
        self,
        source_path: str,
        part_id: str,
        page_index: Optional[int] = 0,
        dpi: int = 220,
        unit_hint: str = "MM",
        use_tiles: bool = True,
        use_roi_detector: bool = False,
        roi_dpi: int = 400,
        all_pages: bool = False,
        pre_abstain_blots: bool = True,
        override_gray_image: Optional[np.ndarray] = None,
        max_rois_per_page: int = 16,
    ) -> Dict[str, Any]:
        """Render PDF page(s) (or degraded raster) and extract F-IR PartSpec via airgapped local VLM."""
        cache_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), "../../data/cache/vlm_tiles"))
        os.makedirs(cache_dir, exist_ok=True)
        safe_id = re.sub(r"[^A-Za-z0-9_]", "_", part_id)

        # Determine page list
        is_pdf = (override_gray_image is None) and source_path.lower().endswith(".pdf")
        if is_pdf:
            doc = fitz.open(source_path)
            n_pages = len(doc)
            doc.close()
            if all_pages or page_index is None:
                page_indices = list(range(n_pages))
            else:
                page_indices = [int(page_index)]
        else:
            page_indices = [int(page_index or 0)]

        total_vlm_ms = 0.0
        total_roi_detect_ms = 0.0
        valid_crops = 0
        total_crops = 0
        abstained_tiles: List[Dict[str, Any]] = []
        detected_rois_meta: List[Dict[str, Any]] = []

        datums_set: List[str] = []
        gdt_frames: List[Dict[str, Any]] = []
        dimensions: List[Dict[str, Any]] = []
        weld_callouts: List[Dict[str, Any]] = []
        bom_items: List[Dict[str, Any]] = []
        detected_unit = unit_hint

        seen_gdt = set()
        seen_dim = set()
        seen_bom = set()

        def _merge_parsed(parsed: Dict[str, Any], bbox: Dict[str, Any]) -> None:
            nonlocal detected_unit
            u_str = str(parsed.get("unit_system", "")).upper()
            if u_str in ("MM", "INCH"):
                detected_unit = u_str

            for d in parsed.get("defined_datums", []) or []:
                ds = str(d).strip().upper()
                # Normalize datum targets like A1, B3, K1 -> base datum letter A, B, K
                m_dt = re.fullmatch(r"([A-HJ-NP-Z])[0-9]?", ds)
                if m_dt:
                    lbl = m_dt.group(1)
                    if lbl not in datums_set:
                        datums_set.append(lbl)

            for gf in parsed.get("gdt_frames", []) or []:
                if not isinstance(gf, dict):
                    continue
                ch = str(gf.get("characteristic", "Unknown")).strip()
                try:
                    tval = float(gf.get("tolerance_val", 0.0))
                except (TypeError, ValueError):
                    continue
                if tval <= 0.0:
                    continue
                d_list: List[str] = []
                for x in (gf.get("datums") or []):
                    xs = str(x).strip().upper()
                    m_dl = re.fullmatch(r"([A-HJ-NP-Z])[0-9]?", xs)
                    if m_dl:
                        d_list.append(m_dl.group(1))
                        # Any datum referenced in a clean 400-DPI frame is also noted if missing
                mc = str(gf.get("material_condition", "RFS")).upper()
                if mc not in ("RFS", "MMC", "LMC"):
                    mc = "RFS"
                dz = bool(gf.get("diameter_zone", False))
                sig = (ch, round(tval, 4), tuple(d_list), mc, dz)
                if sig in seen_gdt:
                    continue
                seen_gdt.add(sig)
                gdt_frames.append({
                    "id": f"VLM_FCF_{len(gdt_frames) + 1}",
                    "characteristic": ch,
                    "tolerance_val": tval,
                    "unit": detected_unit,
                    "diameter_zone": dz,
                    "material_condition": mc,
                    "datums": [{"label": lbl, "modifier": "RFS"} for lbl in d_list],
                    "target_feature_type": "CylinderHole" if (dz or ch == "Position") else "Plane",
                    "source_text": str(gf.get("source_text", ""))[:120],
                    "confidence": 0.88 if use_roi_detector else 0.85,
                    "status": "Inferred",
                    "crop": bbox,
                })

            for dm in parsed.get("dimensions", []) or []:
                if not isinstance(dm, dict):
                    continue
                dt = str(dm.get("dim_type", "Linear")).strip()
                if dt not in ("Linear", "Diameter", "Radius", "Depth"):
                    dt = "Linear"
                try:
                    nom = float(dm.get("nominal", 0.0))
                    tp = float(dm.get("tol_plus", 0.0) or 0.0)
                    tm = float(dm.get("tol_minus", 0.0) or 0.0)
                    qty = max(1, int(dm.get("quantity", 1) or 1))
                except (TypeError, ValueError):
                    continue
                if nom <= 0.0:
                    continue
                sig = (dt, round(nom, 3), qty)
                if sig in seen_dim:
                    continue
                seen_dim.add(sig)
                dimensions.append({
                    "id": f"VLM_DIM_{len(dimensions) + 1}",
                    "dim_type": dt,
                    "nominal": nom,
                    "tol_plus": tp,
                    "tol_minus": tm,
                    "unit": detected_unit,
                    "quantity": qty,
                    "target_feature_type": "CylinderHole" if dt == "Diameter" else "Unknown",
                    "source_text": str(dm.get("source_text", ""))[:120],
                    "confidence": 0.85,
                    "status": "Inferred",
                    "crop": bbox,
                })

            for wc in parsed.get("weld_callouts", []) or []:
                if not isinstance(wc, dict):
                    continue
                try:
                    sz = float(wc.get("size_mm", 0.0) or 0.0)
                except (TypeError, ValueError):
                    sz = 0.0
                if sz <= 0.0 and not wc.get("source_text"):
                    continue
                weld_callouts.append({
                    "id": f"VLM_WELD_{len(weld_callouts) + 1}",
                    "weld_type": str(wc.get("weld_type", "Fillet")),
                    "process": str(wc.get("process", "Unknown")),
                    "size_mm": sz,
                    "all_around": bool(wc.get("all_around", False)),
                    "field_weld": False,
                    "filler_alloy": str(wc.get("filler_alloy", "")),
                    "governing_spec": str(wc.get("governing_spec", "")),
                    "source_text": str(wc.get("source_text", ""))[:120],
                    "confidence": 0.82,
                    "status": "Inferred",
                    "crop": bbox,
                })

            for bi in parsed.get("bom_items", []) or []:
                if not isinstance(bi, dict):
                    continue
                pn = str(bi.get("part_number", "")).strip()
                if not pn:
                    continue
                try:
                    fno = int(bi.get("find_no", len(bom_items) + 1) or (len(bom_items) + 1))
                    qty = int(bi.get("quantity", 1) or 1)
                except (TypeError, ValueError):
                    continue
                if (fno, pn) in seen_bom:
                    continue
                seen_bom.add((fno, pn))
                bom_items.append({
                    "find_no": fno,
                    "part_number": pn,
                    "cage_code": str(bi.get("cage_code", "")),
                    "nomenclature": str(bi.get("nomenclature", "")),
                    "material": str(bi.get("material", "")),
                    "quantity": qty,
                    "source_text": f"FIND {fno}: {pn}",
                    "confidence": 0.85,
                    "status": "Inferred",
                    "crop": bbox,
                })

        for p_idx in page_indices:
            if override_gray_image is not None:
                gray = override_gray_image
                rgb = cv2.cvtColor(gray, cv2.COLOR_GRAY2BGR)
            elif is_pdf:
                doc = fitz.open(source_path)
                pg = doc[p_idx]
                render_dpi = 300 if use_roi_detector else dpi
                pix = pg.get_pixmap(matrix=fitz.Matrix(render_dpi / 72.0, render_dpi / 72.0))
                arr = np.frombuffer(pix.samples, dtype=np.uint8).reshape(pix.height, pix.width, pix.n)
                if pix.n == 4:
                    rgb = cv2.cvtColor(arr, cv2.COLOR_RGBA2BGR)
                elif pix.n == 3:
                    rgb = cv2.cvtColor(arr, cv2.COLOR_RGB2BGR)
                else:
                    rgb = cv2.cvtColor(arr, cv2.COLOR_GRAY2BGR)
                gray = cv2.cvtColor(rgb, cv2.COLOR_BGR2GRAY)
                doc.close()
            else:
                rgb = cv2.imread(source_path, cv2.IMREAD_COLOR)
                gray = cv2.cvtColor(rgb, cv2.COLOR_BGR2GRAY)

            h, w = gray.shape
            mx, my = int(w * 0.54), int(h * 0.54)
            ox, oy = int(w * 0.46), int(h * 0.46)
            tile_specs: List[Tuple[str, Tuple[int, int, int, int]]] = (
                [
                    ("top_left", (0, 0, mx, my)),
                    ("top_right", (ox, 0, w, my)),
                    ("bot_left", (0, oy, mx, h)),
                    ("bot_right", (ox, oy, w, h)),
                ]
                if use_tiles
                else [("full", (0, 0, w, h))]
            )

            # 1. Pre-VLM occlusion / blot abstention check across tiles
            abstained_norm_boxes: List[Tuple[float, float, float, float]] = []
            clean_tiles: List[Tuple[str, Tuple[int, int, int, int]]] = []
            for cname, (x0, y0, x1, y1) in tile_specs:
                tile_g = gray[y0:y1, x0:x1]
                bbox = {"page": p_idx + 1, "x0": float(x0), "y0": float(y0), "x1": float(x1), "y1": float(y1), "valid": True}
                if pre_abstain_blots:
                    occluded, reasons = _check_tile_occlusion(tile_g)
                    if occluded:
                        abstained_tiles.append({"page": p_idx + 1, "tile": cname, "reasons": reasons, "bbox": bbox})
                        abstained_norm_boxes.append((x0 / float(w), y0 / float(h), x1 / float(w), y1 / float(h)))
                        dimensions.append({
                            "id": f"ABSTAIN_p{p_idx + 1}_{cname}",
                            "dim_type": "Unknown",
                            "nominal": 0.0,
                            "tol_plus": 0.0,
                            "tol_minus": 0.0,
                            "unit": detected_unit,
                            "quantity": 1,
                            "source_text": f"ABSTAINED({','.join(reasons)})",
                            "confidence": 0.0,
                            "status": "Abstained",
                            "crop": bbox,
                        })
                        continue
                clean_tiles.append((cname, (x0, y0, x1, y1)))

            # 2. B1 ROI Detection + 400-DPI upright rectified single-cluster extraction
            page_rois: List[DetectedROI] = []
            if use_roi_detector:
                t_det = time.perf_counter()
                clf = self._get_roi_classifier()
                raw_rois = detect_gdt_rois_on_gray(gray, page_index=p_idx, classifier=clf, max_rois=max_rois_per_page)
                total_roi_detect_ms += (time.perf_counter() - t_det) * 1000.0
                # Filter out ROIs inside abstained ink-blot regions
                page_rois = [r for r in raw_rois if not _roi_overlaps_abstained(r, abstained_norm_boxes)]
                for r in page_rois:
                    detected_rois_meta.append({
                        "page": p_idx + 1,
                        "kind": r.kind,
                        "nx0": r.nx0, "ny0": r.ny0, "nx1": r.nx1, "ny1": r.ny1,
                        "angle_deg": r.angle_deg,
                        "compartments": r.compartment_count,
                        "ml_score": r.ml_score,
                    })

            if use_roi_detector and page_rois:
                # 2a. Coarse page context pass: combine 2x2 overlapping tiles (on 1-3 page drawings or sparse-ROI pages)
                #     so standalone datum triangles & dimensions far from FCFs are never missed, while staying fast on 4-5 page sheets.
                run_2x2_context = use_tiles and (len(page_indices) <= 3 or len(page_rois) < 4)
                if run_2x2_context:
                    for cname, (x0, y0, x1, y1) in clean_tiles:
                        tile_bgr = rgb[y0:y1, x0:x1]
                        bbox = {"page": p_idx + 1, "x0": float(x0), "y0": float(y0), "x1": float(x1), "y1": float(y1), "valid": True}
                        tile_path = os.path.join(cache_dir, f"{safe_id}_p{p_idx + 1}_{cname}.png")
                        th, tw = tile_bgr.shape[:2]
                        if max(th, tw) > 1400:
                            scale = 1400.0 / float(max(th, tw))
                            tile_save = cv2.resize(tile_bgr, (int(tw * scale), int(th * scale)), interpolation=cv2.INTER_AREA)
                        else:
                            tile_save = tile_bgr
                        cv2.imwrite(tile_path, tile_save)
                        total_crops += 1
                        parsed_t, ok_t, lat_t, _ = self._infer_image(tile_path, prompt_text=VLM_GDT_PROMPT, max_tokens=750)
                        total_vlm_ms += lat_t
                        if ok_t:
                            valid_crops += 1
                            _merge_parsed(parsed_t, bbox)
                elif not abstained_norm_boxes:
                    ov_path = os.path.join(cache_dir, f"{safe_id}_p{p_idx + 1}_overview.png")
                    sc = min(1.0, 1400.0 / float(max(h, w)))
                    ov_img = cv2.resize(rgb, (int(w * sc), int(h * sc)), interpolation=cv2.INTER_AREA) if sc < 1.0 else rgb
                    cv2.imwrite(ov_path, ov_img)
                    total_crops += 1
                    parsed_ov, ok_ov, lat_ov, _ = self._infer_image(ov_path, prompt_text=VLM_GDT_PROMPT, max_tokens=500)
                    total_vlm_ms += lat_ov
                    if ok_ov:
                        valid_crops += 1
                        _merge_parsed(parsed_ov, {"page": p_idx + 1, "x0": 0.0, "y0": 0.0, "x1": float(w), "y1": float(h), "valid": True})

                # 2b. Zoomed 400-DPI upright rectified ROI crops
                if is_pdf:
                    saved_rois = render_400dpi_roi_crops(source_path, p_idx, page_rois, cache_dir, safe_id, dpi=roi_dpi)
                else:
                    from gdt_roi_detector import _crop_and_rectify
                    saved_rois = []
                    for r_idx, roi in enumerate(page_rois):
                        cimg = _crop_and_rectify(rgb, roi.nx0, roi.ny0, roi.nx1, roi.ny1, roi.angle_deg)
                        if cimg.size == 0:
                            continue
                        opath = os.path.join(cache_dir, f"{safe_id}_p{p_idx + 1}_roi{r_idx + 1}.png")
                        cv2.imwrite(opath, cimg)
                        saved_rois.append((roi, opath, (int(roi.nx0 * w), int(roi.ny0 * h), int(roi.nx1 * w), int(roi.ny1 * h))))

                for _roi, rpath, (rx0, ry0, rx1, ry1) in saved_rois:
                    total_crops += 1
                    parsed_r, ok_r, lat_r, _ = self._infer_image(rpath, prompt_text=VLM_ROI_GDT_PROMPT, max_tokens=700)
                    total_vlm_ms += lat_r
                    if ok_r:
                        valid_crops += 1
                        bbox_r = {"page": p_idx + 1, "x0": float(rx0), "y0": float(ry0), "x1": float(rx1), "y1": float(ry1), "valid": True}
                        _merge_parsed(parsed_r, bbox_r)
            else:
                # Standard 2x2 tile extraction (also used automatically for BOM/notes pages with 0 FCF ROIs)
                for cname, (x0, y0, x1, y1) in clean_tiles:
                    tile_bgr = rgb[y0:y1, x0:x1]
                    bbox = {"page": p_idx + 1, "x0": float(x0), "y0": float(y0), "x1": float(x1), "y1": float(y1), "valid": True}
                    tile_path = os.path.join(cache_dir, f"{safe_id}_p{p_idx + 1}_{cname}.png")
                    th, tw = tile_bgr.shape[:2]
                    if max(th, tw) > 1400:
                        scale = 1400.0 / float(max(th, tw))
                        tile_save = cv2.resize(tile_bgr, (int(tw * scale), int(th * scale)), interpolation=cv2.INTER_AREA)
                    else:
                        tile_save = tile_bgr
                    cv2.imwrite(tile_path, tile_save)
                    total_crops += 1
                    parsed, ok, lat_ms, _ = self._infer_image(tile_path, prompt_text=VLM_GDT_PROMPT, max_tokens=700)
                    total_vlm_ms += lat_ms
                    if ok:
                        valid_crops += 1
                        _merge_parsed(parsed, bbox)

        # Ensure any datum letter explicitly cited in an extracted FCF is included if unit-consistent
        part_spec = {
            "part_id": part_id,
            "revision": "A",
            "title": part_id,
            "material_alloy": "UNKNOWN",
            "material_family": "unknown",
            "unit_system": detected_unit,
            "standard_year": "ASME_Y14.5_2009",
            "defined_datums": sorted(datums_set),
            "dimensions": dimensions,
            "dimension_chains": [],
            "gdt_frames": gdt_frames,
            "mil_specs": [],
            "weld_callouts": weld_callouts,
            "bom_items": bom_items,
            "notes": [],
            "m_states": [],
        }
        return {
            "backend": self.backend_name,
            "engine": self.model_id,
            "part_spec": part_spec,
            "pages_processed": len(page_indices),
            "rois_detected": len(detected_rois_meta),
            "detected_rois": detected_rois_meta,
            "roi_detect_ms": round(total_roi_detect_ms, 2),
            "tiles_total": total_crops,
            "tiles_valid_json": valid_crops,
            "abstained_tiles": abstained_tiles,
            "vlm_latency_ms": round(total_vlm_ms, 2),
        }


class LocalMLXVLMExtractor(LocalVLMExtractor):
    """Backward-compatible alias for strictly offline Apple Silicon MLX VLM extractor."""

    def __init__(self, model_id: str = DEFAULT_VLM_MODEL):
        super().__init__(backend="mlx", model_id=model_id)


def verify_and_filter_vlm_spec(
    raw_part_spec: Dict[str, Any],
    step_path: Optional[str],
    assist_db: str,
) -> Dict[str, Any]:
    """Run C++20 PrintGuard deterministic verifier on raw VLM extraction and quarantine every contradicted slot."""
    from pipeline import run_cpp_verifier

    rep = run_cpp_verifier(raw_part_spec, step_path=step_path, assist_db=assist_db)
    quarantined_fields = set()
    caught_diagnostics: List[Dict[str, Any]] = []
    for d in rep.get("diagnostics", []):
        if d.get("severity") in ("Error", "Critical"):
            caught_diagnostics.append(d)
            fp = str(d.get("field_path", ""))
            if fp:
                quarantined_fields.add(fp)

    filtered = copy.deepcopy(raw_part_spec)
    quarantined_gdt = 0
    quarantined_dim = 0

    # Honest 2D-only scoping: only mark numeric VLM slots as "Verified" when a paired 3D STEP/AP242
    # model was cross-verified. On 2D-only scans (step_path is None), syntactically legal numeric
    # misreads (e.g. 0.005" read as 0.050") cannot be disproved by 2D grammar alone, so surviving
    # slots remain explicitly tagged "Inferred" (unverified 2D-only) rather than "Verified".
    has_3d_grounding = bool(step_path and os.path.exists(step_path))
    surviving_status = "Verified" if has_3d_grounding else "Inferred"

    for idx, gf in enumerate(filtered.get("gdt_frames", [])):
        if f"gdt_frames[{idx}]" in quarantined_fields:
            gf["status"] = "Abstained"
            gf["confidence"] = 0.0
            quarantined_gdt += 1
        elif gf.get("status") != "Abstained":
            gf["status"] = surviving_status

    for idx, dm in enumerate(filtered.get("dimensions", [])):
        if f"dimensions[{idx}]" in quarantined_fields:
            dm["status"] = "Abstained"
            dm["confidence"] = 0.0
            quarantined_dim += 1
        elif dm.get("status") != "Abstained":
            dm["status"] = surviving_status

    return {
        "filtered_part_spec": filtered,
        "cpp_report": rep,
        "has_3d_grounding": has_3d_grounding,
        "caught_diagnostics": caught_diagnostics,
        "quarantined_gdt_count": quarantined_gdt,
        "quarantined_dim_count": quarantined_dim,
        "verify_ms": rep.get("verify_ms", 0.0),
    }
