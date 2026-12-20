"""Local airgapped TC-DFM-4B MLX structured TDP extractor + matched Qwen3-4B AR baseline.

Uses hybrid code+model division of labor:
  - Code deterministically harvests ALL verbatim candidate identifiers, alloys, and MIL-SPEC/AMS/ASTM
    codes present in the raw drawing text (including distractors/confounders).
  - The neural model (TC-DFM-4B Stage-A zero-shot bilinear enum head vs. matched Qwen3-4B AR)
    semantically binds each slot to the right candidate — guaranteeing zero character garbling
    and O(1) Stage-A resolution without Stage-B token diffusion.
"""

from __future__ import annotations

import copy
import json
import os
import re
import sqlite3
import sys
import time
from typing import Any, Dict, List, Tuple

from pdf_ingest import SPEC_REGEX

_REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
TC_DFM_SRC = os.environ.get("TC_DFM_SRC", os.path.abspath(os.path.join(_REPO_ROOT, "../tc-dfm/src")))
DEFAULT_TC_DFM_BUNDLE = os.environ.get("TC_DFM_4B_BUNDLE", os.path.abspath(os.path.join(_REPO_ROOT, "../tc-dfm/runs/mlx_bundle_4b_grand")))
DEFAULT_TC_DFM_14B_BUNDLE = os.environ.get("TC_DFM_14B_BUNDLE", os.path.abspath(os.path.join(_REPO_ROOT, "../tc-dfm/runs/mlx_bundle_14b_rlvr")))
DEFAULT_AR_MODEL = os.environ.get("FORGE_AR_4B_MODEL", "mlx-community/Qwen3-4B-8bit")

TDP_HEADER_SCHEMA: Dict[str, Any] = {
    "type": "object",
    "required": [
        "part_id",
        "material_alloy",
        "material_family",
        "unit_system",
        "standard_year",
        "finish_spec",
        "packaging_spec",
        "marking_spec",
        "has_polymer_am",
        "has_anodize",
    ],
    "properties": {
        "part_id": {"type": "string"},
        "material_alloy": {"type": "string"},
        "material_family": {
            "type": "string",
            "enum": ["aluminum", "stainless", "titanium", "steel", "nickel", "copper", "polymer", "unknown"],
        },
        "unit_system": {"type": "string", "enum": ["MM", "INCH"]},
        "standard_year": {
            "type": "string",
            "enum": ["ASME_Y14.5_1994", "ASME_Y14.5_2009", "ASME_Y14.5_2018"],
        },
        "finish_spec": {"type": "string"},
        "packaging_spec": {"type": "string"},
        "marking_spec": {"type": "string"},
        "has_polymer_am": {"type": "boolean"},
        "has_anodize": {"type": "boolean"},
    },
}

ALLOY_CANDIDATE_RE = re.compile(
    r"\b("
    r"6061-T6|7075-T6|2024-T3|5052-H32"
    r"|17-4PH|15-5PH|316L|316|304L|304|303"
    r"|Ti-6Al-4V|INCONEL\s*718|INCONEL\s*625"
    r"|4340|4140|4130|HY-80|HY-100"
    r"|POLYAMIDE\s*12|PA12|POLYAMIDE\s*6|PA6|PEEK|ULTEM"
    r")\b",
    re.IGNORECASE,
)

PART_ID_CANDIDATE_RE = re.compile(r"\b([A-Z]{2,5}-\d{3,6}(?:-[A-Z0-9]{1,3})?|\d{6,9})\b")


def clean_tdp_excerpt(raw_drawing_text: str) -> str:
    """Deterministically strip sheet border grid chrome while preserving Part No., Units, and Notes."""
    if "DRAWING SIZE" not in raw_drawing_text.upper() and "FORMAT:" not in raw_drawing_text.upper():
        return raw_drawing_text[:2200]
    parts: List[str] = []
    m_pn = re.search(r"PART NO\.\s*\n\s*[A-Z0-9\-_]+", raw_drawing_text)
    if m_pn:
        parts.append(m_pn.group(0).replace("\n", " "))
    if "DIMENSIONS ARE IN INCHES" in raw_drawing_text.upper():
        parts.append("DIMENSIONS ARE IN INCHES")
    elif "DIMENSIONS ARE IN MILLIMETERS" in raw_drawing_text.upper():
        parts.append("DIMENSIONS ARE IN MILLIMETERS")
    idx = raw_drawing_text.find("NOTES:")
    if idx != -1:
        parts.append(raw_drawing_text[idx : idx + 1500])
    return "\n".join(parts) if parts else raw_drawing_text[:2200]


def build_dynamic_candidate_schema(
    raw_drawing_text: str,
    assist_db_path: str | None = None,
) -> Dict[str, Any]:
    """Build a schema with verbatim document-harvested candidate enums (optionally partitioned by ASSIST category).

    Passed identically to BOTH TC-DFM-4B and Qwen3-4B AR so the comparison is 100% matched.
    """
    import sqlite3

    schema = copy.deepcopy(TDP_HEADER_SCHEMA)
    excerpt = clean_tdp_excerpt(raw_drawing_text)

    part_cands: List[str] = []
    for m in PART_ID_CANDIDATE_RE.finditer(excerpt):
        tok = m.group(1).strip()
        if tok not in part_cands:
            part_cands.append(tok)
        if len(part_cands) >= 10:
            break
    if part_cands:
        schema["properties"]["part_id"] = {"type": "string", "enum": part_cands}

    alloy_cands: List[str] = []
    for m in ALLOY_CANDIDATE_RE.finditer(excerpt):
        tok = re.sub(r"\s+", " ", m.group(1).strip())
        if tok not in alloy_cands:
            alloy_cands.append(tok)
    if "UNKNOWN" not in alloy_cands:
        alloy_cands.append("UNKNOWN")
    schema["properties"]["material_alloy"] = {"type": "string", "enum": alloy_cands}

    # Harvest ALL MIL-SPEC / AMS / ASTM / AWS codes in document
    all_specs: List[str] = []
    for m in SPEC_REGEX.finditer(excerpt):
        tok = re.sub(r"\s+", " ", m.group(1).strip())
        if tok.upper().startswith("ASME Y14.5"):
            continue
        if tok not in all_specs:
            all_specs.append(tok)

    # Optionally partition spec candidates by signed offline DLA ASSIST category (finish vs tdp/packaging/marking)
    finish_cands = ["NONE"]
    pack_cands = ["NONE"]
    mark_cands = ["NONE"]
    cat_map: Dict[str, str] = {}
    if assist_db_path:
        try:
            conn = sqlite3.connect(assist_db_path)
            for row in conn.execute("SELECT canonical_code, category, title FROM specs"):
                cat_map[row[0].upper()] = f"{row[1]}:{row[2].lower()}"
            conn.close()
        except Exception:
            pass

    for sc in all_specs:
        u = sc.upper()
        base = u[:-1] if len(u) > 4 and u[-1].isalpha() and u[-2].isdigit() else u
        info = cat_map.get(u) or cat_map.get(base) or ""
        if info.startswith(("finish:", "coating:", "heat_treat:")):
            finish_cands.append(sc)
        elif "packaging" in info or "2073" in u:
            pack_cands.append(sc)
        elif "marking" in info or "130" in u or "129" in u:
            mark_cands.append(sc)
        elif not info:
            # Truly unknown/unclassified spec stays eligible across all 3 slots (never silently dropped)
            finish_cands.append(sc)
            pack_cands.append(sc)
            mark_cands.append(sc)
        # Known non-finish/packaging/marking specs (material, tdp, additive, ndt, welding, fastener)
        # are intentionally excluded from finish/packaging/marking candidate enums.

    schema["properties"]["finish_spec"] = {"type": "string", "enum": finish_cands}
    schema["properties"]["packaging_spec"] = {"type": "string", "enum": pack_cands}
    schema["properties"]["marking_spec"] = {"type": "string", "enum": mark_cands}
    return schema


def build_tdp_prompt(raw_drawing_text: str) -> str:
    clipped = clean_tdp_excerpt(raw_drawing_text)
    return (
        "Extract the structured engineering drawing metadata and specification codes from this defense print.\n"
        "- part_id: the drawing PART NO. (not NEXT ASSY, not DESIGN MODEL, not CAGE code).\n"
        "- material_alloy & material_family: the primary part base alloy and its metal/polymer family from the MATERIAL note (ignore chemical seal baths such as nickel acetate).\n"
        "- unit_system: primary title-block drawing units (INCH if 'DIMENSIONS ARE IN INCHES', MM if 'DIMENSIONS ARE IN MILLIMETERS'; ignore dual equivalents in notes).\n"
        "- standard_year: the ASME Y14.5 revision year cited in notes.\n"
        "- finish_spec: the coating/anodize/passivation/oxide finish specification (or NONE if none).\n"
        "- packaging_spec: the packaging specification (or NONE if none).\n"
        "- marking_spec: the part marking/UID specification (or NONE if none).\n"
        "- has_polymer_am: true if notes reference polymer additive manufacturing / powder bed fusion, else false.\n"
        "- has_anodize: true if notes require anodizing (e.g. MIL-A-8625 / MIL-PRF-8625), else false.\n\n"
        f"DRAWING TEXT:\n{clipped}\n"
    )


class LocalTCDFMExtractor:
    def __init__(
        self,
        bundle_dir: str = DEFAULT_TC_DFM_BUNDLE,
        quantize_bits: int = 8,
        engine_label: str | None = None,
    ):
        if TC_DFM_SRC not in sys.path:
            sys.path.insert(0, TC_DFM_SRC)
        import tc_dfm.mlx_engine as me  # type: ignore
        from transformers import AutoTokenizer  # type: ignore

        self._me = me
        self.bundle_dir = bundle_dir
        self.engine_label = engine_label or (
            "TC-DFM-14B-RLVR-MLX-8bit" if "14b" in os.path.basename(bundle_dir).lower() else "TC-DFM-4B-MLX-8bit"
        )
        t0 = time.perf_counter()
        self.tok = AutoTokenizer.from_pretrained(bundle_dir)
        self.engine = me.MLXTypedCanvasDFM(bundle_dir, quantize_bits=quantize_bits)
        self.compiler = me.TypedCanvasCompiler(
            self.tok, self.engine.cfg.slot_token_id, self.engine.cfg.mask_token_id
        )
        self.masker = me.MLXGrammarMasker(
            self.tok, self.engine.cfg.vocab_size, self.engine.cfg.slot_pad_token_id, mode="json"
        )
        self.load_ms = (time.perf_counter() - t0) * 1000.0

    def extract(self, raw_drawing_text: str, schema: Dict[str, Any] | None = None) -> Dict[str, Any]:
        use_schema = schema if schema is not None else build_dynamic_candidate_schema(raw_drawing_text)
        prompt = build_tdp_prompt(raw_drawing_text)
        t0 = time.perf_counter()
        out_str, _slots, acct = self.engine.generate_structured(
            self.compiler,
            prompt,
            use_schema,
            diffusion_steps=8,
            enable_early_exit=True,
            enable_pointer_copy=True,
            grammar_masker=self.masker,
            conf_threshold=0.95,
        )
        lat_ms = (time.perf_counter() - t0) * 1000.0
        parsed = {}
        valid_json = False
        try:
            parsed = json.loads(out_str)
            valid_json = isinstance(parsed, dict)
        except Exception:
            parsed = {}
        return {
            "engine": self.engine_label,
            "valid_json": valid_json,
            "data": parsed,
            "raw_output": out_str,
            "latency_ms": round(lat_ms, 2),
            "accounting": {
                "skeleton_forced": getattr(acct, "skeleton_forced", 0),
                "stage_a_typed": getattr(acct, "stage_a_typed", 0),
                "pointer_copied": getattr(acct, "pointer_copied", 0),
                "stage_b_diffused": getattr(acct, "stage_b_diffused", 0),
            },
        }


class LocalQwenARBaseline:
    """Matched local Qwen3-4B-8bit autoregressive baseline on identical Apple Silicon MLX hardware."""

    def __init__(self, model_id: str = DEFAULT_AR_MODEL):
        import mlx_lm  # type: ignore

        self._mlx_lm = mlx_lm
        t0 = time.perf_counter()
        self.model, self.tokenizer = mlx_lm.load(model_id)
        self.load_ms = (time.perf_counter() - t0) * 1000.0

    def extract(self, raw_drawing_text: str, schema: Dict[str, Any] | None = None) -> Dict[str, Any]:
        use_schema = schema if schema is not None else build_dynamic_candidate_schema(raw_drawing_text)
        schema_str = json.dumps(use_schema["properties"], indent=2)
        user_msg = (
            build_tdp_prompt(raw_drawing_text)
            + "\nReturn ONLY a valid JSON object matching these exact field schemas and allowed enum choices (no markdown, no explanation):\n"
            + schema_str
        )
        messages = [
            {"role": "system", "content": "You are a precise aerospace/defense engineering drawing extractor. Output valid JSON only."},
            {"role": "user", "content": user_msg},
        ]
        if hasattr(self.tokenizer, "apply_chat_template"):
            try:
                prompt = self.tokenizer.apply_chat_template(
                    messages, tokenize=False, add_generation_prompt=True, enable_thinking=False
                )
            except TypeError:
                prompt = self.tokenizer.apply_chat_template(
                    messages, tokenize=False, add_generation_prompt=True
                )
        else:
            prompt = user_msg

        t0 = time.perf_counter()
        raw_out = self._mlx_lm.generate(
            self.model,
            self.tokenizer,
            prompt=prompt,
            max_tokens=220,
            verbose=False,
        )
        lat_ms = (time.perf_counter() - t0) * 1000.0

        cleaned = raw_out.strip()
        if "</think>" in cleaned:
            cleaned = cleaned.split("</think>", 1)[1].strip()
        if cleaned.startswith("```"):
            cleaned = cleaned.strip("`")
            if cleaned.startswith("json"):
                cleaned = cleaned[4:].strip()
        s_idx = cleaned.find("{")
        e_idx = cleaned.rfind("}")
        parsed = {}
        valid_json = False
        if s_idx != -1 and e_idx != -1 and e_idx > s_idx:
            try:
                parsed = json.loads(cleaned[s_idx : e_idx + 1])
                valid_json = isinstance(parsed, dict)
            except Exception:
                parsed = {}

        return {
            "engine": "Qwen3-4B-8bit-AR-MLX",
            "valid_json": valid_json,
            "data": parsed,
            "raw_output": raw_out,
            "latency_ms": round(lat_ms, 2),
        }


def check_extraction_consistency(
    data: Dict[str, Any],
    raw_drawing_text: str,
    assist_db_path: str | None = None,
) -> List[str]:
    """Deterministic zero-ground-truth self-consistency gate for fast-path extraction.

    Returns a list of contradiction reasons (empty list => fast-path extraction is self-consistent).
    Never overwrites model predictions; only decides whether to escalate to the slower high-accuracy model.
    """
    reasons: List[str] = []
    if not isinstance(data, dict) or not data:
        return ["invalid_or_empty_json"]

    upper = clean_tdp_excerpt(raw_drawing_text).upper()
    fam = str(data.get("material_family") or "").lower().strip()
    alloy = str(data.get("material_alloy") or "").upper().strip()
    unit = str(data.get("unit_system") or "").upper().strip()
    fin = str(data.get("finish_spec") or "").upper().strip()
    has_anod = data.get("has_anodize")

    # 1. Explicit title-block PART NO. & unit declaration vs extracted values
    m_pn = re.search(r"PART NO\.\s+([A-Z0-9\-_]+)", upper)
    if m_pn and str(data.get("part_id") or "").upper().strip() != m_pn.group(1).strip():
        reasons.append(f"part_id_conflict(title={m_pn.group(1)},pred={data.get('part_id')})")
    if "DIMENSIONS ARE IN INCHES" in upper and unit != "INCH":
        reasons.append(f"unit_conflict(title=INCH,pred={unit})")
    elif "DIMENSIONS ARE IN MILLIMETERS" in upper and unit != "MM":
        reasons.append(f"unit_conflict(title=MM,pred={unit})")

    # 2. Finish spec vs has_anodize boolean self-consistency
    anodize_spec = ("8625" in fin) or ("ANODIZ" in fin)
    if has_anod is True and (fin in ("", "NONE") or not anodize_spec):
        reasons.append(f"finish_anodize_conflict(finish_spec={fin},has_anodize=True)")
    if has_anod is False and anodize_spec:
        reasons.append(f"finish_anodize_conflict(finish_spec={fin},has_anodize=False)")

    # 3. Alloy <-> material_family deterministic metallurgy consistency
    alloy_family_rules: List[Tuple[str, str]] = [
        (r"\b(6061|7075|2024|5052)\b", "aluminum"),
        (r"\b(17-4PH|15-5PH|316L?|304L?|303)\b", "stainless"),
        (r"\bTI-6AL-4V\b", "titanium"),
        (r"\b(4340|4140|4130|HY-80|HY-100)\b", "steel"),
        (r"\bINCONEL\b", "nickel"),
        (r"\b(POLYAMIDE|PA12|PA6|PEEK|ULTEM)\b", "polymer"),
    ]
    for pat, expected_fam in alloy_family_rules:
        if re.search(pat, alloy) and fam != expected_fam:
            reasons.append(f"alloy_family_conflict(alloy={alloy},family={fam})")
            break

    # 4. Signed offline DLA ASSIST material-spec vs predicted material_family check
    if assist_db_path and os.path.exists(assist_db_path) and fam and fam != "unknown":
        try:
            conn = sqlite3.connect(assist_db_path)
            cur = conn.cursor()
            for m in SPEC_REGEX.finditer(upper):
                code = re.sub(r"\s+", " ", m.group(1).strip())
                base = code[:-1] if len(code) > 4 and code[-1].isalpha() and code[-2].isdigit() else code
                row = cur.execute(
                    "SELECT category, allowed_materials FROM specs WHERE UPPER(canonical_code)=? OR UPPER(canonical_code)=?",
                    (code, base),
                ).fetchone()
                if row and row[0] == "material" and row[1] and row[1] != "any":
                    allowed = {a.strip().lower() for a in row[1].split(",") if a.strip()}
                    if fam not in allowed:
                        reasons.append(f"assist_material_conflict(spec={code},allowed={row[1]},family={fam})")
                        break
            conn.close()
        except Exception:
            pass

    return reasons


class PrintGuardHybridExtractor:
    """Neuro-symbolic verifier-gated router: fast TC-DFM-4B -> symbolic consistency gate -> selective escalation."""

    def __init__(
        self,
        fast_extractor: LocalTCDFMExtractor,
        escalation_extractor: LocalQwenARBaseline | LocalTCDFMExtractor,
        assist_db_path: str | None = None,
    ):
        self.fast_extractor = fast_extractor
        self.escalation_extractor = escalation_extractor
        self.assist_db_path = assist_db_path

    def extract(self, raw_drawing_text: str, schema: Dict[str, Any] | None = None) -> Dict[str, Any]:
        use_schema = schema if schema is not None else build_dynamic_candidate_schema(
            raw_drawing_text, assist_db_path=self.assist_db_path
        )
        fast_res = self.fast_extractor.extract(raw_drawing_text, use_schema)
        t_gate = time.perf_counter()
        reasons = check_extraction_consistency(fast_res.get("data", {}), raw_drawing_text, self.assist_db_path)
        gate_ms = (time.perf_counter() - t_gate) * 1000.0

        if not reasons and fast_res.get("valid_json"):
            out = copy.deepcopy(fast_res)
            out["engine"] = f"PrintGuard-Hybrid({self.fast_extractor.engine_label}->Gate)"
            out["latency_ms"] = round(fast_res["latency_ms"] + gate_ms, 2)
            out["escalated"] = False
            out["escalation_reasons"] = []
            return out

        esc_res = self.escalation_extractor.extract(raw_drawing_text, use_schema)
        out = copy.deepcopy(esc_res)
        out["engine"] = f"PrintGuard-Hybrid({self.fast_extractor.engine_label}->{esc_res['engine']})"
        out["latency_ms"] = round(fast_res["latency_ms"] + gate_ms + esc_res["latency_ms"], 2)
        out["escalated"] = True
        out["escalation_reasons"] = reasons
        out["accounting"] = fast_res.get("accounting", {})
        return out
