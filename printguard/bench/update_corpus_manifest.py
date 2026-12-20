#!/usr/bin/env python3
"""Generate SHA-256 locked manifest of all real public Distribution-A DoD/NIST TDPs & STEP AP242 models."""

from __future__ import annotations

import glob
import hashlib
import json
import os
from typing import Dict, List

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
MANIFEST_OUT = os.path.join(REPO_ROOT, "data/locked/corpus_manifest.sha256.json")


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def main() -> None:
    patterns = [
        ("DEVCOM_SUPI_MECH", "data/raw/devcom-supi/sUPI Mechanicals/*.pdf"),
        ("DEVCOM_SUPI_MECH", "data/raw/devcom-supi/sUPI Mechanicals/*.stp"),
        ("DEVCOM_SUPI_ELEC", "data/raw/devcom-supi/sUPI Electrical/*/*.pdf"),
        ("NIST_MBE_PMI_CSV", "data/raw/nist-cad-pmi/CTC-FTC-Test-Cases.csv"),
        ("NIST_MBE_PMI_CSV", "data/raw/nist-cad-pmi/CTC-FTC-PMI-Results.csv"),
        ("NIST_CTC_PDF", "data/raw/nist-mbe-pmi/nist_ctc-*.pdf"),
        ("NIST_FTC_PDF", "data/raw/nist-mbe-pmi/nist_ftc_defs/NIST_MBE_PMI_FTC_Definitions/nist_ftc_*_asme1_r[bcd].pdf"),
        ("NIST_FTC_ASM_PDF", "data/raw/nist-mbe-pmi/nist_ftc_defs/NIST_MBE_PMI_FTC_Definitions/nist_ftc_assembly_*.pdf"),
        ("NIST_AP242_PMI_STEP", "data/raw/nist-mbe-pmi/nist_pmi_step/NIST-PMI-STEP-Files/*.stp"),
        ("MBX_IF_AP214_STEP", "data/raw/nist-mbe-pmi/as1-oc-214/as1-oc-214.stp"),
    ]

    entries: List[Dict[str, object]] = []
    seen = set()
    for group, pat in patterns:
        for full_p in sorted(glob.glob(os.path.join(REPO_ROOT, pat))):
            rel = os.path.relpath(full_p, REPO_ROOT)
            if rel in seen or not os.path.isfile(full_p):
                continue
            seen.add(rel)
            entries.append({
                "group": group,
                "path": rel,
                "bytes": os.path.getsize(full_p),
                "sha256": sha256_file(full_p),
            })

    summary: Dict[str, int] = {}
    for e in entries:
        g = str(e["group"])
        summary[g] = summary.get(g, 0) + 1

    payload = {
        "schema_version": "2.0",
        "distribution_statement": "Distribution A - Approved for public release (U.S. Army DEVCOM Picatinny Arsenal sUPI v3.3, NIST MBE PMI Validation Project, MBx-IF)",
        "total_files": len(entries),
        "counts_by_group": summary,
        "files": entries,
    }
    with open(MANIFEST_OUT, "w", encoding="utf-8") as f:
        json.dump(payload, f, indent=2)
    print(f"Locked {len(entries)} real public files -> {MANIFEST_OUT}")
    for k, v in summary.items():
        print(f"  {k:22s}: {v}")


if __name__ == "__main__":
    main()
