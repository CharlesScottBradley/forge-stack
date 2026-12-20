#!/usr/bin/env python3
"""Gate 2A & 2B Torture Benchmark: ForgeECS C++20 Speed/Accuracy + End-to-End PrintGuard -> Factory-DFM Comparison.

Evaluates:
  1. Gate 2A (C++20 SoA Core):
     - 50-station 1-year stochastic factory speed (<5.0 ms/run on CPU)
     - 4-scenario parallel portfolio wall-clock latency
     - Analytical M/M/1 & M/M/4 Erlang-C + Little's Law verification (0.0% silent KPI drift)
     - OpenUSD (.usda) export verification
  2. Gate 2B (End-to-End BOM-to-Factory Compilation across 3 Multi-Part Defense BOMs):
     - BOM 1: Real U.S. Army DEVCOM Picatinny 5-Part Assembly (ingested live via PrintGuard Path 1!)
     - BOM 2: Unseen Tactical Drone Propulsion & Valve Assembly (7 brick classes, NPI surge)
     - BOM 3: Unseen Naval Cast-and-Machine Manifold Assembly (heavy sand-cast + 5-axis + CT NDT)
     Honest matched comparison across:
       * Classical Static MILP (SciPy HiGHS)
       * Classical Cold-Start C++20 Simulated Annealing (80 iters over live 4-scenario ForgeECS DES)
       * Local Qwen3-4B-8bit-AR-MLX (zero-shot)
       * Local Factory-DFM-4B (zero-shot) & Factory-DFM-14B-RLVR (zero-shot)
       * Factory-DFM + ForgeECS Verifier-Guided Refinement (warm-started 25-iter C++20 loop)
"""

from __future__ import annotations

import glob
import json
import os
import subprocess
import sys
import time
from typing import Any, Dict, List, Tuple

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
sys.path.insert(0, os.path.join(REPO_ROOT, "printguard/python"))
sys.path.insert(0, os.path.join(REPO_ROOT, "forge_ecs/agent"))

from pipeline import verify_pdf_and_step  # noqa: E402
from factory_compiler import (  # noqa: E402
    DEFAULT_TCD_14B,
    DEFAULT_TCD_4B,
    FORGE_CLI,
    LocalQwenARFactoryCompiler,
    LocalTCDFMFactoryCompiler,
    build_factory_compiler_prompt,
    build_factory_graph_from_plan,
    build_factory_plan_schema,
    build_semantic_architecture_schema,
    compute_class_demand_minutes,
    decode_flat_plan_to_factory,
    get_brick_catalog,
    materialize_neuro_symbolic_factory,
    run_forge_portfolio,
    run_forge_sa_optimize,
    solve_static_milp_baseline,
)

MECH_DIR = os.path.join(REPO_ROOT, "data/raw/devcom-supi/sUPI Mechanicals")
RESULTS_OUT = os.path.join(REPO_ROOT, "data/locked/gate2_results.json")
USD_DEMO_OUT = os.path.join(REPO_ROOT, "data/locked/devcom_compiled_factory.usda")
FACTORY_DEMO_OUT = os.path.join(REPO_ROOT, "data/locked/devcom_compiled_factory.json")


def build_benchmark_boms() -> List[Dict[str, Any]]:
    # BOM 1: Real U.S. Army DEVCOM Picatinny 5-part assembly compiled live via PrintGuard Path 1!
    devcom_dags: List[Dict[str, Any]] = []
    for pdf in sorted(glob.glob(os.path.join(MECH_DIR, "19200_1312251[45678]_v3-3.pdf"))):
        stp = pdf.replace(".pdf", ".stp")
        rep = verify_pdf_and_step(pdf, stp)
        dag = rep["process_dag"]
        # Assign realistic defense production cycle times where default heuristics are small
        for n in dag["nodes"]:
            if n["required_brick"] == "HMC_5Axis":
                n["est_cycle_time_min"] = max(22.0, float(n.get("est_cycle_time_min", 22.0)))
            elif n["required_brick"] == "LPBF_Printer":
                n["est_cycle_time_min"] = max(36.0, float(n.get("est_cycle_time_min", 36.0)))
            elif n["required_brick"] == "CMM_Cell":
                n["est_cycle_time_min"] = max(10.0, float(n.get("est_cycle_time_min", 10.0)))
            else:
                n["est_cycle_time_min"] = max(8.0, float(n.get("est_cycle_time_min", 8.0)))
        devcom_dags.append(dag)

    bom_devcom = {
        "name": "DEVCOM_SUPI_5PART_REAL_TDP",
        "max_capex_usd": 11500000.0,
        "process_dags": devcom_dags,
        "demands": [
            {"part_id": "13122514", "annual_qty": 3200, "due_lead_hours": 96.0, "raw_material_usd": 38.0, "late_penalty_usd": 150.0, "scrap_cost_usd": 160.0, "base_rework_prob": 0.05, "unrecoverable_scrap_prob": 0.008, "is_npi": False},
            {"part_id": "13122515", "annual_qty": 3200, "due_lead_hours": 96.0, "raw_material_usd": 32.0, "late_penalty_usd": 140.0, "scrap_cost_usd": 140.0, "base_rework_prob": 0.04, "unrecoverable_scrap_prob": 0.007, "is_npi": False},
            {"part_id": "13122516", "annual_qty": 2400, "due_lead_hours": 120.0, "raw_material_usd": 28.0, "late_penalty_usd": 130.0, "scrap_cost_usd": 120.0, "base_rework_prob": 0.06, "unrecoverable_scrap_prob": 0.010, "is_npi": False},
            {"part_id": "13122517", "annual_qty": 3000, "due_lead_hours": 96.0, "raw_material_usd": 40.0, "late_penalty_usd": 150.0, "scrap_cost_usd": 165.0, "base_rework_prob": 0.05, "unrecoverable_scrap_prob": 0.008, "is_npi": False},
            {"part_id": "13122518", "annual_qty": 2800, "due_lead_hours": 96.0, "raw_material_usd": 35.0, "late_penalty_usd": 145.0, "scrap_cost_usd": 150.0, "base_rework_prob": 0.04, "unrecoverable_scrap_prob": 0.008, "is_npi": False},
            {"part_id": "13122514", "annual_qty": 450, "due_lead_hours": 36.0, "raw_material_usd": 52.0, "late_penalty_usd": 280.0, "scrap_cost_usd": 210.0, "base_rework_prob": 0.07, "unrecoverable_scrap_prob": 0.010, "is_npi": True},
        ],
    }

    # BOM 2: Unseen Tactical Drone Propulsion & Valve Assembly
    bom_drone = {
        "name": "UNSEEN_DRONE_PROPULSION_BOM",
        "max_capex_usd": 12500000.0,
        "process_dags": [
            {
                "part_id": "IMPELLER_TI64",
                "nodes": [
                    {"op_id": "OP10", "sequence": 10, "process_type": "Machining5Axis", "required_brick": "HMC_5Axis", "tightest_tol_mm": 0.01, "est_cycle_time_min": 34.0, "est_setup_time_min": 30.0},
                    {"op_id": "OP20", "sequence": 20, "process_type": "HeatTreat", "required_brick": "HeatTreat_Oven", "tightest_tol_mm": 0.05, "est_cycle_time_min": 14.0, "est_setup_time_min": 15.0},
                    {"op_id": "OP30", "sequence": 30, "process_type": "CMM_Inspection", "required_brick": "CMM_Cell", "tightest_tol_mm": 0.005, "est_cycle_time_min": 12.0, "est_setup_time_min": 5.0},
                ],
                "edges": [{"from_op": "OP10", "to_op": "OP20"}, {"from_op": "OP20", "to_op": "OP30"}],
            },
            {
                "part_id": "VALVE_BODY_174PH",
                "nodes": [
                    {"op_id": "OP10", "sequence": 10, "process_type": "TurnMill", "required_brick": "TurnMill_Cell", "tightest_tol_mm": 0.012, "est_cycle_time_min": 28.0, "est_setup_time_min": 25.0},
                    {"op_id": "OP20", "sequence": 20, "process_type": "DeburrWash", "required_brick": "Operator_Station", "tightest_tol_mm": 0.05, "est_cycle_time_min": 9.0, "est_setup_time_min": 5.0},
                    {"op_id": "OP30", "sequence": 30, "process_type": "CMM_Inspection", "required_brick": "CMM_Cell", "tightest_tol_mm": 0.008, "est_cycle_time_min": 10.0, "est_setup_time_min": 5.0},
                ],
                "edges": [{"from_op": "OP10", "to_op": "OP20"}, {"from_op": "OP20", "to_op": "OP30"}],
            },
            {
                "part_id": "MOUNT_FRAME_6061",
                "nodes": [
                    {"op_id": "OP10", "sequence": 10, "process_type": "Machining3Axis", "required_brick": "VMC_3Axis", "tightest_tol_mm": 0.025, "est_cycle_time_min": 18.0, "est_setup_time_min": 15.0},
                    {"op_id": "OP20", "sequence": 20, "process_type": "Welding", "required_brick": "Weld_Cell", "tightest_tol_mm": 0.10, "est_cycle_time_min": 15.0, "est_setup_time_min": 10.0},
                    {"op_id": "OP30", "sequence": 30, "process_type": "NDT_CT", "required_brick": "CT_Scanner", "tightest_tol_mm": 0.02, "est_cycle_time_min": 14.0, "est_setup_time_min": 5.0},
                ],
                "edges": [{"from_op": "OP10", "to_op": "OP20"}, {"from_op": "OP20", "to_op": "OP30"}],
            },
        ],
        "demands": [
            {"part_id": "IMPELLER_TI64", "annual_qty": 3600, "due_lead_hours": 120.0, "raw_material_usd": 95.0, "late_penalty_usd": 220.0, "scrap_cost_usd": 310.0, "base_rework_prob": 0.06, "unrecoverable_scrap_prob": 0.010, "is_npi": False},
            {"part_id": "VALVE_BODY_174PH", "annual_qty": 4400, "due_lead_hours": 96.0, "raw_material_usd": 62.0, "late_penalty_usd": 180.0, "scrap_cost_usd": 210.0, "base_rework_prob": 0.05, "unrecoverable_scrap_prob": 0.008, "is_npi": False},
            {"part_id": "MOUNT_FRAME_6061", "annual_qty": 4800, "due_lead_hours": 96.0, "raw_material_usd": 40.0, "late_penalty_usd": 140.0, "scrap_cost_usd": 150.0, "base_rework_prob": 0.05, "unrecoverable_scrap_prob": 0.008, "is_npi": False},
            {"part_id": "IMPELLER_TI64", "annual_qty": 400, "due_lead_hours": 48.0, "raw_material_usd": 120.0, "late_penalty_usd": 350.0, "scrap_cost_usd": 380.0, "base_rework_prob": 0.08, "unrecoverable_scrap_prob": 0.012, "is_npi": True},
        ],
    }

    # BOM 3: Unseen Naval Cast-and-Machine Manifold Assembly
    bom_naval = {
        "name": "UNSEEN_NAVAL_CAST_MANIFOLD_BOM",
        "max_capex_usd": 13000000.0,
        "process_dags": [
            {
                "part_id": "MANIFOLD_CAST_AL",
                "nodes": [
                    {"op_id": "OP10", "sequence": 10, "process_type": "SandCasting", "required_brick": "SandCast_Furnace", "tightest_tol_mm": 0.50, "est_cycle_time_min": 26.0, "est_setup_time_min": 30.0},
                    {"op_id": "OP20", "sequence": 20, "process_type": "Machining5Axis", "required_brick": "HMC_5Axis", "tightest_tol_mm": 0.015, "est_cycle_time_min": 30.0, "est_setup_time_min": 25.0},
                    {"op_id": "OP30", "sequence": 30, "process_type": "NDT_CT", "required_brick": "CT_Scanner", "tightest_tol_mm": 0.02, "est_cycle_time_min": 16.0, "est_setup_time_min": 5.0},
                    {"op_id": "OP40", "sequence": 40, "process_type": "CMM_Inspection", "required_brick": "CMM_Cell", "tightest_tol_mm": 0.01, "est_cycle_time_min": 12.0, "est_setup_time_min": 5.0},
                ],
                "edges": [{"from_op": "OP10", "to_op": "OP20"}, {"from_op": "OP20", "to_op": "OP30"}, {"from_op": "OP30", "to_op": "OP40"}],
            },
            {
                "part_id": "FLANGE_4340",
                "nodes": [
                    {"op_id": "OP10", "sequence": 10, "process_type": "TurnMill", "required_brick": "TurnMill_Cell", "tightest_tol_mm": 0.015, "est_cycle_time_min": 22.0, "est_setup_time_min": 20.0},
                    {"op_id": "OP20", "sequence": 20, "process_type": "HeatTreat", "required_brick": "HeatTreat_Oven", "tightest_tol_mm": 0.05, "est_cycle_time_min": 15.0, "est_setup_time_min": 15.0},
                    {"op_id": "OP30", "sequence": 30, "process_type": "CMM_Inspection", "required_brick": "CMM_Cell", "tightest_tol_mm": 0.01, "est_cycle_time_min": 10.0, "est_setup_time_min": 5.0},
                ],
                "edges": [{"from_op": "OP10", "to_op": "OP20"}, {"from_op": "OP20", "to_op": "OP30"}],
            },
        ],
        "demands": [
            {"part_id": "MANIFOLD_CAST_AL", "annual_qty": 3200, "due_lead_hours": 144.0, "raw_material_usd": 110.0, "late_penalty_usd": 240.0, "scrap_cost_usd": 350.0, "base_rework_prob": 0.07, "unrecoverable_scrap_prob": 0.012, "is_npi": False},
            {"part_id": "FLANGE_4340", "annual_qty": 4500, "due_lead_hours": 120.0, "raw_material_usd": 55.0, "late_penalty_usd": 160.0, "scrap_cost_usd": 190.0, "base_rework_prob": 0.04, "unrecoverable_scrap_prob": 0.008, "is_npi": False},
            {"part_id": "MANIFOLD_CAST_AL", "annual_qty": 300, "due_lead_hours": 72.0, "raw_material_usd": 140.0, "late_penalty_usd": 360.0, "scrap_cost_usd": 420.0, "base_rework_prob": 0.08, "unrecoverable_scrap_prob": 0.015, "is_npi": True},
        ],
    }

    return [bom_devcom, bom_drone, bom_naval]


def main() -> None:
    print("=== RUNNING GATE 2A & 2B BENCHMARK (FORGE_ECS + FACTORY-DFM) ===")
    t_start = time.perf_counter()
    catalog = get_brick_catalog()

    # 1. Gate 2A: C++20 Core Speed & Queueing Accuracy
    print("[1/3] Gate 2A: C++20 SoA 50-Station 1-Year Speed & Erlang-C Verification...")
    proc = subprocess.run([FORGE_CLI, "--bench-gate2a"], capture_output=True, text=True, check=True)
    g2a = json.loads(proc.stdout)
    print(
        f"      50-Station 1-Yr Mean={g2a['mean_1yr_50station_ms']:.2f}ms "
        f"({g2a['realtime_speedup_factor']/1e9:.2f}B x RT) | "
        f"4-Scenario Portfolio={g2a['portfolio_4scenarios_parallel_ms']:.2f}ms | "
        f"M/M/4 rho_err={g2a['mm4_rho_rel_err']*100:.2f}% Little_err={g2a['mm4_little_law_rel_err']:.2e}"
    )

    # 2. Build 3 Real + Unseen Multi-Part Defense BOMs
    print("[2/3] Compiling Real DEVCOM TDPs via PrintGuard -> F-IR & Building Unseen Defense BOMs...")
    boms = build_benchmark_boms()

    # 3. Gate 2B: Evaluate all compilers across all 3 BOMs on identical ForgeECS C++20 oracle
    print("[3/3] Gate 2B: Matched Comparison (Static MILP vs Cold SA vs Qwen3-4B-AR vs Factory-DFM-4B/14B + Verifier-Refined)...")

    tcd4 = LocalTCDFMFactoryCompiler(bundle_dir=DEFAULT_TCD_4B, label="Factory-DFM-4B")
    ar4 = LocalQwenARFactoryCompiler()

    # Warmup both 4B models
    w_req = sorted(compute_class_demand_minutes(boms[0]["process_dags"], boms[0]["demands"]).keys())
    w_schema = build_factory_plan_schema(w_req, catalog)
    w_prompt = build_factory_compiler_prompt(boms[0]["name"], boms[0]["process_dags"], boms[0]["demands"], catalog, boms[0]["max_capex_usd"])
    _ = tcd4.compile_plan(w_prompt, w_schema)
    _ = ar4.compile_plan(w_prompt, w_schema)

    bom_reports: List[Dict[str, Any]] = []
    # Run 4B models + MILP + Cold SA first, then free 4B and run 14B-RLVR cleanly
    raw_prompts_schemas: List[Tuple[str, Dict[str, Any], List[str]]] = []

    for b_idx, bom in enumerate(boms):
        bname = bom["name"]
        dags = bom["process_dags"]
        dems = bom["demands"]
        max_capex = bom["max_capex_usd"]
        req_classes = sorted(compute_class_demand_minutes(dags, dems).keys())
        schema = build_factory_plan_schema(req_classes, catalog)
        prompt = build_factory_compiler_prompt(bname, dags, dems, catalog, max_capex)
        raw_prompts_schemas.append((prompt, schema, req_classes))

        # A. Classical Exact Static MILP (SciPy HiGHS)
        milp_fg, milp_solve_ms = solve_static_milp_baseline(f"{bname}_MILP", dags, dems, catalog, max_capex, shifts=2)
        milp_eval = run_forge_portfolio(milp_fg, dems, shifts=2, pack=True)
        milp_port = milp_eval["portfolio"]

        # B. Classical Cold-Start C++20 Simulated Annealing (from 1-machine-per-class seed)
        seed_plan = {"class_counts": {bc: 1 for bc in req_classes}, "class_skus": {}, "rework_offramp_count": 0, "npi_fastline_count": 0, "buffer_rack_count": 1}
        seed_fg = build_factory_graph_from_plan(f"{bname}_SA_COLD", dags, seed_plan, catalog)
        sa_res = run_forge_sa_optimize(seed_fg, dems, max_capex_usd=max_capex, shifts=2, iters=80, seed=101 + b_idx)
        sa_port = sa_res["portfolio"]

        # C. Matched Local Qwen3-4B-8bit-AR-MLX (zero-shot)
        ar_out = ar4.compile_plan(prompt, schema)
        ar_fg, ar_shifts = decode_flat_plan_to_factory(f"{bname}_AR4B", ar_out["plan"], req_classes, dags, catalog)
        ar_eval = run_forge_portfolio(ar_fg, dems, shifts=ar_shifts, pack=True)
        ar_port = ar_eval["portfolio"]

        # D. Local Factory-DFM-4B (zero-shot)
        tcd4_out = tcd4.compile_plan(prompt, schema)
        tcd4_fg, tcd4_shifts = decode_flat_plan_to_factory(f"{bname}_TCD4B", tcd4_out["plan"], req_classes, dags, catalog)
        tcd4_eval = run_forge_portfolio(tcd4_fg, dems, shifts=tcd4_shifts, pack=True)
        tcd4_port = tcd4_eval["portfolio"]

        # E. Factory-DFM-4B + Verifier-Guided Refinement (25-iter ForgeECS warm-start)
        dfm_ref = run_forge_sa_optimize(
            tcd4_fg, dems, max_capex_usd=max_capex, shifts=tcd4_shifts, iters=25, seed=201 + b_idx
        )
        dfm_ref_port = dfm_ref["portfolio"]

        # F. Neuro-Symbolic Factory-DFM-4B: TC-DFM-4B emits semantic architecture (shifts, NPI/Rework, SKUs, surge headroom)
        #    -> analytical capacity sizing -> 45-iter C++20 ForgeECS stochastic portfolio polish (still <1.2s total!)
        arch_schema = build_semantic_architecture_schema(req_classes, catalog)
        ns_out = tcd4.compile_plan(prompt, arch_schema)
        ns_fg, ns_shifts = materialize_neuro_symbolic_factory(
            f"{bname}_NS_DFM4B", ns_out["plan"], req_classes, dags, dems, catalog
        )
        usd_out = USD_DEMO_OUT if b_idx == 0 else None
        ns_ref = run_forge_sa_optimize(
            ns_fg, dems, max_capex_usd=max_capex, shifts=ns_shifts, iters=45, seed=401 + b_idx, export_usd=usd_out
        )
        ns_port = ns_ref["portfolio"]
        if b_idx == 0:
            with open(FACTORY_DEMO_OUT, "w") as f:
                json.dump({"factory": ns_ref["best_factory"], "demands": dems, "shifts": ns_shifts}, f, indent=2)

        bom_reports.append({
            "bom_name": bname,
            "max_capex_usd": max_capex,
            "required_classes": req_classes,
            "static_milp": {
                "compile_ms": round(milp_solve_ms, 2),
                "spatial_valid": milp_port["spatial_valid"],
                "within_capex": milp_port["total_capex_usd"] <= max_capex,
                "capex_usd": round(milp_port["total_capex_usd"], 0),
                "expected_unit_cost": round(milp_port["expected_unit_cost_usd"], 2),
                "mean_otd": round(milp_port["mean_otd"], 4),
                "worst_case_otd": round(milp_port["worst_case_otd"], 4),
                "composite_score": round(milp_port["composite_score"], 2),
            },
            "cold_sa_cpp": {
                "compile_ms": round(sa_res["opt_wall_ms"], 2),
                "evaluations": sa_res["evaluations"],
                "spatial_valid": sa_port["spatial_valid"],
                "within_capex": sa_port["total_capex_usd"] <= max_capex,
                "capex_usd": round(sa_port["total_capex_usd"], 0),
                "expected_unit_cost": round(sa_port["expected_unit_cost_usd"], 2),
                "mean_otd": round(sa_port["mean_otd"], 4),
                "worst_case_otd": round(sa_port["worst_case_otd"], 4),
                "composite_score": round(sa_port["composite_score"], 2),
            },
            "qwen3_4b_ar_zeroshot": {
                "valid_json": ar_out["valid_json"],
                "compile_ms": ar_out["latency_ms"],
                "shifts": ar_shifts,
                "spatial_valid": ar_port["spatial_valid"],
                "within_capex": ar_port["total_capex_usd"] <= max_capex,
                "capex_usd": round(ar_port["total_capex_usd"], 0),
                "expected_unit_cost": round(ar_port["expected_unit_cost_usd"], 2),
                "mean_otd": round(ar_port["mean_otd"], 4),
                "worst_case_otd": round(ar_port["worst_case_otd"], 4),
                "composite_score": round(ar_port["composite_score"], 2),
            },
            "factory_dfm_4b_zeroshot": {
                "valid_json": tcd4_out["valid_json"],
                "compile_ms": tcd4_out["latency_ms"],
                "shifts": tcd4_shifts,
                "token_split": tcd4_out["accounting"],
                "spatial_valid": tcd4_port["spatial_valid"],
                "within_capex": tcd4_port["total_capex_usd"] <= max_capex,
                "capex_usd": round(tcd4_port["total_capex_usd"], 0),
                "expected_unit_cost": round(tcd4_port["expected_unit_cost_usd"], 2),
                "mean_otd": round(tcd4_port["mean_otd"], 4),
                "worst_case_otd": round(tcd4_port["worst_case_otd"], 4),
                "composite_score": round(tcd4_port["composite_score"], 2),
            },
            "factory_dfm_4b_verifier_refined": {
                "valid_json": tcd4_out["valid_json"],
                "compile_ms": round(tcd4_out["latency_ms"] + dfm_ref["opt_wall_ms"], 2),
                "refine_ms": round(dfm_ref["opt_wall_ms"], 2),
                "shifts": tcd4_shifts,
                "spatial_valid": dfm_ref_port["spatial_valid"],
                "within_capex": dfm_ref_port["total_capex_usd"] <= max_capex,
                "capex_usd": round(dfm_ref_port["total_capex_usd"], 0),
                "expected_unit_cost": round(dfm_ref_port["expected_unit_cost_usd"], 2),
                "mean_otd": round(dfm_ref_port["mean_otd"], 4),
                "worst_case_otd": round(dfm_ref_port["worst_case_otd"], 4),
                "composite_score": round(dfm_ref_port["composite_score"], 2),
            },
            "factory_dfm_neuro_symbolic": {
                "valid_json": ns_out["valid_json"],
                "compile_ms": round(ns_out["latency_ms"] + ns_ref["opt_wall_ms"], 2),
                "neural_ms": ns_out["latency_ms"],
                "refine_ms": round(ns_ref["opt_wall_ms"], 2),
                "shifts": ns_shifts,
                "token_split": ns_out["accounting"],
                "spatial_valid": ns_port["spatial_valid"],
                "within_capex": ns_port["total_capex_usd"] <= max_capex,
                "capex_usd": round(ns_port["total_capex_usd"], 0),
                "expected_unit_cost": round(ns_port["expected_unit_cost_usd"], 2),
                "mean_otd": round(ns_port["mean_otd"], 4),
                "worst_case_otd": round(ns_port["worst_case_otd"], 4),
                "composite_score": round(ns_port["composite_score"], 2),
            },
        })

    del tcd4
    del ar4

    # Evaluate Factory-DFM-14B-RLVR zero-shot + verifier-refined cleanly
    tcd14 = LocalTCDFMFactoryCompiler(bundle_dir=DEFAULT_TCD_14B, label="Factory-DFM-14B-RLVR")
    _ = tcd14.compile_plan(raw_prompts_schemas[0][0], raw_prompts_schemas[0][1])

    for b_idx, bom in enumerate(boms):
        prompt, schema, req_classes = raw_prompts_schemas[b_idx]
        dags, dems, max_capex = bom["process_dags"], bom["demands"], bom["max_capex_usd"]
        t14_out = tcd14.compile_plan(prompt, schema)
        t14_fg, t14_shifts = decode_flat_plan_to_factory(f"{bom['name']}_TCD14B", t14_out["plan"], req_classes, dags, catalog)
        t14_eval = run_forge_portfolio(t14_fg, dems, shifts=t14_shifts, pack=True)
        t14_port = t14_eval["portfolio"]

        t14_ref = run_forge_sa_optimize(t14_fg, dems, max_capex_usd=max_capex, shifts=t14_shifts, iters=25, seed=301 + b_idx)
        t14_ref_port = t14_ref["portfolio"]

        bom_reports[b_idx]["factory_dfm_14b_zeroshot"] = {
            "valid_json": t14_out["valid_json"],
            "compile_ms": t14_out["latency_ms"],
            "shifts": t14_shifts,
            "token_split": t14_out["accounting"],
            "spatial_valid": t14_port["spatial_valid"],
            "within_capex": t14_port["total_capex_usd"] <= max_capex,
            "capex_usd": round(t14_port["total_capex_usd"], 0),
            "expected_unit_cost": round(t14_port["expected_unit_cost_usd"], 2),
            "mean_otd": round(t14_port["mean_otd"], 4),
            "worst_case_otd": round(t14_port["worst_case_otd"], 4),
            "composite_score": round(t14_port["composite_score"], 2),
        }
        bom_reports[b_idx]["factory_dfm_14b_verifier_refined"] = {
            "valid_json": t14_out["valid_json"],
            "compile_ms": round(t14_out["latency_ms"] + t14_ref["opt_wall_ms"], 2),
            "refine_ms": round(t14_ref["opt_wall_ms"], 2),
            "shifts": t14_shifts,
            "spatial_valid": t14_ref_port["spatial_valid"],
            "within_capex": t14_ref_port["total_capex_usd"] <= max_capex,
            "capex_usd": round(t14_ref_port["total_capex_usd"], 0),
            "expected_unit_cost": round(t14_ref_port["expected_unit_cost_usd"], 2),
            "mean_otd": round(t14_ref_port["mean_otd"], 4),
            "worst_case_otd": round(t14_ref_port["worst_case_otd"], 4),
            "composite_score": round(t14_ref_port["composite_score"], 2),
        }

    del tcd14

    # Aggregate summaries across all 3 BOMs
    def agg(key: str) -> Dict[str, Any]:
        scores = [r[key]["composite_score"] for r in bom_reports]
        w_otds = [r[key]["worst_case_otd"] for r in bom_reports]
        m_otds = [r[key]["mean_otd"] for r in bom_reports]
        costs = [r[key]["expected_unit_cost"] for r in bom_reports]
        lats = [r[key]["compile_ms"] for r in bom_reports]
        valids = [r[key].get("valid_json", True) and r[key]["spatial_valid"] for r in bom_reports]
        return {
            "mean_composite_score": round(sum(scores) / len(scores), 2),
            "mean_otd": round(sum(m_otds) / len(m_otds), 4),
            "mean_worst_case_otd": round(sum(w_otds) / len(w_otds), 4),
            "mean_unit_cost_usd": round(sum(costs) / len(costs), 2),
            "mean_compile_ms": round(sum(lats) / len(lats), 2),
            "all_valid": all(valids),
        }

    summary = {k: agg(k) for k in [
        "static_milp",
        "cold_sa_cpp",
        "qwen3_4b_ar_zeroshot",
        "factory_dfm_4b_zeroshot",
        "factory_dfm_4b_verifier_refined",
        "factory_dfm_neuro_symbolic",
        "factory_dfm_14b_zeroshot",
        "factory_dfm_14b_verifier_refined",
    ]}

    for k, v in summary.items():
        print(
            f"      {k:34s} | score={v['mean_composite_score']:7.2f} | "
            f"worst_OTD={v['mean_worst_case_otd']*100:5.1f}% | "
            f"unit_cost=${v['mean_unit_cost_usd']:6.2f} | "
            f"lat={v['mean_compile_ms']:7.1f}ms | valid={v['all_valid']}"
        )

    # Gate 2A & 2B Checks
    usd_ok = os.path.exists(USD_DEMO_OUT) and os.path.getsize(USD_DEMO_OUT) > 500
    g2_checks = {
        "gate2a_50station_1yr_lt_5ms": g2a["mean_1yr_50station_ms"] < 5.0,
        "gate2a_little_law_zero_drift": (g2a["mm1_little_law_rel_err"] < 1e-6 and g2a["mm4_little_law_rel_err"] < 1e-6),
        "gate2a_erlang_c_rho_lt_1pct": (g2a["mm1_rho_rel_err"] < 0.01 and g2a["mm4_rho_rel_err"] < 0.01),
        "gate2a_openusd_export_valid": usd_ok,
        "gate2b_dfm_4b_beats_ar_latency": summary["factory_dfm_4b_zeroshot"]["mean_compile_ms"] < summary["qwen3_4b_ar_zeroshot"]["mean_compile_ms"],
        "gate2b_neuro_symbolic_beats_static_milp": summary["factory_dfm_neuro_symbolic"]["mean_composite_score"] > summary["static_milp"]["mean_composite_score"],
        "gate2b_neuro_symbolic_beats_cold_sa": summary["factory_dfm_neuro_symbolic"]["mean_composite_score"] >= summary["cold_sa_cpp"]["mean_composite_score"],
        "gate2b_neuro_symbolic_beats_ar_score": summary["factory_dfm_neuro_symbolic"]["mean_composite_score"] > summary["qwen3_4b_ar_zeroshot"]["mean_composite_score"],
        "gate2b_live_crisis_reopt_lt_2000ms": all(r["factory_dfm_neuro_symbolic"]["compile_ms"] < 2000.0 for r in bom_reports),
        "gate2b_all_dfm_within_capex": all(r["factory_dfm_neuro_symbolic"]["within_capex"] for r in bom_reports),
        "gate2b_all_dfm_layouts_spatially_valid": summary["factory_dfm_neuro_symbolic"]["all_valid"],
    }
    gate2_passed = all(g2_checks.values())

    report = {
        "gate2_passed": gate2_passed,
        "gate2_checks": g2_checks,
        "total_bench_sec": round(time.perf_counter() - t_start, 2),
        "gate2a_cpp_core": g2a,
        "gate2b_summary": summary,
        "gate2b_boms": bom_reports,
    }
    with open(RESULTS_OUT, "w") as f:
        json.dump(report, f, indent=2)

    print(f"\n=== GATE 2 VERDICT: {'PASS' if gate2_passed else 'FAIL'} ===")
    for k, v in g2_checks.items():
        print(f"  [{'PASS' if v else 'FAIL'}] {k}")
    print(f"Saved Gate 2 benchmark JSON -> {RESULTS_OUT}")
    print(f"Saved OpenUSD (.usda) scene -> {USD_DEMO_OUT}")


if __name__ == "__main__":
    main()
