"""Factory-DFM: Airgapped BOM-to-Factory Compiler over shared F-IR + ForgeECS C++20 Oracle.

Provides:
  - Python bridge to C++20 forge_ecs_cli (--catalog, --portfolio, --optimize, --export-usd)
  - Classical Baseline 1: Exact Static Capacity MILP (scipy.optimize.milp / HiGHS)
  - Classical Baseline 2: Cold-Start C++20 Simulated Annealing over live 4-scenario ForgeECS DES
  - Matched Local ML Baselines:
      * TC-DFM-4B-MLX-8bit (Typed-Canvas Diffusion zero-shot + verifier-guided warm-start)
      * TC-DFM-14B-RLVR-MLX-8bit (Typed-Canvas Diffusion zero-shot + verifier-guided warm-start)
      * Qwen3-4B-8bit-AR-MLX (Matched local autoregressive baseline)
"""

from __future__ import annotations

import json
import math
import os
import subprocess
import sys
import tempfile
import time
from typing import Any, Dict, List, Optional, Tuple

import numpy as np
from scipy.optimize import Bounds, LinearConstraint, milp

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
FORGE_CLI = os.path.join(REPO_ROOT, "build/forge_ecs_cli")
TC_DFM_SRC = os.environ.get("TC_DFM_SRC", os.path.abspath(os.path.join(REPO_ROOT, "../tc-dfm/src")))
DEFAULT_TCD_4B = os.environ.get("TC_DFM_4B_BUNDLE", os.path.abspath(os.path.join(REPO_ROOT, "../tc-dfm/runs/mlx_bundle_4b_grand")))
DEFAULT_TCD_14B = os.environ.get("TC_DFM_14B_BUNDLE", os.path.abspath(os.path.join(REPO_ROOT, "../tc-dfm/runs/mlx_bundle_14b_rlvr")))
DEFAULT_AR_4B = os.environ.get("FORGE_AR_4B_MODEL", "mlx-community/Qwen3-4B-8bit")


def get_brick_catalog() -> List[Dict[str, Any]]:
    proc = subprocess.run([FORGE_CLI, "--catalog"], capture_output=True, text=True, check=True)
    return json.loads(proc.stdout)


def run_forge_portfolio(
    factory_graph: Dict[str, Any],
    demands: List[Dict[str, Any]],
    shifts: int = 2,
    seed: int = 42,
    pack: bool = True,
    export_usd: Optional[str] = None,
) -> Dict[str, Any]:
    with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as ff, \
         tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as df:
        json.dump(factory_graph, ff)
        json.dump(demands, df)
        f_path, d_path = ff.name, df.name
    try:
        cmd = [FORGE_CLI, "--factory", f_path, "--demands", d_path, "--portfolio", "--shifts", str(shifts), "--seed", str(seed)]
        if pack:
            cmd.append("--pack")
        if export_usd:
            cmd += ["--export-usd", export_usd]
        proc = subprocess.run(cmd, capture_output=True, text=True, check=True)
        return json.loads(proc.stdout)
    finally:
        for p in (f_path, d_path):
            if os.path.exists(p):
                os.remove(p)


def run_forge_sa_optimize(
    initial_factory: Dict[str, Any],
    demands: List[Dict[str, Any]],
    max_capex_usd: float,
    shifts: int = 2,
    iters: int = 80,
    seed: int = 99,
    export_usd: Optional[str] = None,
) -> Dict[str, Any]:
    with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as ff, \
         tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as df:
        json.dump(initial_factory, ff)
        json.dump(demands, df)
        f_path, d_path = ff.name, df.name
    try:
        cmd = [
            FORGE_CLI,
            "--factory", f_path,
            "--demands", d_path,
            "--optimize",
            "--max-capex", str(max_capex_usd),
            "--shifts", str(shifts),
            "--iters", str(iters),
            "--seed", str(seed),
        ]
        if export_usd:
            cmd += ["--export-usd", export_usd]
        proc = subprocess.run(cmd, capture_output=True, text=True, check=True)
        return json.loads(proc.stdout)
    finally:
        for p in (f_path, d_path):
            if os.path.exists(p):
                os.remove(p)


def compute_class_demand_minutes(
    process_dags: List[Dict[str, Any]],
    demands: List[Dict[str, Any]],
) -> Dict[str, float]:
    """Compute baseline annual required active station-minutes per BrickClass."""
    dag_map = {d["part_id"]: d for d in process_dags}
    req_min: Dict[str, float] = {}
    for dem in demands:
        dag = dag_map.get(dem["part_id"])
        if not dag:
            continue
        qty = float(dem["annual_qty"])
        for idx, node in enumerate(dag["nodes"]):
            bc = node["required_brick"]
            op_m = max(1.0, float(node.get("est_cycle_time_min", 15.0)))
            if idx == 0:
                op_m += float(node.get("est_setup_time_min", 10.0)) * 0.08
            req_min[bc] = req_min.get(bc, 0.0) + qty * op_m
    return req_min


def build_factory_graph_from_plan(
    factory_id: str,
    process_dags: List[Dict[str, Any]],
    plan: Dict[str, Any],
    catalog: List[Dict[str, Any]],
    shell_xy: Tuple[float, float] = (100.0, 100.0),
) -> Dict[str, Any]:
    """Materialize a structured FactoryPlan (counts + SKU tiers) into a valid F-IR FactoryGraph with auto power bus."""
    by_class: Dict[str, List[Dict[str, Any]]] = {}
    by_sku: Dict[str, Dict[str, Any]] = {}
    for b in catalog:
        by_class.setdefault(b["brick_class"], []).append(b)
        by_sku[b["sku"]] = b

    bricks: List[Dict[str, Any]] = []
    total_kva = 0.0

    def add_bricks(bc: str, count: int, sku: Optional[str] = None, is_npi: bool = False, is_rew: bool = False) -> None:
        nonlocal total_kva
        cands = by_class.get(bc, [])
        if not cands or count <= 0:
            return
        chosen = by_sku.get(sku or "") if sku else None
        if chosen is None or chosen["brick_class"] != bc:
            chosen = cands[0]
        for i in range(1, count + 1):
            bricks.append({
                "instance_id": f"{bc}_{i}",
                "sku": chosen["sku"],
                "brick_class": bc,
                "x_m": 0.0,
                "y_m": 0.0,
                "yaw_deg": 0.0,
                "is_npi_fastline": is_npi or (bc == "NPI_FastLine"),
                "is_rework_offramp": is_rew or (bc == "Rework_OffRamp"),
            })
            total_kva += float(chosen["power_kva"])

    for bc, count in plan.get("class_counts", {}).items():
        sku = plan.get("class_skus", {}).get(bc)
        add_bricks(bc, int(count), sku=sku)

    add_bricks("Rework_OffRamp", int(plan.get("rework_offramp_count", 0)), sku="FORGE_REWORK_OFFRAMP", is_rew=True)
    add_bricks("NPI_FastLine", int(plan.get("npi_fastline_count", 0)), sku="FORGE_NPI_FASTLINE", is_npi=True)
    add_bricks("Buffer_Rack", int(plan.get("buffer_rack_count", 1)), sku="KARDEX_ASRS_BUFFER")

    # Size 480V Power_Drop utility bus with >=12% headroom
    req_kva = total_kva * 1.15
    n_1200 = int(req_kva // 1200.0)
    rem_kva = req_kva - n_1200 * 1200.0
    if rem_kva > 500.0:
        n_1200 += 1
        n_500 = 0
    elif rem_kva > 0.0 or (n_1200 == 0):
        n_500 = 1
    else:
        n_500 = 0

    for i in range(1, n_1200 + 1):
        bricks.append({
            "instance_id": f"PWR_1200_{i}",
            "sku": "EATON_480V_BUS_1200KVA",
            "brick_class": "Power_Drop",
            "x_m": 0.0, "y_m": 0.0, "yaw_deg": 0.0,
            "is_npi_fastline": False, "is_rework_offramp": False,
        })
    for i in range(1, n_500 + 1):
        bricks.append({
            "instance_id": f"PWR_500_{i}",
            "sku": "EATON_480V_BUS_500KVA",
            "brick_class": "Power_Drop",
            "x_m": 0.0, "y_m": 0.0, "yaw_deg": 0.0,
            "is_npi_fastline": False, "is_rework_offramp": False,
        })

    return {
        "factory_id": factory_id,
        "shell_x_m": shell_xy[0],
        "shell_y_m": shell_xy[1],
        "bricks": bricks,
        "target_parts": process_dags,
    }


def solve_static_milp_baseline(
    factory_id: str,
    process_dags: List[Dict[str, Any]],
    demands: List[Dict[str, Any]],
    catalog: List[Dict[str, Any]],
    max_capex_usd: float,
    shifts: int = 2,
) -> Tuple[Dict[str, Any], float]:
    """Classical Exact Static Capacity MILP (SciPy HiGHS).

    Minimizes annualized CapEx + standby/active OpEx subject to deterministic average capacity
    (utilization <= 0.85) across all required ProcessDAG brick classes.
    Structurally blind to stochastic breakdowns, NPI preemption, Rework off-ramps, and crisis surges.
    """
    t0 = time.perf_counter()
    req_min = compute_class_demand_minutes(process_dags, demands)
    active_min_yr = 260.0 * (shifts * 8.0) * 60.0

    # Decision variables: integer count x_i for each catalog SKU whose brick_class is in req_min
    cand_skus = [b for b in catalog if b["brick_class"] in req_min]
    n = len(cand_skus)
    if n == 0:
        fg = build_factory_graph_from_plan(factory_id, process_dags, {"class_counts": {}}, catalog)
        return fg, (time.perf_counter() - t0) * 1000.0

    # Objective: annualized CapEx (5 yr) + standby OpEx
    c = np.array([
        (b["capex_usd"] / 5.0) + (b["hourly_opex_usd"] * (active_min_yr / 60.0) * 0.55)
        for b in cand_skus
    ], dtype=float)

    rows = []
    lb = []
    ub = []

    # Capacity constraint per required brick class: sum(x_i * speed_mult_i * 0.85 * active_min_yr) >= req_min[bc]
    for bc, need_m in req_min.items():
        row = np.zeros(n, dtype=float)
        for idx, b in enumerate(cand_skus):
            if b["brick_class"] == bc:
                row[idx] = float(b["speed_multiplier"]) * 0.85 * active_min_yr
        rows.append(row)
        lb.append(need_m)
        ub.append(np.inf)

    # CapEx ceiling (reserve $150k for power drops)
    cap_row = np.array([float(b["capex_usd"]) for b in cand_skus], dtype=float)
    rows.append(cap_row)
    lb.append(0.0)
    ub.append(max(200000.0, max_capex_usd - 200000.0))

    res = milp(
        c=c,
        integrality=np.ones(n, dtype=int),
        bounds=Bounds(lb=np.zeros(n), ub=np.full(n, 30.0)),
        constraints=LinearConstraint(np.vstack(rows), lb, ub),
    )

    counts: Dict[str, int] = {}
    skus: Dict[str, str] = {}
    if res.success and res.x is not None:
        for idx, val in enumerate(res.x):
            k = int(round(float(val)))
            if k > 0:
                bc = cand_skus[idx]["brick_class"]
                counts[bc] = counts.get(bc, 0) + k
                skus[bc] = cand_skus[idx]["sku"]
    else:
        # Fallback greedy minimum capacity if MILP hits tight budget
        for bc, need_m in req_min.items():
            opts = sorted([b for b in catalog if b["brick_class"] == bc], key=lambda x: x["capex_usd"])
            if opts:
                k = max(1, int(math.ceil(need_m / (0.85 * active_min_yr * opts[0]["speed_multiplier"]))))
                counts[bc] = k
                skus[bc] = opts[0]["sku"]

    plan = {
        "class_counts": counts,
        "class_skus": skus,
        "rework_offramp_count": 0,  # Static MILP does not model rework freeway off-ramps
        "npi_fastline_count": 0,    # Static MILP does not model NPI fast-line preemption
        "buffer_rack_count": 1,
    }
    fg = build_factory_graph_from_plan(factory_id, process_dags, plan, catalog)
    return fg, (time.perf_counter() - t0) * 1000.0


def build_semantic_architecture_schema(
    required_classes: List[str],
    catalog: List[Dict[str, Any]],
) -> Dict[str, Any]:
    """Semantic Factory-DFM schema: neural model chooses architecture (shifts, NPI/Rework protection,
    surge headroom tier, and OEM SKU tiers); exact MILP + C++20 ForgeECS solve integer fleet sizing."""
    by_class: Dict[str, List[str]] = {}
    for b in catalog:
        by_class.setdefault(b["brick_class"], []).append(b["sku"])

    props: Dict[str, Any] = {
        "shifts_per_day": {"type": "integer", "enum": [1, 2, 3]},
        "rework_offramp_count": {"type": "integer", "enum": [0, 1, 2]},
        "npi_fastline_count": {"type": "integer", "enum": [0, 1, 2]},
        "surge_headroom_pct": {"type": "integer", "enum": [15, 30, 50, 75]},
    }
    req = ["shifts_per_day", "rework_offramp_count", "npi_fastline_count", "surge_headroom_pct"]
    for bc in sorted(required_classes):
        sku_key = f"sku_{bc}"
        props[sku_key] = {"type": "string", "enum": by_class.get(bc, ["DMG_DMU50_3G"])}
        req.append(sku_key)
    return {"type": "object", "required": req, "properties": props}


def materialize_neuro_symbolic_factory(
    factory_id: str,
    arch_plan: Dict[str, Any],
    required_classes: List[str],
    process_dags: List[Dict[str, Any]],
    demands: List[Dict[str, Any]],
    catalog: List[Dict[str, Any]],
) -> Tuple[Dict[str, Any], int]:
    """Combine neural semantic architecture choices with exact capacity-floor fleet sizing."""
    shifts = max(1, min(3, int(arch_plan.get("shifts_per_day", 2))))
    headroom = 1.0 + max(0, int(arch_plan.get("surge_headroom_pct", 30))) / 100.0
    req_min = compute_class_demand_minutes(process_dags, demands)
    active_min_yr = 260.0 * (shifts * 8.0) * 60.0

    by_sku = {b["sku"]: b for b in catalog}
    by_class: Dict[str, List[Dict[str, Any]]] = {}
    for b in catalog:
        by_class.setdefault(b["brick_class"], []).append(b)

    class_counts: Dict[str, int] = {}
    class_skus: Dict[str, str] = {}
    for bc in required_classes:
        sku = str(arch_plan.get(f"sku_{bc}", ""))
        binfo = by_sku.get(sku)
        if binfo is None or binfo["brick_class"] != bc:
            binfo = by_class[bc][0]
            sku = binfo["sku"]
        class_skus[bc] = sku
        need_m = req_min.get(bc, 0.0) * headroom
        cap_per_unit = max(1.0, active_min_yr * float(binfo["speed_multiplier"]) * 0.85)
        class_counts[bc] = max(1, int(math.ceil(need_m / cap_per_unit)))

    plan = {
        "class_counts": class_counts,
        "class_skus": class_skus,
        "rework_offramp_count": max(0, int(arch_plan.get("rework_offramp_count", 1))),
        "npi_fastline_count": max(0, int(arch_plan.get("npi_fastline_count", 1))),
        "buffer_rack_count": 1,
    }
    fg = build_factory_graph_from_plan(factory_id, process_dags, plan, catalog)
    return fg, shifts


def build_factory_plan_schema(
    required_classes: List[str],
    catalog: List[Dict[str, Any]],
) -> Dict[str, Any]:
    """Build a discrete Typed-Canvas JSON Schema for Factory-DFM & matched Qwen3-4B AR."""
    by_class: Dict[str, List[str]] = {}
    for b in catalog:
        by_class.setdefault(b["brick_class"], []).append(b["sku"])

    props: Dict[str, Any] = {
        "shifts_per_day": {"type": "integer", "enum": [1, 2, 3]},
        "rework_offramp_count": {"type": "integer", "enum": [0, 1, 2, 3]},
        "npi_fastline_count": {"type": "integer", "enum": [0, 1, 2, 3]},
        "buffer_rack_count": {"type": "integer", "enum": [1, 2, 3]},
    }
    req = ["shifts_per_day", "rework_offramp_count", "npi_fastline_count", "buffer_rack_count"]

    for bc in sorted(required_classes):
        cnt_key = f"count_{bc}"
        sku_key = f"sku_{bc}"
        props[cnt_key] = {"type": "integer", "enum": [1, 2, 3, 4, 5, 6, 8, 10, 12, 14, 16]}
        props[sku_key] = {"type": "string", "enum": by_class.get(bc, ["DMG_DMU50_3G"])}
        req.extend([cnt_key, sku_key])

    return {"type": "object", "required": req, "properties": props}


def build_factory_compiler_prompt(
    bom_name: str,
    process_dags: List[Dict[str, Any]],
    demands: List[Dict[str, Any]],
    catalog: List[Dict[str, Any]],
    max_capex_usd: float,
) -> str:
    req_min = compute_class_demand_minutes(process_dags, demands)
    has_npi = any(d.get("is_npi", False) for d in demands)
    total_annual = sum(int(d["annual_qty"]) for d in demands)
    active_2shift = 260.0 * 16.0 * 60.0  # 249,600 min/yr per 1.0x machine at 2 shifts
    active_3shift = 260.0 * 24.0 * 60.0  # 374,400 min/yr per 1.0x machine at 3 shifts

    lines = [
        f"Compile a resilient aerospace/defense LEGO-brick factory layout for BOM: {bom_name}.",
        f"CONSTRAINTS: Max CapEx = ${max_capex_usd:,.0f} | Total Annual Demand = {total_annual:,} parts | NPI Rush Orders Present = {has_npi}.",
        "STRESS REGIMES EVALUATED: (1) Baseline, (2) 2x Q2-Q3 Demand Surge, (3) 10-Machine Outage (30 days), (4) 4.5x Vendor Lot Defect Storm.",
        "DESIGN RULES:",
        "- Choose shifts_per_day (2 or 3 for high utilization/surge headroom).",
        "- Include rework_offramp_count >= 1 (usually 2 for high volume) so vendor defect storms never block serial CNC lines.",
        "- Include npi_fastline_count >= 1 (usually 1-2) when NPI Rush Orders Present = True so prototypes never preempt serial lines.",
        "- Size each count_<BrickClass> with >=1.5x-2.0x headroom over baseline load so 2x surge & 10-machine outages maintain >95% OTD within CapEx.",
        "- Pick faster higher-speed SKUs for bottleneck classes when within CapEx budget.",
        "",
        "REQUIRED STATION WORKLOADS (baseline annual active minutes vs 2-shift=249,600 min/yr, 3-shift=374,400 min/yr):",
    ]
    for bc, mins in sorted(req_min.items()):
        eq_2s = mins / active_2shift
        eq_3s = mins / active_3shift
        lines.append(f"  - {bc}: {mins:,.0f} min/yr ({eq_2s:.2f} raw machines @ 2-shift, {eq_3s:.2f} @ 3-shift)")
        for b in catalog:
            if b["brick_class"] == bc:
                lines.append(
                    f"      SKU {b['sku']}: CapEx=${b['capex_usd']:,.0f}, Speed={b['speed_multiplier']}x, "
                    f"OpEx=${b['hourly_opex_usd']}/hr, MTBF={b['mtbf_hours']}h, Power={b['power_kva']}kVA"
                )
    return "\n".join(lines) + "\n"


def decode_flat_plan_to_factory(
    factory_id: str,
    flat_plan: Dict[str, Any],
    required_classes: List[str],
    process_dags: List[Dict[str, Any]],
    catalog: List[Dict[str, Any]],
) -> Tuple[Dict[str, Any], int]:
    class_counts: Dict[str, int] = {}
    class_skus: Dict[str, str] = {}
    for bc in required_classes:
        class_counts[bc] = max(1, int(flat_plan.get(f"count_{bc}", 2)))
        if f"sku_{bc}" in flat_plan:
            class_skus[bc] = str(flat_plan[f"sku_{bc}"])
    plan = {
        "class_counts": class_counts,
        "class_skus": class_skus,
        "rework_offramp_count": max(0, int(flat_plan.get("rework_offramp_count", 1))),
        "npi_fastline_count": max(0, int(flat_plan.get("npi_fastline_count", 1))),
        "buffer_rack_count": max(1, int(flat_plan.get("buffer_rack_count", 1))),
    }
    shifts = int(flat_plan.get("shifts_per_day", 2))
    shifts = max(1, min(3, shifts))
    fg = build_factory_graph_from_plan(factory_id, process_dags, plan, catalog)
    return fg, shifts


class LocalTCDFMFactoryCompiler:
    """Airgapped local TC-DFM (4B or 14B-RLVR) Typed-Canvas Diffusion Factory Compiler."""

    def __init__(self, bundle_dir: str = DEFAULT_TCD_4B, quantize_bits: int = 8, label: Optional[str] = None):
        if TC_DFM_SRC not in sys.path:
            sys.path.insert(0, TC_DFM_SRC)
        import tc_dfm.mlx_engine as me  # type: ignore
        from transformers import AutoTokenizer  # type: ignore

        self.label = label or ("Factory-DFM-14B-RLVR" if "14b" in bundle_dir.lower() else "Factory-DFM-4B")
        self.tok = AutoTokenizer.from_pretrained(bundle_dir)
        self.engine = me.MLXTypedCanvasDFM(bundle_dir, quantize_bits=quantize_bits)
        self.compiler = me.TypedCanvasCompiler(
            self.tok, self.engine.cfg.slot_token_id, self.engine.cfg.mask_token_id
        )
        self.masker = me.MLXGrammarMasker(
            self.tok, self.engine.cfg.vocab_size, self.engine.cfg.slot_pad_token_id, mode="json"
        )

    def compile_plan(self, prompt: str, schema: Dict[str, Any]) -> Dict[str, Any]:
        t0 = time.perf_counter()
        out_str, _slots, acct = self.engine.generate_structured(
            self.compiler,
            prompt,
            schema,
            diffusion_steps=8,
            enable_early_exit=True,
            enable_pointer_copy=True,
            grammar_masker=self.masker,
            conf_threshold=0.95,
        )
        lat_ms = (time.perf_counter() - t0) * 1000.0
        parsed = {}
        valid = False
        try:
            parsed = json.loads(out_str)
            valid = isinstance(parsed, dict)
        except Exception:
            parsed = {}
        return {
            "engine": self.label,
            "valid_json": valid,
            "plan": parsed,
            "latency_ms": round(lat_ms, 2),
            "accounting": {
                "skeleton_forced": getattr(acct, "skeleton_forced", 0),
                "stage_a_typed": getattr(acct, "stage_a_typed", 0),
                "pointer_copied": getattr(acct, "pointer_copied", 0),
                "stage_b_diffused": getattr(acct, "stage_b_diffused", 0),
            },
        }


class LocalQwenARFactoryCompiler:
    """Matched local Qwen3-4B-8bit AR baseline on identical M5 Max MLX hardware."""

    def __init__(self, model_id: str = DEFAULT_AR_4B):
        import mlx_lm  # type: ignore

        self._mlx_lm = mlx_lm
        self.model, self.tokenizer = mlx_lm.load(model_id)

    def compile_plan(self, prompt: str, schema: Dict[str, Any]) -> Dict[str, Any]:
        user_msg = (
            prompt
            + "\nReturn ONLY a valid JSON object matching these exact integer/string enum fields (no markdown, no explanation):\n"
            + json.dumps(schema["properties"], indent=2)
        )
        messages = [
            {"role": "system", "content": "You are a senior industrial systems engineer designing aerospace factories. Output valid JSON only."},
            {"role": "user", "content": user_msg},
        ]
        try:
            full_prompt = self.tokenizer.apply_chat_template(
                messages, tokenize=False, add_generation_prompt=True, enable_thinking=False
            )
        except TypeError:
            full_prompt = self.tokenizer.apply_chat_template(
                messages, tokenize=False, add_generation_prompt=True
            )
        t0 = time.perf_counter()
        raw = self._mlx_lm.generate(
            self.model, self.tokenizer, prompt=full_prompt, max_tokens=420, verbose=False
        )
        lat_ms = (time.perf_counter() - t0) * 1000.0

        cleaned = raw.strip()
        if "</think>" in cleaned:
            cleaned = cleaned.split("</think>", 1)[1].strip()
        s_idx, e_idx = cleaned.find("{"), cleaned.rfind("}")
        parsed, valid = {}, False
        if s_idx != -1 and e_idx > s_idx:
            try:
                parsed = json.loads(cleaned[s_idx : e_idx + 1])
                valid = isinstance(parsed, dict)
            except Exception:
                parsed = {}
        return {
            "engine": "Qwen3-4B-8bit-AR-MLX",
            "valid_json": valid,
            "plan": parsed,
            "latency_ms": round(lat_ms, 2),
        }
