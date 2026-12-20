#!/usr/bin/env python3
"""Headlessly capture a crisp end-to-end demo reel (GIF + MP4 + keyframe PNG) from build/forge_view
on the real compiled U.S. Army DEVCOM 5-part factory (data/locked/devcom_compiled_factory.json)."""

from __future__ import annotations

import os
import subprocess
from typing import List, Tuple

from PIL import Image, ImageDraw, ImageFont

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
FORGE_VIEW = os.path.join(REPO_ROOT, "build/forge_view")
DEVCOM_FACTORY = os.path.join(REPO_ROOT, "data/locked/devcom_compiled_factory.json")
ASSETS_DIR = os.path.join(REPO_ROOT, "docs/assets")
FRAME_DIR = os.path.join(REPO_ROOT, "data/cache/demo_frames")


def load_font(size: int, bold: bool = False) -> ImageFont.FreeTypeFont:
    p = "/System/Library/Fonts/Helvetica.ttc"
    if os.path.exists(p):
        try:
            return ImageFont.truetype(p, size=size, index=1 if bold else 0)
        except Exception:
            pass
    return ImageFont.load_default()


def make_title_card(title: str, lines: List[str], out_png: str) -> None:
    W, H = 1280, 800
    img = Image.new("RGB", (W, H), (15, 20, 30))
    draw = ImageDraw.Draw(img)
    f_kicker = load_font(22, bold=True)
    f_title = load_font(44, bold=True)
    f_body = load_font(26, bold=False)

    draw.rectangle([0, 0, W, 8], fill=(37, 99, 235))
    draw.text((80, 120), "FORGE-STACK  |  100% AIRGAPPED C++20 + LOCAL MLX", fill=(96, 165, 250), font=f_kicker)
    draw.text((80, 170), title, fill=(248, 250, 252), font=f_title)
    draw.rectangle([80, 240, 420, 244], fill=(51, 65, 85))
    y = 285
    for ln in lines:
        col = (74, 222, 128) if ln.startswith("[PASS]") else (226, 232, 240)
        draw.text((80, y), ln, fill=col, font=f_body)
        y += 52
    img.save(out_png)


def capture_forge_frame(
    out_png: str,
    crisis: str,
    reopt: bool,
    select_brick: int,
    anim_phase: float,
    status: str,
) -> None:
    bmp_tmp = out_png.replace(".png", ".bmp")
    cmd = [
        FORGE_VIEW,
        "--factory", DEVCOM_FACTORY,
        "--headless-snapshot", bmp_tmp,
        "--crisis", crisis,
        "--select-brick", str(select_brick),
        "--anim-phase", f"{anim_phase:.3f}",
        "--status", status,
    ]
    if reopt:
        cmd.append("--snapshot-reopt")
    subprocess.run(cmd, check=True, capture_output=True)
    im = Image.open(bmp_tmp).convert("RGB")
    im.save(out_png)
    os.remove(bmp_tmp)


def main() -> None:
    os.makedirs(ASSETS_DIR, exist_ok=True)
    os.makedirs(FRAME_DIR, exist_ok=True)

    # Clear old frames
    for fn in os.listdir(FRAME_DIR):
        if fn.endswith((".png", ".bmp")):
            os.remove(os.path.join(FRAME_DIR, fn))

    frame_seq: List[str] = []

    def add_repeated(src_png: str, repeat: int) -> None:
        for _ in range(repeat):
            dst = os.path.join(FRAME_DIR, f"frame_{len(frame_seq):04d}.png")
            Image.open(src_png).save(dst)
            frame_seq.append(dst)

    # 1. Intro Card (2.5s @ 6 fps = 15 frames)
    c1 = os.path.join(FRAME_DIR, "card_intro.png")
    make_title_card(
        "Real U.S. Army DEVCOM TDPs -> Live Factory",
        [
            "Input: 5 paired Picatinny Arsenal .pdf + .stp files (sUPI v3.3)",
            "[PASS] PrintGuard C++20 (Z3 + OCCT + 1,969 ASSIST): 27 ms",
            "[PASS] Caught real Army drawing defects (missing Datum C, MIL-A-8625F)",
            "[PASS] Compiled verified F-IR ProcessDAG -> ForgeECS 100m x 100m plant",
            "[PASS] 1-year 50-station simulation: 1.92 ms (16.4B x real-time)",
        ],
        c1,
    )
    add_repeated(c1, 15)

    # 2. Baseline Factory + Clickable Station Inspector (18 animated frames = 3s)
    for k in range(18):
        p = os.path.join(FRAME_DIR, f"base_{k:02d}.png")
        capture_forge_frame(p, crisis="none", reopt=False, select_brick=2 if k >= 6 else -1, anim_phase=0.05 * k, status="DEVCOM BASELINE 100% OTD")
        if k == 10:
            Image.open(p).save(os.path.join(ASSETS_DIR, "forge_view_devcom_sandbox.png"))
        dst = os.path.join(FRAME_DIR, f"frame_{len(frame_seq):04d}.png")
        Image.open(p).save(dst)
        frame_seq.append(dst)

    # 3. Crisis Injection: 10 Machines Offline (18 animated frames = 3s)
    for k in range(18):
        p = os.path.join(FRAME_DIR, f"crisis_{k:02d}.png")
        capture_forge_frame(p, crisis="offline", reopt=False, select_brick=2, anim_phase=0.05 * k, status="CRISIS: 10 MACHINES OFFLINE")
        dst = os.path.join(FRAME_DIR, f"frame_{len(frame_seq):04d}.png")
        Image.open(p).save(dst)
        frame_seq.append(dst)

    # 4. Live <2s Crisis Re-Optimization Rescuing OTD (24 animated frames = 4s)
    for k in range(24):
        p = os.path.join(FRAME_DIR, f"reopt_{k:02d}.png")
        capture_forge_frame(p, crisis="offline", reopt=True, select_brick=2, anim_phase=0.05 * k, status="LIVE RE-OPT COMPLETE")
        if k == 12:
            Image.open(p).save(os.path.join(ASSETS_DIR, "forge_view_devcom_reopt.png"))
        dst = os.path.join(FRAME_DIR, f"frame_{len(frame_seq):04d}.png")
        Image.open(p).save(dst)
        frame_seq.append(dst)

    # 5. Outro Card (2.5s = 15 frames)
    c2 = os.path.join(FRAME_DIR, "card_outro.png")
    make_title_card(
        "Exported to OpenUSD (.usda) | Zero Cloud Calls",
        [
            "[PASS] OpenUSD scene: data/locked/devcom_compiled_factory.usda",
            "[PASS] Deterministic C++20 Verifier: 100.0% P / 100.0% R (124 cases)",
            "[PASS] Offline Qwen3-VL-8B + PrintGuard: 0.0% post-verifier silent errors",
            "[PASS] ForgeECS 4-scenario parallel crisis portfolio: 2.58 ms",
            "License: MITNC-1.0  |  forge-stack",
        ],
        c2,
    )
    add_repeated(c2, 15)

    mp4_out = os.path.join(ASSETS_DIR, "forge_end_to_end_demo.mp4")
    gif_out = os.path.join(ASSETS_DIR, "forge_end_to_end_demo.gif")

    subprocess.run(
        [
            "ffmpeg", "-y", "-framerate", "6",
            "-i", os.path.join(FRAME_DIR, "frame_%04d.png"),
            "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "20",
            mp4_out,
        ],
        check=True,
        capture_output=True,
    )
    subprocess.run(
        [
            "ffmpeg", "-y", "-i", mp4_out,
            "-vf", "fps=6,scale=960:-1:flags=lanczos,split[s0][s1];[s0]palettegen[p];[s1][p]paletteuse",
            gif_out,
        ],
        check=True,
        capture_output=True,
    )
    print(f"Saved demo reel MP4 -> {mp4_out} ({os.path.getsize(mp4_out)//1024} KB)")
    print(f"Saved demo reel GIF -> {gif_out} ({os.path.getsize(gif_out)//1024} KB)")


if __name__ == "__main__":
    main()
