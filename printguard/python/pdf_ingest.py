"""Airgapped PDF vector & degraded-raster ingestion with calibrated abstention."""

from __future__ import annotations

import os
import re
import subprocess
from dataclasses import dataclass
from typing import Any, Dict, List, Optional, Tuple

import cv2
import fitz  # PyMuPDF
import numpy as np


GDT_UNICODE_MAP = {
    "\u2312": "ProfileOfLine",      # ⌒
    "\u2313": "ProfileOfSurface",   # ⌓
    "\u23e5": "Flatness",           # ⏥
    "\u25b1": "Flatness",           # ▱
    "\u23e4": "Straightness",       # ⏤
    "\u25cb": "Circularity",        # ○
    "\u232d": "Cylindricity",       # ⌭
    "\u23ca": "Perpendicularity",   # ⏊
    "\u27c2": "Perpendicularity",   # ⊥
    "\u2220": "Angularity",         # ∠
    "\u2225": "Parallelism",        # ∥
    "\u2316": "Position",           # ⌖
    "\u2295": "Position",           # ⊕
    "\u25ce": "Concentricity",      # ◎
    "\u232f": "Symmetry",           # ⌯
    "\u2197": "CircularRunout",     # ↗
    "\u2330": "TotalRunout",        # ⌰
}

SPEC_REGEX = re.compile(
    r"\b("
    r"MIL-(?:PRF|DTL|STD|A|C|H|I|S|W)-[A-Z0-9/\-]+"
    r"|AMS(?:-QQ-[A-Z0-9/\-]+|\s+\d{4}[A-Z]?(?:/\d+)?)"
    r"|ASTM\s+[A-Z]\d{3,4}[A-Z]?(?:-\d+)?"
    r"|AWS\s+D\d+\.\d+"
    r"|QQ-[A-Z]-\d+(?:/\d+)?"
    r"|ASME\s+Y14\.\d+(?:M)?(?:-\d{4})?"
    r"|AS91\d{2}"
    r"|NAVSEA\s+[A-Z0-9\-/]+"
    r")\b",
    re.IGNORECASE,
)


def classify_material_family(text: str) -> Tuple[str, str]:
    # Scope to explicit MATERIAL: clause first to avoid matching chemical bath names (e.g. "NICKEL ACETATE" in finish note)
    m_mat_line = re.search(r"MATERIAL\s*:\s*([^\n]+)", text, re.IGNORECASE)
    primary = m_mat_line.group(1) if m_mat_line else text

    def _classify(chunk: str) -> Tuple[str, str]:
        u = chunk.upper()
        # Exclude chemical sealing baths like "NICKEL ACETATE"
        u_clean = re.sub(r"NICKEL\s+ACETATE", "", u)
        has_al = bool(re.search(r"\b(6061|7075|2024|5052|ALUMINUM)\b", u_clean))
        has_poly = bool(re.search(r"\b(POLYAMIDE|PA12|PA6|NYLON|PEEK|ULTEM|POLYMER)\b", u_clean))
        if re.search(r"\b(17-4\s*PH|15-5\s*PH|316L?|304L?|303|CRES|STAINLESS)\b", u_clean):
            m = re.search(r"\b(17-4\s*PH|15-5\s*PH|316L?|304L?|303|STAINLESS[^,\n]*)\b", u_clean)
            return (m.group(1).strip() if m else "STAINLESS", "stainless")
        if re.search(r"\b(TI-6AL-4V|TI\s*6-4|TITANIUM)\b", u_clean):
            return ("Ti-6Al-4V", "titanium")
        if re.search(r"\b(INCONEL\s*718|INCONEL\s*625|NICKEL\s+ALLOY)\b", u_clean):
            m = re.search(r"\b(INCONEL\s*\d+|NICKEL\s+ALLOY[^,\n]*)\b", u_clean)
            return (m.group(1).strip() if m else "INCONEL 718", "nickel")
        if re.search(r"\b(4340|4140|4130|1018|A36|HY-80|HY-100|CARBON STEEL)\b", u_clean):
            m = re.search(r"\b(4340|4140|4130|1018|A36|HY-80|HY-100|CARBON STEEL)\b", u_clean)
            return (m.group(1).strip(), "steel")
        if has_al:
            m = re.search(r"\b(6061-T6|7075-T6|2024-T3|5052-H32|6061|7075|2024)\b", u_clean)
            return (m.group(1) if m else "6061-T6", "aluminum")
        if has_poly:
            m = re.search(r"\b(POLYAMIDE\s*12|PA12|POLYAMIDE\s*6|PA6|PEEK|ULTEM)\b", u_clean)
            return (m.group(1) if m else "PA12", "polymer")
        return ("", "unknown")

    alloy, fam = _classify(primary)
    if fam != "unknown":
        return alloy, fam
    return _classify(text)


def extract_vector_pdf_to_fir(pdf_path: str) -> Tuple[Dict[str, Any], str]:
    """Deterministically extract structured F-IR PartSpec + raw text from a vector engineering PDF."""
    doc = fitz.open(pdf_path)
    full_lines: List[str] = []
    span_records: List[Dict[str, Any]] = []

    for page_idx, page in enumerate(doc, start=1):
        d = page.get_text("dict")
        for b in d.get("blocks", []):
            if b.get("type") != 0:
                continue
            for ln in b.get("lines", []):
                txt = "".join(sp.get("text", "") for sp in ln.get("spans", [])).strip()
                if not txt:
                    continue
                bbox = ln.get("bbox", [0, 0, 0, 0])
                full_lines.append(txt)
                span_records.append(
                    {
                        "page": page_idx,
                        "text": txt,
                        "bbox": {
                            "page": page_idx,
                            "x0": round(bbox[0], 2),
                            "y0": round(bbox[1], 2),
                            "x1": round(bbox[2], 2),
                            "y1": round(bbox[3], 2),
                            "valid": True,
                        },
                    }
                )
    doc.close()
    full_text = "\n".join(full_lines)

    # Part ID & Title
    part_id = os.path.splitext(os.path.basename(pdf_path))[0]
    m_pn = re.search(r"PART NO\.\s*\n\s*([A-Z0-9\-_]+)", full_text)
    if m_pn:
        part_id = m_pn.group(1).strip()

    # Units & Standard Year
    unit_system = "INCH" if "DIMENSIONS ARE IN INCHES" in full_text.upper() else "MM"
    std_year = "ASME_Y14.5_2018"
    if "Y14.5M-2009" in full_text.upper() or "Y14.5-2009" in full_text.upper():
        std_year = "ASME_Y14.5_2009"
    elif "Y14.5M-1994" in full_text.upper() or "Y14.5-1994" in full_text.upper():
        std_year = "ASME_Y14.5_1994"

    # Notes section
    notes: List[str] = []
    n_idx = full_text.find("NOTES:")
    notes_block = full_text[n_idx:] if n_idx != -1 else full_text
    for line in notes_block.splitlines():
        s = line.strip()
        if s and not s.startswith("DISTRIBUTION STATEMENT"):
            notes.append(s)

    mat_alloy, mat_family = classify_material_family(notes_block)

    # Defined single-letter datums standing alone on drawing (excluding border zone grid A-D repeated at edges)
    defined_datums: List[str] = []
    # In DEVCOM/ASME drawings, datum callout boxes appear after views / before NOTES
    # Border letters appear in exact top/bottom sequences D,C,B,A. Detect non-border standalone datum labels A/B/C near middle.
    for rec in span_records:
        t = rec["text"].strip()
        if len(t) == 1 and t in "ABCDEFGHJKLMNPRSTUVWXYZ":
            x0, y0 = rec["bbox"]["x0"], rec["bbox"]["y0"]
            # Exclude sheet border zone labels (extreme left/right/top/bottom margins)
            if 60.0 < x0 < 2300.0 and 60.0 < y0 < 1500.0:
                if t not in defined_datums:
                    defined_datums.append(t)

    # Extract GD&T frames
    gdt_frames: List[Dict[str, Any]] = []
    gdt_idx = 1
    for rec in span_records:
        t = rec["text"]
        for sym, char_name in GDT_UNICODE_MAP.items():
            if sym in t:
                after = t.split(sym, 1)[1].strip()
                diam_zone = ("Ø" in after) or ("∅" in after)
                m_tol = re.search(r"(\d*\.\d+|\d+)", after)
                tol_val = float(m_tol.group(1)) if m_tol else 0.0
                mc = "RFS"
                if "(M)" in after or "Ⓜ" in after:
                    mc = "MMC"
                elif "(L)" in after or "Ⓛ" in after:
                    mc = "LMC"
                rest = after[m_tol.end():] if m_tol else ""
                datum_letters = re.findall(r"\b([A-Z])\b", rest)
                datums = [{"label": dl, "modifier": "RFS"} for dl in datum_letters]
                gdt_frames.append(
                    {
                        "id": f"FCF_{gdt_idx}",
                        "characteristic": char_name,
                        "tolerance_val": tol_val,
                        "unit": unit_system,
                        "diameter_zone": diam_zone,
                        "material_condition": mc,
                        "datums": datums,
                        "target_feature_type": "Plane" if char_name == "Flatness" else "Unknown",
                        "source_text": t,
                        "confidence": 0.99,
                        "status": "PointerCopied",
                        "crop": rec["bbox"],
                    }
                )
                gdt_idx += 1
                break

    # Extract MIL-SPEC / AMS / ASTM / AWS callouts from notes (pointer-copied verbatim)
    mil_specs: List[Dict[str, Any]] = []
    seen_specs = set()
    spec_idx = 1
    for rec in span_records:
        for m in SPEC_REGEX.finditer(rec["text"]):
            raw = m.group(1).strip()
            canon = re.sub(r"\s+", " ", raw.upper())
            # Skip ASME Y14.5 here (captured as standard_year)
            if canon.startswith("ASME Y14.5"):
                continue
            if canon in seen_specs:
                continue
            seen_specs.add(canon)
            mil_specs.append(
                {
                    "id": f"SPEC_{spec_idx}",
                    "raw_code": raw,
                    "canonical_code": canon,
                    "spec_class": "",
                    "type_or_grade": "",
                    "source_text": rec["text"],
                    "confidence": 0.99,
                    "status": "PointerCopied",
                    "crop": rec["bbox"],
                }
            )
            spec_idx += 1

    # Extract hole / drill diameter callouts from text (e.g., "4X \n .134 \n .005 THRU" or "1.6 DRILL ( 0.063 ) -( 2 ) HOLE")
    dimensions: List[Dict[str, Any]] = []
    dim_idx = 1
    # Pattern 1: "1.6 DRILL ( 0.063 ) ... -( 2 ) HOLE"
    for m in re.finditer(
        r"(\d+(?:\.\d+)?)\s*DRILL\s*\(\s*(\d*\.\d+)\s*\)\s*(?:-\(\s*(\d+)\s*\)\s*HOLE)?",
        full_text,
        re.IGNORECASE,
    ):
        drill_mm = float(m.group(1))
        qty = int(m.group(3)) if m.group(3) else 1
        dimensions.append(
            {
                "id": f"DIM_{dim_idx}",
                "dim_type": "Diameter",
                "nominal": drill_mm,
                "tol_plus": 0.10,
                "tol_minus": 0.10,
                "unit": "MM",
                "quantity": qty,
                "is_basic": False,
                "is_reference": False,
                "target_feature_type": "CylinderHole",
                "source_text": m.group(0).replace("\n", " "),
                "confidence": 0.98,
                "status": "PointerCopied",
                "crop": {"page": 1, "x0": 0, "y0": 0, "x1": 0, "y1": 0, "valid": False},
            }
        )
        dim_idx += 1

    # Pattern 2: "4X \n .134 \n .005" (explicit Nx thru-hole callouts)
    for m in re.finditer(
        r"(\d+)\s*[Xx]\s*\n\s*(\.\d+|\d+\.\d+)\s*\n\s*(\.\d+|\d+\.\d+)(?:\s*THRU)?",
        full_text,
    ):
        qty = int(m.group(1))
        nom = float(m.group(2))
        tol = float(m.group(3))
        if 0.02 <= nom <= 4.0 and tol <= 0.05:
            dimensions.append(
                {
                    "id": f"DIM_{dim_idx}",
                    "dim_type": "Diameter",
                    "nominal": nom,
                    "tol_plus": tol,
                    "tol_minus": tol,
                    "unit": unit_system,
                    "quantity": qty,
                    "is_basic": False,
                    "is_reference": False,
                    "target_feature_type": "CylinderHole",
                    "source_text": m.group(0).replace("\n", " "),
                    "confidence": 0.97,
                    "status": "PointerCopied",
                    "crop": {"page": 1, "x0": 0, "y0": 0, "x1": 0, "y1": 0, "valid": False},
                }
            )
            dim_idx += 1

    part_spec = {
        "part_id": part_id,
        "revision": "v3-3",
        "title": os.path.basename(pdf_path),
        "material_alloy": mat_alloy,
        "material_family": mat_family,
        "unit_system": unit_system,
        "standard_year": std_year,
        "defined_datums": defined_datums,
        "dimensions": dimensions,
        "gdt_frames": gdt_frames,
        "mil_specs": mil_specs,
        "notes": notes[:25],
        "m_states": [],
    }
    return part_spec, full_text


def render_and_degrade_crop(
    text: str,
    seed: int = 42,
    stain_occlusion: bool = False,
    blur_sigma: float = 0.0,
    skew_deg: float = 0.0,
    noise_std: float = 0.0,
) -> np.ndarray:
    """Render a realistic legacy engineering callout crop using TrueType CAD sans-serif font + controlled degradation."""
    from PIL import Image, ImageDraw, ImageFont

    rng = np.random.default_rng(seed)
    h, w = 120, 660
    pil_img = Image.new("L", (w, h), 248)
    draw = ImageDraw.Draw(pil_img)
    font = None
    for fpath in [
        "/System/Library/Fonts/Helvetica.ttc",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/System/Library/Fonts/SFNSMono.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/freefont/FreeSans.ttf",
    ]:
        if os.path.exists(fpath):
            try:
                font = ImageFont.truetype(fpath, 38)
                break
            except Exception:
                pass
    if font is None:
        try:
            font = ImageFont.load_default(size=38)
        except TypeError:
            font = ImageFont.load_default()
    draw.text((28, 36), text, fill=12, font=font)
    img = np.array(pil_img, dtype=np.uint8)

    if abs(skew_deg) > 0.01:
        M = cv2.getRotationMatrix2D((w / 2.0, h / 2.0), skew_deg, 1.0)
        img = cv2.warpAffine(img, M, (w, h), borderValue=245)

    if blur_sigma > 0.0:
        k = max(3, int(2 * round(blur_sigma * 2) + 1))
        img = cv2.GaussianBlur(img, (k, k), blur_sigma)

    if noise_std > 0.0:
        noise = rng.normal(0.0, noise_std, size=img.shape)
        img = np.clip(img.astype(np.float32) + noise, 0, 255).astype(np.uint8)

    if stain_occlusion:
        cx = int(w * 0.45)
        cy = int(h * 0.52)
        cv2.ellipse(img, (cx, cy), (155, 42), 8, 0, 360, (32,), -1)
        blot_noise = rng.normal(0.0, 28.0, size=(h, w))
        mask = img < 60
        img[mask] = np.clip(img[mask].astype(np.float32) + blot_noise[mask], 5, 85).astype(np.uint8)

    return img


def ocr_crop_with_abstention(
    img: np.ndarray,
    bbox: Optional[Dict[str, Any]] = None,
    conf_threshold: float = 0.78,
    dark_blot_ratio_thresh: float = 0.22,
) -> Dict[str, Any]:
    """Run local airgapped Tesseract OCR + visual ink-blot/blur detector with calibrated abstention."""
    dark_ratio = float(np.mean(img < 75))
    lap_var = float(cv2.Laplacian(img, cv2.CV_64F).var())

    cache_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), "../../data/cache"))
    os.makedirs(cache_dir, exist_ok=True)
    tmp_png = os.path.join(cache_dir, "printguard_crop.png")
    ok = cv2.imwrite(tmp_png, img)
    if not ok:
        raise RuntimeError(f"cv2.imwrite failed for {tmp_png}")
    proc = subprocess.run(
        ["tesseract", tmp_png, "stdout", "--psm", "7", "tsv"],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    words: List[str] = []
    confs: List[float] = []
    for line in proc.stdout.splitlines()[1:]:
        parts = line.split("\t")
        if len(parts) >= 12 and parts[11].strip():
            try:
                c = float(parts[10]) / 100.0
            except ValueError:
                c = 0.0
            if c >= 0.0:
                w_clean = parts[11].strip().replace("\u2014", "-").replace("\u2013", "-")
                words.append(w_clean)
                confs.append(c)

    extracted = " ".join(words).strip()
    mean_conf = float(np.mean(confs)) if confs else 0.0
    min_conf = float(np.min(confs)) if confs else 0.0

    abstain_reasons: List[str] = []
    if dark_ratio >= dark_blot_ratio_thresh:
        abstain_reasons.append(f"ink_blot_occlusion={dark_ratio:.2f}")
    if lap_var < 25.0:
        abstain_reasons.append(f"severe_blur_lapvar={lap_var:.1f}")
    if not extracted or min_conf < conf_threshold or mean_conf < conf_threshold:
        abstain_reasons.append(f"low_ocr_conf(mean={mean_conf:.2f},min={min_conf:.2f})")

    abstained = len(abstain_reasons) > 0
    return {
        "text": extracted,
        "mean_conf": round(mean_conf, 4),
        "min_conf": round(min_conf, 4),
        "dark_ratio": round(dark_ratio, 4),
        "lap_var": round(lap_var, 2),
        "status": "Abstained" if abstained else "PointerCopied",
        "abstain_reasons": abstain_reasons,
        "crop": bbox or {"page": 1, "x0": 0.0, "y0": 0.0, "x1": float(img.shape[1]), "y1": float(img.shape[0]), "valid": True},
    }
