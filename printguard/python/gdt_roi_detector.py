"""Zero-leakage ASME Y14.5 GD&T Feature Control Frame & Datum ROI Detector.

Combines:
  1. Multi-scale grayscale oriented-compartment topology detection (handles both
     horizontal 2D orthographic drawings and angled/isometric 3D MBE PMI views per
     ASME Y14.41 without relying on color ink).
  2. A compact local classifier trained strictly on 100% programmatically
     synthesized ASME Y14.5 callout crops and negative drawing clutter (zero
     NIST/DEVCOM training pixels) to reject title-block borders and part geometry.
  3. 400-DPI crop extraction with automatic deskew/rectification of tilted FCFs
     so local VLMs read upright, razor-sharp geometric tolerance symbols.
"""

from __future__ import annotations

import math
import os
import random
from dataclasses import dataclass
from typing import Any, Dict, List, Optional, Tuple

import cv2
import numpy as np
import pymupdf as fitz

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
DEFAULT_MODEL_PATH = os.path.join(REPO_ROOT, "data/locked/gdt_roi_classifier.npz")


@dataclass
class DetectedROI:
    page_index: int
    kind: str  # "fcf_cluster" | "datum_box"
    # Normalized coordinates on the page [0..1]
    nx0: float
    ny0: float
    nx1: float
    ny1: float
    angle_deg: float  # dominant tilt angle in degrees (0 = horizontal)
    compartment_count: int
    ml_score: float


# ---------------------------------------------------------------------------
# 1. Pure-Synthetic ASME Y14.5 Training Data Generator (ZERO Real Test Pixels)
# ---------------------------------------------------------------------------

def _draw_synthetic_fcf_crop(rng: random.Random, w: int = 160, h: int = 64) -> np.ndarray:
    """Synthesize a grayscale ASME Y14.5 Feature Control Frame or Datum Box crop."""
    img = np.full((h, w), rng.randint(235, 255), dtype=np.uint8)
    ink = rng.randint(15, 90)
    thick = rng.choice([1, 1, 2])

    is_datum_only = rng.random() < 0.22
    if is_datum_only:
        side = rng.randint(18, 30)
        cx, cy = w // 2 + rng.randint(-12, 12), h // 2 + rng.randint(-6, 6)
        x0, y0 = max(4, cx - side // 2), max(4, cy - side // 2)
        cv2.rectangle(img, (x0, y0), (x0 + side, y0 + side), ink, thick)
        ch = rng.choice("ABCDEFGHJKLMNP")
        cv2.putText(img, ch, (x0 + 4, y0 + side - 5), cv2.FONT_HERSHEY_SIMPLEX, 0.55, ink, 1, cv2.LINE_AA)
        # Leader stem + triangle
        cv2.line(img, (x0 + side // 2, y0), (x0 + side // 2, max(2, y0 - 12)), ink, 1)
    else:
        n_cells = rng.randint(2, 5)
        box_h = rng.randint(16, 26)
        cell_ws = [rng.randint(18, 24), rng.randint(36, 56)] + [rng.randint(14, 22) for _ in range(n_cells - 2)]
        total_w = sum(cell_ws)
        if total_w > w - 16:
            scale = (w - 16) / float(total_w)
            cell_ws = [max(10, int(cw * scale)) for cw in cell_ws]
            total_w = sum(cell_ws)
        x0 = max(6, (w - total_w) // 2 + rng.randint(-6, 6))
        y0 = max(14, (h - box_h) // 2 + rng.randint(-4, 6))
        cv2.rectangle(img, (x0, y0), (x0 + total_w, y0 + box_h), ink, thick)

        cur_x = x0
        for ci, cw in enumerate(cell_ws):
            if ci > 0:
                cv2.line(img, (cur_x, y0), (cur_x, y0 + box_h), ink, thick)
            if ci == 0:
                # Geometric symbol glyph (crosshair, perp, flatness, profile, runout)
                gx, gy = cur_x + cw // 2, y0 + box_h // 2
                r = max(3, min(cw, box_h) // 3)
                sym = rng.randint(0, 4)
                if sym == 0:
                    cv2.circle(img, (gx, gy), r, ink, 1)
                    cv2.line(img, (gx - r - 2, gy), (gx + r + 2, gy), ink, 1)
                    cv2.line(img, (gx, gy - r - 2), (gx, gy + r + 2), ink, 1)
                elif sym == 1:
                    cv2.line(img, (gx - r, gy + r // 2), (gx + r, gy + r // 2), ink, 1)
                    cv2.line(img, (gx, gy + r // 2), (gx, gy - r), ink, 1)
                elif sym == 2:
                    cv2.ellipse(img, (gx, gy + 2), (r, r), 0, 180, 360, ink, 1)
                    cv2.line(img, (gx - r, gy + 2), (gx + r, gy + 2), ink, 1)
                elif sym == 3:
                    pts = np.array([[gx - r, gy + r // 2], [gx - r // 3, gy - r // 2], [gx + r, gy - r // 2], [gx + r // 3, gy + r // 2]])
                    cv2.polylines(img, [pts], True, ink, 1)
                else:
                    cv2.line(img, (gx - r, gy + r), (gx + r, gy - r), ink, 1)
                    cv2.line(img, (gx - r + 4, gy + r), (gx + r + 4, gy - r), ink, 1)
            elif ci == 1:
                txt = rng.choice(["0.25", "0.05", "1.5", "0.5", "0.015", "0.1"])
                cv2.putText(img, txt, (cur_x + 3, y0 + box_h - 4), cv2.FONT_HERSHEY_SIMPLEX, 0.42, ink, 1, cv2.LINE_AA)
            else:
                lbl = rng.choice("ABCDEFGHJK")
                cv2.putText(img, lbl, (cur_x + 4, y0 + box_h - 4), cv2.FONT_HERSHEY_SIMPLEX, 0.45, ink, 1, cv2.LINE_AA)
            cur_x += cw

        # Optional dimension line above FCF
        if rng.random() < 0.6:
            dim_txt = rng.choice(["2X 12 +-0.1", "4X 0.50", "22 +-0.1", "0.812"])
            cv2.putText(img, dim_txt, (x0, max(10, y0 - 4)), cv2.FONT_HERSHEY_SIMPLEX, 0.36, ink, 1, cv2.LINE_AA)

    # Apply random isometric shear (models 3D Y14.41 MBE PMI frames after deskewing), zoom, and margin variation
    if rng.random() < 0.55:
        sh = rng.uniform(-0.48, 0.48)
        Ms = np.array([[1.0, sh, -sh * h / 2.0], [0.0, 1.0, 0.0]], dtype=np.float32)
        img = cv2.warpAffine(img, Ms, (w, h), borderValue=int(img[0, 0]))
    if rng.random() < 0.45:
        ang = rng.uniform(-10.0, 10.0)
        M = cv2.getRotationMatrix2D((w / 2.0, h / 2.0), ang, rng.uniform(0.75, 1.12))
        img = cv2.warpAffine(img, M, (w, h), borderValue=int(img[0, 0]))
    # Optional background shading (models FCF drawn over shaded 3D CAD face)
    if rng.random() < 0.25:
        shade = rng.randint(185, 225)
        img = np.minimum(img, np.full_like(img, shade))
        cv2.line(img, (0, rng.randint(0, h)), (w, rng.randint(0, h)), ink, 1)

    # Optional light scan noise / blur
    if rng.random() < 0.35:
        noise = np.random.default_rng(rng.randint(0, 100000)).normal(0, rng.uniform(2.0, 9.0), img.shape)
        img = np.clip(img.astype(np.float32) + noise, 0, 255).astype(np.uint8)
    if rng.random() < 0.25:
        img = cv2.GaussianBlur(img, (3, 3), 0.6)
    return img


def _draw_synthetic_negative_crop(rng: random.Random, w: int = 160, h: int = 64) -> np.ndarray:
    """Synthesize negative drawing clutter (part edges, circles, hatching, title text, empty)."""
    bg = rng.randint(215, 255)
    img = np.full((h, w), bg, dtype=np.uint8)
    ink = rng.randint(15, 100)
    kind = rng.randint(0, 5)

    if kind == 0:
        # Part geometry polygon / shaded interior
        pts = np.array([[rng.randint(5, 40), rng.randint(5, 25)],
                        [rng.randint(90, 155), rng.randint(5, 30)],
                        [rng.randint(100, 155), rng.randint(40, 60)],
                        [rng.randint(5, 60), rng.randint(38, 60)]], dtype=np.int32)
        if rng.random() < 0.5:
            cv2.fillPoly(img, [pts], rng.randint(170, 225))
        cv2.polylines(img, [pts], True, ink, rng.choice([1, 2]))
    elif kind == 1:
        # Concentric holes / bolts / part fillets
        for _ in range(rng.randint(1, 3)):
            cx, cy = rng.randint(25, w - 25), rng.randint(15, h - 15)
            r = rng.randint(6, 22)
            cv2.circle(img, (cx, cy), r, ink, rng.choice([1, 2]))
            if rng.random() < 0.5:
                cv2.circle(img, (cx, cy), max(3, r // 2), ink, 1)
    elif kind == 2:
        # Plain note paragraph text (no FCF boxes)
        for row in range(rng.randint(1, 3)):
            txt = rng.choice(["NOTES UNLESS OTHERWISE", "ASME Y14.5M APPLIES", "BREAK ALL SHARP EDGES", "DIMENSIONS IN INCHES"])
            cv2.putText(img, txt[:rng.randint(12, len(txt))], (4, 16 + row * 18), cv2.FONT_HERSHEY_SIMPLEX, 0.36, ink, 1, cv2.LINE_AA)
    elif kind == 3:
        # Cross-hatching / diagonal ribs
        step = rng.randint(6, 14)
        for x in range(-h, w + h, step):
            cv2.line(img, (x, 0), (x + h, h), ink, 1)
    elif kind == 4:
        # Single long border / empty title-block corner
        cv2.rectangle(img, (2, 2), (w - 3, h - 3), ink, rng.choice([1, 2]))
        if rng.random() < 0.4:
            cv2.line(img, (0, h // 2), (w, h // 2), ink, 1)
    else:
        # Random sparse lines / leader arrows
        for _ in range(rng.randint(1, 4)):
            cv2.line(img, (rng.randint(0, w), rng.randint(0, h)), (rng.randint(0, w), rng.randint(0, h)), ink, 1)

    if rng.random() < 0.3:
        noise = np.random.default_rng(rng.randint(0, 100000)).normal(0, rng.uniform(2.0, 8.0), img.shape)
        img = np.clip(img.astype(np.float32) + noise, 0, 255).astype(np.uint8)
    return img


def _extract_crop_features(crop_gray: np.ndarray) -> np.ndarray:
    """Compute a compact 296-D invariant descriptor (spatial ink + Sobel edge + compartment projections)."""
    if crop_gray.size == 0:
        return np.zeros(296, dtype=np.float32)
    rs = cv2.resize(crop_gray, (64, 32), interpolation=cv2.INTER_AREA).astype(np.float32) / 255.0
    # Invert so ink strokes are bright [0..1]
    inv = np.clip(1.0 - rs, 0.0, 1.0)
    # Normalize contrast
    p95 = float(np.percentile(inv, 95))
    if p95 > 0.05:
        inv = np.clip(inv / p95, 0.0, 1.0)

    # 1. Downsampled 16x8 ink map (128 dims)
    ink_grid = cv2.resize(inv, (16, 8), interpolation=cv2.INTER_AREA).reshape(-1)
    # 2. Horizontal and vertical Sobel edge maps downsampled to 8x4 each (64 dims)
    gx = np.abs(cv2.Sobel(inv, cv2.CV_32F, 1, 0, ksize=3))
    gy = np.abs(cv2.Sobel(inv, cv2.CV_32F, 0, 1, ksize=3))
    gx_grid = cv2.resize(gx, (8, 4), interpolation=cv2.INTER_AREA).reshape(-1)
    gy_grid = cv2.resize(gy, (8, 4), interpolation=cv2.INTER_AREA).reshape(-1)
    # 3. Row and column ink & vertical-divider projections (32 + 64 = 96 dims)
    row_proj = inv.mean(axis=1)  # 32
    col_proj = gx.mean(axis=0)   # 64 (vertical compartment dividers spike here)
    # 4. Scalar structural summary stats (8 dims)
    stats = np.array([
        float(inv.mean()),
        float(inv.std()),
        float(gx.mean()),
        float(gy.mean()),
        float(np.percentile(gy.mean(axis=1), 90)),  # top/bottom frame border strength
        float(np.percentile(gx.mean(axis=0), 90)),  # vertical divider strength
        float(np.mean((inv > 0.35))),
        float((gx.mean() + 1e-4) / (gy.mean() + 1e-4)),
    ], dtype=np.float32)

    feat = np.concatenate([ink_grid, gx_grid, gy_grid, row_proj, col_proj, stats]).astype(np.float32)
    return feat


class SyntheticFCFClassifier:
    """Lightweight 2-layer MLP trained strictly on 100% synthetic ASME Y14.5 crops.

    Trains on Apple Silicon MLX (when available) or NumPy SGD, and runs forward
    inference in pure NumPy (<0.05 ms/crop) so it works identically on macOS and Linux.
    """

    def __init__(self, weights: Optional[Dict[str, np.ndarray]] = None):
        self.weights = weights or {}

    @classmethod
    def train_synthetic(cls, n_pos: int = 750, n_neg: int = 750, seed: int = 2026) -> Tuple["SyntheticFCFClassifier", Dict[str, float]]:
        rng = random.Random(seed)
        X_list: List[np.ndarray] = []
        y_list: List[float] = []
        for _ in range(n_pos):
            X_list.append(_extract_crop_features(_draw_synthetic_fcf_crop(rng)))
            y_list.append(1.0)
        for _ in range(n_neg):
            X_list.append(_extract_crop_features(_draw_synthetic_negative_crop(rng)))
            y_list.append(0.0)

        X = np.stack(X_list, axis=0).astype(np.float32)
        y = np.array(y_list, dtype=np.float32)

        # Deterministic train/val split (80/20)
        idx = np.arange(len(y))
        np.random.default_rng(seed).shuffle(idx)
        X, y = X[idx], y[idx]
        split = int(0.8 * len(y))
        X_tr, y_tr = X[:split], y[:split]
        X_va, y_va = X[split:], y[split:]

        mu = X_tr.mean(axis=0, keepdims=True)
        sd = X_tr.std(axis=0, keepdims=True) + 1e-5
        X_tr_n = (X_tr - mu) / sd
        X_va_n = (X_va - mu) / sd

        d_in, d_hid = X_tr_n.shape[1], 48
        np_rng = np.random.default_rng(seed)
        W1 = (np_rng.normal(0, math.sqrt(2.0 / d_in), (d_in, d_hid))).astype(np.float32)
        b1 = np.zeros((1, d_hid), dtype=np.float32)
        W2 = (np_rng.normal(0, math.sqrt(2.0 / d_hid), (d_hid, 1))).astype(np.float32)
        b2 = np.zeros((1, 1), dtype=np.float32)

        # Prefer MLX autodiff on Apple Silicon; fall back cleanly to NumPy backprop on Linux
        try:
            import mlx.core as mx  # type: ignore

            mW1, mb1 = mx.array(W1), mx.array(b1)
            mW2, mb2 = mx.array(W2), mx.array(b2)
            mX, my = mx.array(X_tr_n), mx.array(y_tr[:, None])

            def loss_fn(pW1, pb1, pW2, pb2):
                h1 = mx.maximum(mX @ pW1 + pb1, 0.0)
                logits = h1 @ pW2 + pb2
                bce = mx.mean(mx.maximum(logits, 0.0) - logits * my + mx.log(1.0 + mx.exp(-mx.abs(logits))))
                reg = 1e-3 * (mx.mean(pW1 * pW1) + mx.mean(pW2 * pW2))
                return bce + reg

            grad_fn = mx.grad(loss_fn, argnums=(0, 1, 2, 3))
            lr = 0.08
            for _epoch in range(180):
                gW1, gb1, gW2, gb2 = grad_fn(mW1, mb1, mW2, mb2)
                mW1 = mW1 - lr * gW1
                mb1 = mb1 - lr * gb1
                mW2 = mW2 - lr * gW2
                mb2 = mb2 - lr * gb2
                mx.eval(mW1, mb1, mW2, mb2)
            W1, b1, W2, b2 = np.array(mW1), np.array(mb1), np.array(mW2), np.array(mb2)
        except Exception:
            lr = 0.08
            yt = y_tr[:, None]
            n = float(len(y_tr))
            for _epoch in range(180):
                z1 = X_tr_n @ W1 + b1
                h1 = np.maximum(z1, 0.0)
                logits = h1 @ W2 + b2
                probs = 1.0 / (1.0 + np.exp(-np.clip(logits, -20.0, 20.0)))
                dlog = (probs - yt) / n
                dW2 = h1.T @ dlog + 2e-3 * W2 / W2.size
                db2 = dlog.sum(axis=0, keepdims=True)
                dh1 = (dlog @ W2.T) * (z1 > 0)
                dW1 = X_tr_n.T @ dh1 + 2e-3 * W1 / W1.size
                db1 = dh1.sum(axis=0, keepdims=True)
                W1 -= lr * dW1
                b1 -= lr * db1
                W2 -= lr * dW2
                b2 -= lr * db2

        clf = cls({"W1": W1, "b1": b1, "W2": W2, "b2": b2, "mu": mu, "sd": sd})
        val_probs = clf.predict_batch_features(X_va)
        preds = (val_probs >= 0.5).astype(np.float32)
        tp = int(np.sum((preds == 1) & (y_va == 1)))
        fp = int(np.sum((preds == 1) & (y_va == 0)))
        tn = int(np.sum((preds == 0) & (y_va == 0)))
        fn = int(np.sum((preds == 0) & (y_va == 1)))
        metrics = {
            "val_accuracy": round((tp + tn) / max(1, len(y_va)), 4),
            "val_precision": round(tp / max(1, tp + fp), 4),
            "val_recall": round(tp / max(1, tp + fn), 4),
            "n_train": int(len(y_tr)),
            "n_val": int(len(y_va)),
        }
        return clf, metrics

    def save(self, path: str = DEFAULT_MODEL_PATH) -> None:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        np.savez_compressed(path, **self.weights)

    @classmethod
    def load_or_train(cls, path: str = DEFAULT_MODEL_PATH) -> "SyntheticFCFClassifier":
        if os.path.exists(path):
            data = np.load(path)
            return cls({k: data[k] for k in data.files})
        clf, _ = cls.train_synthetic()
        clf.save(path)
        return clf

    def predict_batch_features(self, X: np.ndarray) -> np.ndarray:
        Xn = (X - self.weights["mu"]) / self.weights["sd"]
        h1 = np.maximum(Xn @ self.weights["W1"] + self.weights["b1"], 0.0)
        logits = (h1 @ self.weights["W2"] + self.weights["b2"]).reshape(-1)
        return 1.0 / (1.0 + np.exp(-np.clip(logits, -20.0, 20.0)))

    def score_crop(self, crop_gray: np.ndarray) -> float:
        feat = _extract_crop_features(crop_gray)[None, :]
        return float(self.predict_batch_features(feat)[0])


# ---------------------------------------------------------------------------
# 2. Multi-Scale Oriented Compartment Topology Proposer (Grayscale, Angle-Agnostic)
# ---------------------------------------------------------------------------

def _quad_parallelogram_info(cnt: np.ndarray) -> Optional[Dict[str, Any]]:
    """Test whether a contour is a convex 4-gon parallelogram (works for horizontal AND isometric FCF cells)."""
    peri = cv2.arcLength(cnt, True)
    if peri < 20.0:
        return None
    approx = cv2.approxPolyDP(cnt, 0.038 * peri, True)
    if len(approx) != 4 or not cv2.isContourConvex(approx):
        return None
    pts = approx.reshape(4, 2).astype(np.float32)
    area = float(cv2.contourArea(cnt))
    q_area = float(cv2.contourArea(pts))
    if q_area <= 1.0 or (area / q_area) < 0.84:
        return None

    # Edge vectors and lengths
    edges = [pts[(i + 1) % 4] - pts[i] for i in range(4)]
    lens = [float(np.linalg.norm(e)) for e in edges]
    if min(lens) < 6.0:
        return None

    # Opposite edges must be roughly equal length (parallelogram property)
    if max(lens[0], lens[2]) / max(1.0, min(lens[0], lens[2])) > 1.32:
        return None
    if max(lens[1], lens[3]) / max(1.0, min(lens[1], lens[3])) > 1.32:
        return None

    # Opposite edges must be roughly anti-parallel (dot product of normalized vectors <= -0.88)
    for a, b in ((0, 2), (1, 3)):
        va = edges[a] / lens[a]
        vb = edges[b] / lens[b]
        if float(np.dot(va, vb)) > -0.86:
            return None

    # Interior angles must not be razor-thin slivers (sin(theta) >= 0.55 => angles between ~33 and ~147 deg)
    v0 = edges[0] / lens[0]
    v1 = edges[1] / lens[1]
    sin_ang = abs(float(v0[0] * v1[1] - v0[1] * v1[0]))
    if sin_ang < 0.55:
        return None

    # Determine the two side lengths and the baseline angle of the more-horizontal pair of edges
    pair_a_len = 0.5 * (lens[0] + lens[2])
    pair_b_len = 0.5 * (lens[1] + lens[3])
    ang_a = math.degrees(math.atan2(float(edges[0][1]), float(edges[0][0])))
    ang_b = math.degrees(math.atan2(float(edges[1][1]), float(edges[1][0])))

    def wrap90(a: float) -> float:
        while a > 90.0:
            a -= 180.0
        while a <= -90.0:
            a += 180.0
        return a

    ang_a = wrap90(ang_a)
    ang_b = wrap90(ang_b)
    # The text-baseline edge is the one closer to horizontal (|angle| <= 50 deg)
    if abs(ang_a) <= abs(ang_b):
        base_ang = ang_a
        base_len = pair_a_len
        cell_h = pair_b_len * sin_ang
    else:
        base_ang = ang_b
        base_len = pair_b_len
        cell_h = pair_a_len * sin_ang

    cx = float(pts[:, 0].mean())
    cy = float(pts[:, 1].mean())
    x, y, bw, bh = cv2.boundingRect(pts)
    return {
        "pts": pts,
        "cx": cx,
        "cy": cy,
        "base_len": float(base_len),
        "cell_h": float(cell_h),
        "long_s": float(max(pair_a_len, pair_b_len)),
        "short_s": float(min(pair_a_len, pair_b_len)),
        "ang": float(base_ang),
        "box": (x, y, x + bw, y + bh),
        "area": q_area,
    }


def _crop_and_rectify(
    bgr: np.ndarray,
    nx0: float,
    ny0: float,
    nx1: float,
    ny1: float,
    angle_deg: float,
    pad_frac: float = 0.22,
) -> np.ndarray:
    """Extract a high-res crop and deskew tilted isometric callouts back to horizontal."""
    H, W = bgr.shape[:2]
    bw = max(1.0, (nx1 - nx0) * W)
    bh = max(1.0, (ny1 - ny0) * H)
    # Generous padding above/below to capture attached dimension line & datum triangle
    pad_x = max(20, int(bw * pad_frac + bh * 0.35))
    pad_y = max(28, int(bh * 0.70 + bw * 0.14))

    x0 = max(0, int(nx0 * W) - pad_x)
    y0 = max(0, int(ny0 * H) - pad_y)
    x1 = min(W, int(nx1 * W) + pad_x)
    y1 = min(H, int(ny1 * H) + pad_y)
    crop = bgr[y0:y1, x0:x1]
    if crop.size == 0:
        return crop

    # Deskew isometric / angled FCFs (|angle| between 6 and 52 degrees)
    # In image coords (Y down), a baseline rising left->right has angle_deg < 0 (e.g. -30 deg).
    # cv2.getRotationMatrix2D rotates CCW for positive angles (bringing +Y toward +X, i.e., clockwise visually?
    # Wait: OpenCV affine rotates (1,0)->(cos a, -sin a), so positive `a` lifts the right side UP (CCW).
    # Therefore rotating by `angle_deg` (negative when right side is UP) rotates CW and brings it flat to 0 deg!
    if 6.0 <= abs(angle_deg) <= 52.0:
        ch, cw = crop.shape[:2]
        diag = int(math.hypot(cw, ch)) + 20
        canvas = np.full((diag, diag, 3), 255, dtype=np.uint8)
        ox = (diag - cw) // 2
        oy = (diag - ch) // 2
        canvas[oy : oy + ch, ox : ox + cw] = crop
        M = cv2.getRotationMatrix2D((diag / 2.0, diag / 2.0), angle_deg, 1.0)
        rot = cv2.warpAffine(canvas, M, (diag, diag), borderValue=(255, 255, 255))
        g = cv2.cvtColor(rot, cv2.COLOR_BGR2GRAY)
        ys, xs = np.where(g < 245)
        if len(xs) > 0 and len(ys) > 0:
            tx0 = max(0, int(xs.min()) - 14)
            ty0 = max(0, int(ys.min()) - 14)
            tx1 = min(diag, int(xs.max()) + 14)
            ty1 = min(diag, int(ys.max()) + 14)
            rot = rot[ty0:ty1, tx0:tx1]
        return rot

    return crop


def detect_gdt_rois_on_gray(
    gray: np.ndarray,
    page_index: int = 0,
    classifier: Optional[SyntheticFCFClassifier] = None,
    ml_threshold: float = 0.22,
    max_rois: int = 18,
) -> List[DetectedROI]:
    """Detect ASME Y14.5 Feature Control Frames and Datum Boxes on any grayscale drawing page.

    Uses convex 4-gon parallelogram detection on inverted stroke masks + interior-ink
    verification (eliminating text letter holes and empty part geometry), followed by
    oriented adjacency clustering and zero-leakage synthetic ML scoring.
    """
    H, W = gray.shape[:2]
    if H < 200 or W < 200:
        return []

    if classifier is None:
        classifier = SyntheticFCFClassifier.load_or_train()

    # Thin-stroke extraction (captures dark black & mid-gray CAD annotation strokes while ignoring pale shading)
    # Local background subtraction isolates strokes even when FCFs overlap lightly shaded 3D model faces!
    bg = cv2.medianBlur(gray, 21)
    diff = cv2.subtract(bg, gray)
    stroke_mask = ((diff > 18) | (gray < 145)).astype(np.uint8) * 255
    # Gently seal 1px anti-aliased line breaks without flooding small cells
    k_cross = cv2.getStructuringElement(cv2.MORPH_CROSS, (3, 3))
    stroke_sealed = cv2.dilate(stroke_mask, k_cross, iterations=1)

    # Invert so enclosed cell interiors become white connected regions!
    interiors = cv2.bitwise_not(stroke_sealed)
    contours, _ = cv2.findContours(interiors, cv2.RETR_LIST, cv2.CHAIN_APPROX_SIMPLE)

    min_cell_h = max(12.0, H * 0.011)
    max_cell_h = H * 0.050
    max_cell_w = W * 0.16

    cells: List[Dict[str, Any]] = []
    for cnt in contours:
        area = cv2.contourArea(cnt)
        if area < (min_cell_h * min_cell_h * 0.55) or area > (max_cell_w * max_cell_h * 1.15):
            continue
        info = _quad_parallelogram_info(cnt)
        if info is None:
            continue
        if info["cell_h"] < min_cell_h or info["cell_h"] > max_cell_h:
            continue
        if info["long_s"] > max_cell_w or (info["long_s"] / max(1.0, info["short_s"])) > 8.5:
            continue

        x0, y0, x1, y1 = info["box"]
        if x0 < W * 0.015 or y0 < H * 0.015 or x1 > W * 0.985 or y1 > H * 0.975:
            continue

        # CRITICAL FILTER: Every true FCF compartment or datum box has interior ink glyphs
        # inside its shrunk/eroded quadrilateral, whereas letter holes ('o','d','D','B') are 100% blank!
        pts_local = info["pts"] - np.array([[x0, y0]], dtype=np.float32)
        center_local = pts_local.mean(axis=0, keepdims=True)
        pts_inner = (center_local + 0.72 * (pts_local - center_local)).astype(np.int32)
        mask = np.zeros((y1 - y0, x1 - x0), dtype=np.uint8)
        cv2.fillConvexPoly(mask, pts_inner, 255)
        n_pix = int(np.count_nonzero(mask))
        if n_pix < 25:
            continue
        patch_diff = diff[y0:y1, x0:x1]
        patch_gray = gray[y0:y1, x0:x1]
        ink_inside = ((patch_diff > 18) | (patch_gray < 150)) & (mask > 0)
        ink_frac = float(np.count_nonzero(ink_inside)) / float(n_pix)
        if ink_frac < 0.035 or ink_frac > 0.62:
            continue

        info["ink_frac"] = ink_frac
        cells.append(info)

    # Deduplicate near-identical overlapping cells
    cells.sort(key=lambda c: c["area"], reverse=True)
    dedup_cells: List[Dict[str, Any]] = []
    for c in cells:
        dup = False
        for k in dedup_cells:
            if math.hypot(c["cx"] - k["cx"], c["cy"] - k["cy"]) < max(6.0, min(c["short_s"], k["short_s"]) * 0.45):
                dup = True
                break
        if not dup:
            dedup_cells.append(c)

    # Graph connected-components clustering of adjacent FCF compartments
    n = len(dedup_cells)
    parent = list(range(n))

    def find(i: int) -> int:
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    def union(i: int, j: int) -> None:
        ri, rj = find(i), find(j)
        if ri != rj:
            parent[ri] = rj

    for i in range(n):
        ci = dedup_cells[i]
        xi0, yi0, xi1, yi1 = ci["box"]
        for j in range(i + 1, n):
            cj = dedup_cells[j]
            h_ratio = max(ci["cell_h"], cj["cell_h"]) / max(1.0, min(ci["cell_h"], cj["cell_h"]))
            if h_ratio > 1.60:
                continue
            da = abs(ci["ang"] - cj["ang"])
            da = min(da, abs(da - 180.0))
            if da > 12.0:
                continue
            xj0, yj0, xj1, yj1 = cj["box"]
            dx = max(0, max(xi0, xj0) - min(xi1, xj1))
            dy = max(0, max(yi0, yj0) - min(yi1, yj1))
            gap = math.hypot(dx, dy)
            max_gap = max(ci["cell_h"], cj["cell_h"]) * 0.55
            if gap <= max_gap:
                union(i, j)

    groups: Dict[int, List[Dict[str, Any]]] = {}
    for i in range(n):
        groups.setdefault(find(i), []).append(dedup_cells[i])

    raw_rois: List[Dict[str, Any]] = []
    for _root, grp in groups.items():
        x0 = min(c["box"][0] for c in grp)
        y0 = min(c["box"][1] for c in grp)
        x1 = max(c["box"][2] for c in grp)
        y1 = max(c["box"][3] for c in grp)
        bw, bh = x1 - x0, y1 - y0
        med_ang = float(np.median([c["ang"] for c in grp]))
        if len(grp) >= 2:
            raw_rois.append({
                "kind": "fcf_cluster",
                "x0": x0, "y0": y0, "x1": x1, "y1": y1,
                "angle_deg": med_ang,
                "compartments": len(grp),
            })
        else:
            c = grp[0]
            if 0.65 <= (c["long_s"] / max(1.0, c["short_s"])) <= 1.55 and bw < W * 0.055 and bh < H * 0.055:
                raw_rois.append({
                    "kind": "datum_box",
                    "x0": x0, "y0": y0, "x1": x1, "y1": y1,
                    "angle_deg": med_ang,
                    "compartments": 1,
                })

    # Merge nearby datum boxes or stacked composite FCF tiers into their parent FCF cluster
    merged: List[Dict[str, Any]] = []
    raw_rois.sort(key=lambda r: (r["kind"] == "fcf_cluster", r["compartments"], (r["x1"] - r["x0"]) * (r["y1"] - r["y0"])), reverse=True)
    for r in raw_rois:
        absorbed = False
        for m in merged:
            mx0, my0, mx1, my1 = m["x0"], m["y0"], m["x1"], m["y1"]
            pad_merge = max(28.0, H * 0.032)
            if (r["x0"] <= mx1 + pad_merge and r["x1"] >= mx0 - pad_merge and
                    r["y0"] <= my1 + pad_merge and r["y1"] >= my0 - pad_merge):
                new_w = max(mx1, r["x1"]) - min(mx0, r["x0"])
                new_h = max(my1, r["y1"]) - min(my0, r["y0"])
                if new_w < W * 0.30 and new_h < H * 0.25:
                    m["x0"] = min(mx0, r["x0"])
                    m["y0"] = min(my0, r["y0"])
                    m["x1"] = max(mx1, r["x1"])
                    m["y1"] = max(my1, r["y1"])
                    m["compartments"] += r["compartments"]
                    absorbed = True
                    break
        if not absorbed:
            merged.append(dict(r))

    # Score every merged ROI with the zero-leakage synthetic-trained ML classifier
    bgr_view = cv2.cvtColor(gray, cv2.COLOR_GRAY2BGR)
    results: List[DetectedROI] = []
    for m in merged:
        nx0, ny0 = m["x0"] / float(W), m["y0"] / float(H)
        nx1, ny1 = m["x1"] / float(W), m["y1"] / float(H)
        rect_crop = _crop_and_rectify(bgr_view, nx0, ny0, nx1, ny1, m["angle_deg"], pad_frac=0.06)
        if rect_crop.size == 0:
            continue
        score = classifier.score_crop(cv2.cvtColor(rect_crop, cv2.COLOR_BGR2GRAY))
        # Multi-compartment clusters (>=2 adjacent convex parallelogram cells with interior glyphs)
        # already satisfy strong geometric topology; ML classifier guards against border tables & false singles.
        eff_thresh = 0.04 if m["compartments"] >= 3 else (ml_threshold if m["compartments"] == 2 else max(ml_threshold, 0.45))
        if score >= eff_thresh:
            results.append(DetectedROI(
                page_index=page_index,
                kind=m["kind"],
                nx0=round(nx0, 5),
                ny0=round(ny0, 5),
                nx1=round(nx1, 5),
                ny1=round(ny1, 5),
                angle_deg=round(float(m["angle_deg"]), 2),
                compartment_count=int(m["compartments"]),
                ml_score=round(score, 4),
            ))

    results.sort(key=lambda r: (r.kind == "fcf_cluster", r.compartment_count, r.ml_score), reverse=True)
    return results[:max_rois]


def render_400dpi_roi_crops(
    pdf_path: str,
    page_index: int,
    rois: List[DetectedROI],
    out_dir: str,
    prefix: str,
    dpi: int = 400,
) -> List[Tuple[DetectedROI, str, Tuple[int, int, int, int]]]:
    """Render a PDF page at 400 DPI and save upright rectified crops for each detected ROI."""
    os.makedirs(out_dir, exist_ok=True)
    doc = fitz.open(pdf_path)
    pg = doc[page_index]
    pix = pg.get_pixmap(matrix=fitz.Matrix(dpi / 72.0, dpi / 72.0))
    arr = np.frombuffer(pix.samples, dtype=np.uint8).reshape(pix.height, pix.width, pix.n)
    if pix.n == 4:
        bgr = cv2.cvtColor(arr, cv2.COLOR_RGBA2BGR)
    elif pix.n == 3:
        bgr = cv2.cvtColor(arr, cv2.COLOR_RGB2BGR)
    else:
        bgr = cv2.cvtColor(arr, cv2.COLOR_GRAY2BGR)
    doc.close()

    H, W = bgr.shape[:2]
    saved: List[Tuple[DetectedROI, str, Tuple[int, int, int, int]]] = []
    for idx, roi in enumerate(rois):
        crop = _crop_and_rectify(bgr, roi.nx0, roi.ny0, roi.nx1, roi.ny1, roi.angle_deg, pad_frac=0.22)
        if crop.size == 0:
            continue
        # Cap huge crops to keep VLM tokens crisp and fast while preserving 400-DPI glyph sharpness
        ch, cw = crop.shape[:2]
        if max(ch, cw) > 960:
            sc = 960.0 / float(max(ch, cw))
            crop = cv2.resize(crop, (int(cw * sc), int(ch * sc)), interpolation=cv2.INTER_AREA)
        out_path = os.path.join(out_dir, f"{prefix}_p{page_index + 1}_roi{idx + 1}.png")
        cv2.imwrite(out_path, crop)
        px_box = (int(roi.nx0 * W), int(roi.ny0 * H), int(roi.nx1 * W), int(roi.ny1 * H))
        saved.append((roi, out_path, px_box))
    return saved
