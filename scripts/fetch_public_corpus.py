#!/usr/bin/env python3
"""1-command public Distribution-A defense/aerospace corpus fetcher & SHA-256 verifier.

Reads `data/locked/corpus_manifest.sha256.json` (52 real public government files from
U.S. Army DEVCOM Picatinny Arsenal, NIST MBE PMI Validation Project, and MBx-IF),
downloads only official public archives (standard library urllib + zipfile), extracts
them to exact manifest paths, and verifies SHA-256 checksums.

Usage:
  python3 scripts/fetch_public_corpus.py --verify-only
  python3 scripts/fetch_public_corpus.py --subset ci
  python3 scripts/fetch_public_corpus.py            # full 52-file corpus
"""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import shutil
import sys
import urllib.request
import zipfile
from typing import Dict, List, Set

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
MANIFEST_PATH = os.path.join(REPO_ROOT, "data/locked/corpus_manifest.sha256.json")

DEVCOM_ZIP_URL = "https://github.com/DEVCOM-Armaments-Center/sUPI_V3.X/archive/refs/heads/main.zip"
NIST_CAD_PMI_ZIP_URL = "https://github.com/usnistgov/CAD-PMI-Testing/archive/refs/heads/nist-pages.zip"
NIST_PMI_STEP_ZIP_URL = "https://www.nist.gov/system/files/documents/noindex/2024/06/19/NIST-PMI-STEP-Files.zip"
NIST_FTC_DEFS_ZIP_URL = "https://www.nist.gov/system/files/documents/noindex/2022/07/19/NIST_MBE_PMI_FTC_Definitions.zip"
MBX_AS1_ZIP_URL = "https://www.mbx-if.org/library/as1-oc-214.zip"
NIST_CTC_PDF_URLS = {
    f"data/raw/nist-mbe-pmi/nist_ctc-0{i}.pdf": f"https://www.nist.gov/document/nist-cad-model-ctc-0{i}"
    for i in range(1, 6)
}

CI_GROUPS: Set[str] = {
    "DEVCOM_SUPI_MECH",
    "NIST_CTC_PDF",
    "NIST_AP242_PMI_STEP",
    "MBX_IF_AP214_STEP",
}

USER_AGENT = "forge-stack-corpus-fetcher/3.0 (+https://github.com/CharlesScottBradley/forge-stack)"


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def download_bytes(url: str, timeout: int = 120) -> bytes:
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.read()


def _safe_extract_zip(data: bytes, dest_dir: str, strip_top_prefix: bool = False) -> None:
    os.makedirs(dest_dir, exist_ok=True)
    with zipfile.ZipFile(io.BytesIO(data)) as zf:
        for info in zf.infolist():
            if info.is_dir():
                continue
            rel = info.filename.replace("\\", "/")
            if strip_top_prefix and "/" in rel:
                rel = rel.split("/", 1)[1]
            if not rel or rel.startswith("/") or ".." in rel.split("/"):
                continue
            target = os.path.join(dest_dir, rel)
            os.makedirs(os.path.dirname(target), exist_ok=True)
            with zf.open(info) as src, open(target, "wb") as dst:
                shutil.copyfileobj(src, dst)


def verify_manifest(manifest: Dict[str, object], target_root: str, groups: Set[str]) -> tuple[int, int, List[str]]:
    expected = [e for e in manifest["files"] if e["group"] in groups]  # type: ignore[index]
    ok = 0
    errors: List[str] = []
    for entry in expected:
        rel = entry["path"]
        full = os.path.join(target_root, rel)
        if not os.path.isfile(full):
            errors.append(f"MISSING: {rel}")
            continue
        actual_sha = sha256_file(full)
        if actual_sha != entry["sha256"]:
            errors.append(f"SHA256 MISMATCH: {rel} (expected {entry['sha256'][:12]}, got {actual_sha[:12]})")
            continue
        ok += 1
    return ok, len(expected), errors


def fetch_missing(manifest: Dict[str, object], target_root: str, subset: str) -> None:
    groups = CI_GROUPS if subset == "ci" else {e["group"] for e in manifest["files"]}  # type: ignore[index]

    def group_needs_fetch(g: str) -> bool:
        if g not in groups:
            return False
        for e in manifest["files"]:  # type: ignore[index]
            if e["group"] == g:
                full = os.path.join(target_root, e["path"])
                if not os.path.isfile(full) or sha256_file(full) != e["sha256"]:
                    return True
        return False

    if group_needs_fetch("DEVCOM_SUPI_MECH") or group_needs_fetch("DEVCOM_SUPI_ELEC"):
        print(f"[fetch] U.S. Army DEVCOM sUPI v3.3 -> {DEVCOM_ZIP_URL}")
        data = download_bytes(DEVCOM_ZIP_URL)
        _safe_extract_zip(data, os.path.join(target_root, "data/raw/devcom-supi"), strip_top_prefix=True)

    if group_needs_fetch("NIST_MBE_PMI_CSV"):
        print(f"[fetch] NIST CAD-PMI-Testing CSVs -> {NIST_CAD_PMI_ZIP_URL}")
        data = download_bytes(NIST_CAD_PMI_ZIP_URL)
        _safe_extract_zip(data, os.path.join(target_root, "data/raw/nist-cad-pmi"), strip_top_prefix=True)

    if group_needs_fetch("NIST_CTC_PDF"):
        for rel, url in NIST_CTC_PDF_URLS.items():
            full = os.path.join(target_root, rel)
            if os.path.isfile(full):
                continue
            print(f"[fetch] {os.path.basename(rel)} -> {url}")
            os.makedirs(os.path.dirname(full), exist_ok=True)
            with open(full, "wb") as f:
                f.write(download_bytes(url))

    if group_needs_fetch("NIST_AP242_PMI_STEP"):
        print(f"[fetch] NIST STEP AP242 PMI Models -> {NIST_PMI_STEP_ZIP_URL}")
        data = download_bytes(NIST_PMI_STEP_ZIP_URL)
        _safe_extract_zip(data, os.path.join(target_root, "data/raw/nist-mbe-pmi/nist_pmi_step"), strip_top_prefix=False)

    if group_needs_fetch("NIST_FTC_PDF") or group_needs_fetch("NIST_FTC_ASM_PDF"):
        print(f"[fetch] NIST MBE PMI FTC Definitions -> {NIST_FTC_DEFS_ZIP_URL}")
        data = download_bytes(NIST_FTC_DEFS_ZIP_URL)
        _safe_extract_zip(data, os.path.join(target_root, "data/raw/nist-mbe-pmi/nist_ftc_defs"), strip_top_prefix=False)

    if group_needs_fetch("MBX_IF_AP214_STEP"):
        print(f"[fetch] MBx-IF as1-oc-214 Assembly -> {MBX_AS1_ZIP_URL}")
        data = download_bytes(MBX_AS1_ZIP_URL)
        _safe_extract_zip(data, os.path.join(target_root, "data/raw/nist-mbe-pmi/as1-oc-214"), strip_top_prefix=False)


def main() -> int:
    parser = argparse.ArgumentParser(description="Fetch and SHA-256 verify public Distribution-A defense/NIST corpus.")
    parser.add_argument("--verify-only", action="store_true", help="Verify local files against SHA-256 manifest without network calls.")
    parser.add_argument("--subset", choices=["all", "ci"], default="all", help="Corpus subset to fetch/verify (default: all 52 files).")
    parser.add_argument("--target-root", default=REPO_ROOT, help="Repository root directory where data/raw/ lives.")
    args = parser.parse_args()

    with open(MANIFEST_PATH, "r", encoding="utf-8") as f:
        manifest = json.load(f)

    groups = CI_GROUPS if args.subset == "ci" else {e["group"] for e in manifest["files"]}

    if not args.verify_only:
        fetch_missing(manifest, args.target_root, args.subset)

    ok, total, errors = verify_manifest(manifest, args.target_root, groups)
    if errors:
        print(f"[FAIL] Corpus verification failed: {ok}/{total} files verified.")
        for err in errors[:20]:
            print(f"  - {err}")
        return 1

    print(f"[PASS] Verified {ok}/{total} public Distribution-A corpus files (SHA-256 exact match, subset={args.subset}).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
