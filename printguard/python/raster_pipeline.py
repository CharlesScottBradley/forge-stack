"""Full-page airgapped legacy/scanned PDF rasterization, OpenCV deskew, region tiling, and calibrated abstention."""

from __future__ import annotations

import os
import subprocess
from typing import Any, Dict, List, Optional, Tuple

import cv2
import fitz
import numpy as np


def render_pdf_page_to_gray(pdf_path: str, page_index: int = 0, dpi: int = 200) -> np.ndarray:
    doc = fitz.open(pdf_path)
    page = doc[page_index]
    mat = fitz.Matrix(dpi / 72.0, dpi / 72.0)
    pix = page.get_pixmap(matrix=mat, colorspace=fitz.csGRAY)
    img = np.frombuffer(pix.samples, dtype=np.uint8).reshape(pix.height, pix.width).copy()
    doc.close()
    return img


def degrade_full_page_scan(
    img: np.ndarray,
    seed: int = 42,
    skew_deg: float = 1.2,
    noise_std: float = 8.0,
    stain_boxes: Optional[List[Tuple[float, float, float, float]]] = None,
) -> np.ndarray:
    """Apply realistic legacy microfilm/xerox scan degradation to a full engineering drawing page.

    stain_boxes: list of normalized (x0, y0, x1, y1) regions in [0, 1] to occlude with dark ink/coffee blot.
    """
    rng = np.random.default_rng(seed)
    h, w = img.shape
    out = img.copy()

    if abs(skew_deg) > 0.01:
        M = cv2.getRotationMatrix2D((w / 2.0, h / 2.0), skew_deg, 1.0)
        out = cv2.warpAffine(out, M, (w, h), borderValue=245)

    if noise_std > 0.0:
        n = rng.normal(0.0, noise_std, size=out.shape)
        out = np.clip(out.astype(np.float32) + n, 0, 255).astype(np.uint8)

    if stain_boxes:
        for (nx0, ny0, nx1, ny1) in stain_boxes:
            cx = int(((nx0 + nx1) * 0.5) * w)
            cy = int(((ny0 + ny1) * 0.5) * h)
            rx = max(15, int(((nx1 - nx0) * 0.5) * w))
            ry = max(15, int(((ny1 - ny0) * 0.5) * h))
            cv2.ellipse(out, (cx, cy), (rx, ry), 7, 0, 360, (28,), -1)
            mask = out < 55
            blot_n = rng.normal(0.0, 22.0, size=out.shape)
            out[mask] = np.clip(out[mask].astype(np.float32) + blot_n[mask], 5, 75).astype(np.uint8)

    return out


def deskew_drawing_image(img: np.ndarray) -> Tuple[np.ndarray, float]:
    """Estimate and correct small page skew using dominant horizontal drawing-border Hough lines."""
    edges = cv2.Canny(img, 50, 150, apertureSize=3)
    lines = cv2.HoughLinesP(edges, 1, np.pi / 1800.0, threshold=180, minLineLength=img.shape[1] // 6, maxLineGap=25)
    angles: List[float] = []
    if lines is not None:
        for l in lines.reshape(-1, 4):
            x1, y1, x2, y2 = l
            dx, dy = x2 - x1, y2 - y1
            if abs(dx) > abs(dy) * 5:
                ang = float(np.degrees(np.arctan2(dy, dx)))
                if abs(ang) <= 5.0:
                    angles.append(ang)
    if not angles:
        return img, 0.0
    med_angle = float(np.median(angles))
    if abs(med_angle) < 0.08:
        return img, 0.0
    h, w = img.shape
    M = cv2.getRotationMatrix2D((w / 2.0, h / 2.0), med_angle, 1.0)
    corrected = cv2.warpAffine(img, M, (w, h), borderValue=245)
    return corrected, round(med_angle, 3)


def ocr_tile_with_abstention(
    tile: np.ndarray,
    tile_name: str,
    page: int,
    origin_xy: Tuple[int, int],
    psm: int = 6,
    blot_ratio_thresh: float = 0.05,
    conf_thresh: float = 0.55,
    check_ocr_conf: bool = True,
) -> Dict[str, Any]:
    """Run local Tesseract on a drawing region tile and detect ink-blot / blur / low-OCR abstentions."""
    th, tw = tile.shape
    ox, oy = origin_xy

    # Morphological opening with large ellipse isolates solid ink/coffee blots without triggering on thin CAD lines
    binary_dark = (tile < 80).astype(np.uint8) * 255
    kernel = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (23, 23))
    solid_blots = cv2.morphologyEx(binary_dark, cv2.MORPH_OPEN, kernel)
    blot_area_ratio = float(np.mean(solid_blots > 0))
    lap_var = float(cv2.Laplacian(tile, cv2.CV_64F).var())

    cache_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), "../../data/cache"))
    os.makedirs(cache_dir, exist_ok=True)
    tmp_png = os.path.join(cache_dir, f"tile_{tile_name}.png")
    cv2.imwrite(tmp_png, tile)

    proc = subprocess.run(
        ["tesseract", tmp_png, "stdout", "--psm", str(psm), "tsv"],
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
                words.append(parts[11].strip().replace("\u2014", "-").replace("\u2013", "-"))
                confs.append(c)

    text = " ".join(words).strip()
    mean_conf = float(np.mean(confs)) if confs else 0.0

    reasons: List[str] = []
    if blot_area_ratio >= blot_ratio_thresh:
        reasons.append(f"solid_ink_blot={blot_area_ratio:.3f}")
    if lap_var < 20.0:
        reasons.append(f"severe_blur={lap_var:.1f}")
    if check_ocr_conf and words and mean_conf < conf_thresh:
        reasons.append(f"low_ocr_conf={mean_conf:.2f}")

    return {
        "tile": tile_name,
        "text": text,
        "word_count": len(words),
        "mean_conf": round(mean_conf, 4),
        "blot_area_ratio": round(blot_area_ratio, 4),
        "lap_var": round(lap_var, 1),
        "abstained": len(reasons) > 0,
        "reasons": reasons,
        "bbox": {"page": page, "x0": float(ox), "y0": float(oy), "x1": float(ox + tw), "y1": float(oy + th), "valid": True},
    }


def ingest_full_page_raster(img: np.ndarray, page: int = 1) -> Dict[str, Any]:
    """Deskew a full scanned drawing page, tile key ASME D-size zones, and run calibrated abstention."""
    deskewed, est_skew = deskew_drawing_image(img)
    h, w = deskewed.shape

    # (name, (nx0, ny0, nx1, ny1), psm, check_ocr_conf)
    zones = [
        ("notes_left", (0.02, 0.45, 0.55, 0.96), 6, True),
        ("title_block", (0.55, 0.65, 0.98, 0.97), 11, False),
        ("upper_views", (0.04, 0.04, 0.96, 0.50), 11, False),
    ]

    tile_results = []
    abstained_regions = []
    combined_text_parts = []

    for zname, (nx0, ny0, nx1, ny1), psm, chk_conf in zones:
        x0, y0, x1, y1 = int(nx0 * w), int(ny0 * h), int(nx1 * w), int(ny1 * h)
        tile = deskewed[y0:y1, x0:x1]
        tr = ocr_tile_with_abstention(tile, zname, page=page, origin_xy=(x0, y0), psm=psm, check_ocr_conf=chk_conf)
        tile_results.append(tr)
        if tr["abstained"]:
            abstained_regions.append(
                {"tile": zname, "reasons": tr["reasons"], "bbox": tr["bbox"]}
            )
        if tr["text"]:
            combined_text_parts.append(f"[{zname}]\n{tr['text']}")

    return {
        "page": page,
        "image_wh": [w, h],
        "estimated_skew_deg": est_skew,
        "abstained_tile_count": len(abstained_regions),
        "abstained_regions": abstained_regions,
        "tiles": tile_results,
        "combined_text": "\n".join(combined_text_parts),
    }
