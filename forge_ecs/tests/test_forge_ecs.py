"""End-to-end integration tests for Path 2 (ForgeECS + PrintGuard F-IR handoff + OpenUSD + forge-view)."""

import glob
import json
import os
import subprocess
import sys

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
sys.path.insert(0, os.path.join(REPO_ROOT, "printguard/python"))
sys.path.insert(0, os.path.join(REPO_ROOT, "forge_ecs/agent"))

from factory_compiler import (
    get_brick_catalog,
    run_forge_portfolio,
    run_forge_sa_optimize,
    solve_static_milp_baseline,
)
from pipeline import verify_pdf_and_step

MECH_DIR = os.path.join(REPO_ROOT, "data/raw/devcom-supi/sUPI Mechanicals")
FORGE_VIEW = os.path.join(REPO_ROOT, "build/forge_view")


def test_printguard_to_forge_ecs_end_to_end_devcom():
    cat = get_brick_catalog()
    assert len(cat) >= 24

    dags = []
    for pdf in sorted(glob.glob(os.path.join(MECH_DIR, "19200_1312251[45678]_v3-3.pdf"))):
        rep = verify_pdf_and_step(pdf, pdf.replace(".pdf", ".stp"))
        dag = rep["process_dag"]
        for n in dag["nodes"]:
            n["est_cycle_time_min"] = max(12.0, float(n.get("est_cycle_time_min", 15.0)))
        dags.append(dag)
    assert len(dags) == 5

    dems = [
        {"part_id": "13122514", "annual_qty": 3200, "due_lead_hours": 96.0, "raw_material_usd": 38.0, "late_penalty_usd": 150.0, "scrap_cost_usd": 160.0, "base_rework_prob": 0.05, "unrecoverable_scrap_prob": 0.008, "is_npi": False},
        {"part_id": "13122515", "annual_qty": 3200, "due_lead_hours": 96.0, "raw_material_usd": 32.0, "late_penalty_usd": 140.0, "scrap_cost_usd": 140.0, "base_rework_prob": 0.04, "unrecoverable_scrap_prob": 0.007, "is_npi": False},
        {"part_id": "13122516", "annual_qty": 2400, "due_lead_hours": 120.0, "raw_material_usd": 28.0, "late_penalty_usd": 130.0, "scrap_cost_usd": 120.0, "base_rework_prob": 0.06, "unrecoverable_scrap_prob": 0.010, "is_npi": False},
        {"part_id": "13122517", "annual_qty": 3000, "due_lead_hours": 96.0, "raw_material_usd": 40.0, "late_penalty_usd": 150.0, "scrap_cost_usd": 165.0, "base_rework_prob": 0.05, "unrecoverable_scrap_prob": 0.008, "is_npi": False},
        {"part_id": "13122518", "annual_qty": 2800, "due_lead_hours": 96.0, "raw_material_usd": 35.0, "late_penalty_usd": 145.0, "scrap_cost_usd": 150.0, "base_rework_prob": 0.04, "unrecoverable_scrap_prob": 0.008, "is_npi": False},
        {"part_id": "13122514", "annual_qty": 450, "due_lead_hours": 36.0, "raw_material_usd": 52.0, "late_penalty_usd": 280.0, "scrap_cost_usd": 210.0, "base_rework_prob": 0.07, "unrecoverable_scrap_prob": 0.010, "is_npi": True},
    ]

    milp_fg, _ = solve_static_milp_baseline("DEVCOM_TEST_MILP", dags, dems, cat, max_capex_usd=11500000.0, shifts=2)
    milp_res = run_forge_portfolio(milp_fg, dems, shifts=2, pack=True)
    assert milp_res["spatial"]["valid"] is True

    usd_tmp = os.path.join(REPO_ROOT, "data/cache/test_devcom_factory.usda")
    os.makedirs(os.path.dirname(usd_tmp), exist_ok=True)
    opt_res = run_forge_sa_optimize(milp_fg, dems, max_capex_usd=11500000.0, shifts=2, iters=35, seed=77, export_usd=usd_tmp)
    assert opt_res["spatial"]["valid"] is True
    assert opt_res["portfolio"]["total_capex_usd"] <= 11500000.0
    assert opt_res["portfolio"]["composite_score"] > milp_res["portfolio"]["composite_score"]
    assert opt_res["opt_wall_ms"] < 2000.0
    assert os.path.exists(usd_tmp) and os.path.getsize(usd_tmp) > 500


def test_forge_view_headless_snapshot():
    assert os.path.exists(FORGE_VIEW), "forge_view binary missing"
    bmp_out = os.path.join(REPO_ROOT, "data/cache/test_view_snapshot.bmp")
    os.makedirs(os.path.dirname(bmp_out), exist_ok=True)
    if os.path.exists(bmp_out):
        os.remove(bmp_out)
    env = dict(os.environ)
    env.setdefault("SDL_VIDEODRIVER", "dummy")
    proc = subprocess.run([FORGE_VIEW, "--headless-snapshot", bmp_out, "--snapshot-reopt"], capture_output=True, text=True, check=True, env=env)
    assert "Saved headless forge-view snapshot" in proc.stdout
    assert os.path.exists(bmp_out) and os.path.getsize(bmp_out) > 1000000
