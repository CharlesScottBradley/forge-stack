#!/usr/bin/env python3
"""Harvest real public DoD MIL-STD / MIL-PRF / MIL-DTL specification metadata & supersession chains
into data/locked/public_dod_specs_index.json for offline SQLite DLA ASSIST DB construction."""

from __future__ import annotations

import html as html_lib
import json
import os
import re
import time
import urllib.request
from typing import Dict, List, Tuple

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
OUT_JSON = os.path.join(REPO_ROOT, "data/locked/public_dod_specs_index.json")

INDEX_ROOTS = [
    "https://everyspec.com/MIL-STD/",
    "https://everyspec.com/MIL-PRF/",
    "https://everyspec.com/MIL-SPECS/",
    "https://everyspec.com/MIL-HDBK/",
    "https://everyspec.com/FED-STD/",
    "https://everyspec.com/NASA/",
]


def fetch(url: str) -> str:
    req = urllib.request.Request(url, headers={"User-Agent": "PrintGuardOpenResearch/1.0"})
    with urllib.request.urlopen(req, timeout=15) as resp:
        return resp.read().decode("utf-8", errors="ignore")


def canonicalize_base(code: str) -> str:
    c = code.strip().upper()
    m = re.match(r"^((?:MIL-(?:STD|PRF|DTL|HDBK|[A-Z])|FED-STD|NASA-(?:STD|HDBK)|QQ-[A-Z])-[0-9]+(?:/[0-9]+)?)[A-Z]$", c)
    if m:
        return m.group(1)
    return c


def classify_spec(code: str, title: str) -> Tuple[str, str, str, int]:
    u = title.upper()
    # (category, allowed_materials, process_type, nadcap_required)
    allowed = "all"
    if "ALUMINUM" in u and "STEEL" not in u and "TITANIUM" not in u:
        allowed = "aluminum"
    elif "TITANIUM" in u and "STEEL" not in u and "ALUMINUM" not in u:
        allowed = "titanium"
    elif ("CORROSION-RESIST" in u or "STAINLESS" in u) and "ALUMINUM" not in u:
        allowed = "stainless"
    elif ("FERROUS" in u or "CARBON STEEL" in u or "ALLOY STEEL" in u) and "ALUMINUM" not in u:
        allowed = "steel"
    elif "NICKEL ALLOY" in u or "INCONEL" in u:
        allowed = "nickel"
    elif "COPPER" in u or "BRASS" in u or "BRONZE" in u:
        allowed = "copper"

    if any(k in u for k in ("ANODIC", "ANODIZ", "PASSIVAT", "CHROMATE", "CHEMICAL CONVERSION", "BLACK OXIDE", "PHOSPHATE COATING")):
        proc = "Anodize" if "ANOD" in u else ("Passivation" if "PASSIV" in u else "ChromateConversion")
        return ("finish", allowed, proc, 1 if ("ANOD" in u or "PASSIV" in u or "CHROMATE" in u) else 0)
    if any(k in u for k in ("PLATING", "COATING", "PRIMER", "PAINT", "LUBRICANT", "SHOT PEEN")):
        return ("coating", allowed, "Plating", 1 if "PLATING" in u else 0)
    if "HEAT TREAT" in u or "PYROMETRY" in u or "ANNEAL" in u:
        return ("heat_treat", allowed, "HeatTreat", 1)
    if any(k in u for k in ("WELD", "BRAZING", "SOLDERING")):
        return ("welding", allowed, "Welding", 1 if "WELD" in u else 0)
    if any(k in u for k in ("RADIOGRAPH", "PENETRANT", "MAGNETIC PARTICLE", "ULTRASONIC", "NONDESTRUCTIVE", "NON-DESTRUCTIVE", "INSPECTION")):
        proc = "NDT_Radiography" if "RADIOGRAPH" in u else ("NDT_Ultrasonic" if "ULTRASONIC" in u else "NDT_Penetrant")
        return ("ndt", allowed, proc, 1)
    if any(k in u for k in ("CASTING", "FOUNDRY")):
        return ("casting", allowed, "SandCasting", 0)
    if any(k in u for k in ("ADDITIVE", "POWDER BED", "LASER MELT")):
        return ("additive", allowed, "MetalAM_LPBF", 0)
    if any(k in u for k in ("PACKAGING", "PRESERVATION", "MARKING", "IDENTIFICATION", "DRAWING", "DIMENSION", "TOLERANC", "TECHNICAL DATA")):
        return ("tdp", "all", "CMM_Inspection", 0)
    if any(k in u for k in ("SCREW", "BOLT", "NUT", "FASTENER", "RIVET", "THREAD", "WASHER")):
        return ("fastener", "all", "Assembly", 0)
    if any(k in u for k in ("SHEET", "PLATE", "BAR", "ROD", "FORGING", "TUBE", "PIPE", "WIRE", "ALLOY")):
        return ("material", allowed, "RawStock", 0)
    return ("standard", "all", "CMM_Inspection", 0)


def main() -> None:
    range_urls: List[str] = []
    for root in INDEX_ROOTS:
        try:
            page = fetch(root)
        except Exception as e:
            print(f"[WARN] failed root {root}: {e}")
            continue
        links = re.findall(r'href="(https://everyspec\.com/(?:MIL-STD|MIL-PRF|MIL-SPECS|MIL-HDBK|FED-STD|NASA)/[^"?#]+/)"', page)
        for u in links:
            if u != root and u not in range_urls:
                range_urls.append(u)

    print(f"Found {len(range_urls)} public DoD/NASA specification range pages. Harvesting pages...")
    specs_by_code: Dict[str, Dict[str, object]] = {}

    entry_re = re.compile(
        r'<a[^>]+href="https://everyspec\.com/(?:MIL-STD|MIL-PRF|MIL-SPECS|MIL-HDBK|FED-STD|NASA)/[^"]+/[A-Za-z0-9_\-]+/"[^>]*>([^<]+)</a>',
        re.IGNORECASE,
    )
    code_re = re.compile(
        r"^((?:MIL-(?:STD|PRF|DTL|HDBK|[A-Z])|FED-STD|NASA-(?:STD|HDBK)|QQ-[A-Z])-[0-9]+(?:/[0-9]+)?[A-Z]?)\b",
        re.IGNORECASE,
    )

    pages_to_visit: List[str] = []
    for rurl in range_urls:
        pages_to_visit.append(rurl)
        # Fetch page 2 & 3 on high-density MIL-STD / MIL-PRF / MIL-DTL / MIL-A/C/H/S/T/W ranges
        if any(k in rurl for k in ("MIL-STD", "MIL-PRF", "MIL-DTL", "MIL-A", "MIL-C", "MIL-H", "MIL-S", "MIL-T", "MIL-W")):
            pages_to_visit.append(rurl + "?page=2")
            pages_to_visit.append(rurl + "?page=3")

    for idx, purl in enumerate(pages_to_visit):
        try:
            body = fetch(purl)
        except Exception:
            continue
        for raw_text in entry_re.findall(body):
            txt = html_lib.unescape(re.sub(r"\s+", " ", raw_text).strip())
            m_code = code_re.match(txt)
            if not m_code:
                continue
            raw_code = m_code.group(1).upper()
            canon = canonicalize_base(raw_code)

            title_part = txt[m_code.end() :].lstrip(" ,:-")
            title_part = re.sub(r"^\([^)]+\)\s*,?\s*", "", title_part)
            title_clean = re.sub(r"\s*\[[^\]]+\]", "", title_part)
            title_clean = re.sub(r"\s*\(\d{2}\s+[A-Z]{3}\s+\d{4}\)", "", title_clean).strip(" ,.-")
            if not title_clean:
                title_clean = raw_code

            status = "ACTIVE"
            superseded_by = ""
            m_ss = re.search(r"\[S/S BY ([^\]]+)\]", txt, re.IGNORECASE)
            if m_ss:
                status = "SUPERSEDED"
                superseded_by = m_ss.group(1).strip().rstrip(".,;")[:64]
            elif re.search(r"\[NO S/S DOCUMENT\]|\[CANCELED|\[INACTIVE", txt, re.IGNORECASE):
                status = "CANCELED"

            cat, allowed, proc, nadcap = classify_spec(canon, title_clean)
            prev = specs_by_code.get(canon)
            if prev is None or (prev["status"] == "ACTIVE" and status != "ACTIVE") or len(title_clean) > len(str(prev["title"])):
                specs_by_code[canon] = {
                    "canonical_code": canon,
                    "title": title_clean[:180],
                    "status": status,
                    "superseded_by": superseded_by,
                    "category": cat,
                    "allowed_materials": allowed,
                    "process_type": proc,
                    "nadcap_required": nadcap,
                    "notes": f"Harvested from public DoD/NASA specification index ({raw_code}).",
                }
        if (idx + 1) % 25 == 0:
            print(f"  processed {idx + 1}/{len(pages_to_visit)} pages -> {len(specs_by_code)} unique canonical specs")
        if len(specs_by_code) >= 1800:
            break
        time.sleep(0.04)

    records = [specs_by_code[k] for k in sorted(specs_by_code.keys())]
    with open(OUT_JSON, "w", encoding="utf-8") as f:
        json.dump({"source": "Public DoD/NASA MIL-STD / MIL-PRF / MIL-DTL / MIL-HDBK / FED-STD index", "count": len(records), "specs": records}, f, indent=2)
    print(f"Saved {len(records)} real public DoD/NASA specs -> {OUT_JSON}")


if __name__ == "__main__":
    main()
