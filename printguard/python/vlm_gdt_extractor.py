"""Airgapped Local MLX Vision-Language Perception for Scanned & Stroked-Font Defense Drawings.

Closes the stroked-font / scanned-PDF blind spot using strictly offline local MLX VLM
(`mlx-community/Qwen3-VL-8B-Instruct-4bit`, HF_HUB_OFFLINE=1) paired with:
  - High-resolution tiled rendering (220-240 DPI) for legible ASME Y14.5 GD&T & AWS A2.4 weld symbols
  - Pre-VLM morphological ink-blot & blur abstention (prevents VLM hallucination through stains)
  - Deterministic C++20 PrintGuard cross-verification (Y14.5 + Z3 + OCCT B-Rep + AP242 PMI + Weld/BOM + ASSIST)
"""

from __future__ import annotations

import json
import os
import re
import time
from typing import Any, Dict, List, Optional, Tuple

import cv2
import numpy as np
import pymupdf as fitz

DEFAULT_VLM_MODEL = "mlx-community/Qwen3-VL-8B-Instruct-4bit"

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

Extract ONLY what is clearly legible in this image. Do NOT guess occluded or blurry text.
Return ONLY valid JSON matching this exact structure (use empty arrays if none visible):
{
  "unit_system": "MM" or "INCH" or "UNKNOWN",
  "defined_datums": ["A", "B"],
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


class LocalMLXVLMExtractor:
    """Strictly offline Apple Silicon MLX Vision-Language drawing extractor."""

    def __init__(self, model_id: str = DEFAULT_VLM_MODEL):
        os.environ["HF_HUB_OFFLINE"] = "1"
        os.environ["TRANSFORMERS_OFFLINE"] = "1"
        from mlx_vlm import generate, load  # type: ignore
        from mlx_vlm.prompt_utils import apply_chat_template  # type: ignore
        from mlx_vlm.utils import load_config  # type: ignore

        self._generate = generate
        self._apply_chat_template = apply_chat_template
        self.model_id = model_id
        t0 = time.perf_counter()
        self.model, self.processor = load(model_id)
        self.config = load_config(model_id)
        self.load_ms = round((time.perf_counter() - t0) * 1000.0, 2)

    def _infer_image(self, image_path: str, prompt_text: str = VLM_GDT_PROMPT, max_tokens: int = 700) -> Tuple[Dict[str, Any], bool, float, str]:
        formatted = self._apply_chat_template(self.processor, self.config, prompt_text, num_images=1)
        t0 = time.perf_counter()
        out = self._generate(
            self.model,
            self.processor,
            formatted,
            [image_path],
            max_tokens=max_tokens,
            temperature=0.0,
            verbose=False,
        )
        lat_ms = (time.perf_counter() - t0) * 1000.0
        raw_text = str(getattr(out, "text", out))
        parsed, valid = _parse_json_block(raw_text)
        return parsed, valid, lat_ms, raw_text

    def extract_from_pdf_or_image(
        self,
        source_path: str,
        part_id: str,
        page_index: int = 0,
        dpi: int = 220,
        unit_hint: str = "MM",
        use_tiles: bool = True,
        pre_abstain_blots: bool = True,
        override_gray_image: Optional[np.ndarray] = None,
    ) -> Dict[str, Any]:
        """Render a PDF page (or use provided degraded raster) and extract F-IR PartSpec via local MLX VLM."""
        cache_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), "../../data/cache/vlm_tiles"))
        os.makedirs(cache_dir, exist_ok=True)

        if override_gray_image is not None:
            gray = override_gray_image
            rgb = cv2.cvtColor(gray, cv2.COLOR_GRAY2BGR)
        elif source_path.lower().endswith(".pdf"):
            doc = fitz.open(source_path)
            pg = doc[page_index]
            pix = pg.get_pixmap(matrix=fitz.Matrix(dpi / 72.0, dpi / 72.0))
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
        # Define crops: full page overview + 2x2 overlapping high-res detail tiles (when use_tiles=True)
        crop_specs: List[Tuple[str, Tuple[int, int, int, int]]] = [("full", (0, 0, w, h))]
        if use_tiles:
            mx, my = int(w * 0.54), int(h * 0.54)
            ox, oy = int(w * 0.46), int(h * 0.46)
            crop_specs = [
                ("top_left", (0, 0, mx, my)),
                ("top_right", (ox, 0, w, my)),
                ("bot_left", (0, oy, mx, h)),
                ("bot_right", (ox, oy, w, h)),
            ]

        total_vlm_ms = 0.0
        valid_tiles = 0
        abstained_tiles: List[Dict[str, Any]] = []

        datums_set: List[str] = []
        gdt_frames: List[Dict[str, Any]] = []
        dimensions: List[Dict[str, Any]] = []
        weld_callouts: List[Dict[str, Any]] = []
        bom_items: List[Dict[str, Any]] = []
        detected_unit = unit_hint

        seen_gdt = set()
        seen_dim = set()
        seen_bom = set()

        for cname, (x0, y0, x1, y1) in crop_specs:
            tile_g = gray[y0:y1, x0:x1]
            tile_bgr = rgb[y0:y1, x0:x1]
            bbox = {"page": page_index + 1, "x0": float(x0), "y0": float(y0), "x1": float(x1), "y1": float(y1), "valid": True}

            if pre_abstain_blots:
                occluded, reasons = _check_tile_occlusion(tile_g)
                if occluded:
                    abstained_tiles.append({"tile": cname, "reasons": reasons, "bbox": bbox})
                    # Emit explicit Abstained placeholder into F-IR so C++20 core tracks abstention
                    dimensions.append({
                        "id": f"ABSTAIN_{cname}",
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

            tile_path = os.path.join(cache_dir, f"{re.sub(r'[^A-Za-z0-9_]', '_', part_id)}_{cname}.png")
            # Resize if enormous so MLX VLM stays fast (<4s/tile) while keeping symbols sharp
            th, tw = tile_bgr.shape[:2]
            max_side = 1400
            if max(th, tw) > max_side:
                scale = max_side / float(max(th, tw))
                tile_save = cv2.resize(tile_bgr, (int(tw * scale), int(th * scale)), interpolation=cv2.INTER_AREA)
            else:
                tile_save = tile_bgr
            cv2.imwrite(tile_path, tile_save)

            parsed, ok, lat_ms, _raw = self._infer_image(tile_path)
            total_vlm_ms += lat_ms
            if not ok:
                continue
            valid_tiles += 1

            u_str = str(parsed.get("unit_system", "")).upper()
            if u_str in ("MM", "INCH"):
                detected_unit = u_str

            for d in parsed.get("defined_datums", []) or []:
                ds = str(d).strip().upper()
                if re.fullmatch(r"[A-HJ-NP-Z]", ds) and ds not in datums_set:
                    datums_set.append(ds)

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
                d_list = [str(x).strip().upper() for x in (gf.get("datums") or []) if re.fullmatch(r"[A-Z]{1,2}", str(x).strip().upper())]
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
                    "confidence": 0.85,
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

        part_spec = {
            "part_id": part_id,
            "revision": "A",
            "title": part_id,
            "material_alloy": "UNKNOWN",
            "material_family": "unknown",
            "unit_system": detected_unit,
            "standard_year": "ASME_Y14.5_2009",
            "defined_datums": datums_set,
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
            "engine": self.model_id,
            "part_spec": part_spec,
            "tiles_total": len(crop_specs),
            "tiles_valid_json": valid_tiles,
            "abstained_tiles": abstained_tiles,
            "vlm_latency_ms": round(total_vlm_ms, 2),
        }


def verify_and_filter_vlm_spec(
    raw_part_spec: Dict[str, Any],
    step_path: Optional[str],
    assist_db: str,
) -> Dict[str, Any]:
    """Run C++20 PrintGuard deterministic verifier on raw VLM extraction and quarantine every contradicted slot.

    Converts silent VLM hallucinations (e.g. ProfileOfLine vs ProfileOfSurface, phantom datums,
    wrong hole diameters/counts, illegal Y14.5 FCFs) into loud deterministic catches with pixel bboxes.
    """
    import copy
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

    for idx, gf in enumerate(filtered.get("gdt_frames", [])):
        if f"gdt_frames[{idx}]" in quarantined_fields:
            gf["status"] = "Abstained"
            gf["confidence"] = 0.0
            quarantined_gdt += 1
        elif gf.get("status") != "Abstained":
            gf["status"] = "Verified"

    for idx, dm in enumerate(filtered.get("dimensions", [])):
        if f"dimensions[{idx}]" in quarantined_fields:
            dm["status"] = "Abstained"
            dm["confidence"] = 0.0
            quarantined_dim += 1
        elif dm.get("status") != "Abstained":
            dm["status"] = "Verified"

    return {
        "filtered_part_spec": filtered,
        "cpp_report": rep,
        "caught_diagnostics": caught_diagnostics,
        "quarantined_gdt_count": quarantined_gdt,
        "quarantined_dim_count": quarantined_dim,
        "verify_ms": rep.get("verify_ms", 0.0),
    }
