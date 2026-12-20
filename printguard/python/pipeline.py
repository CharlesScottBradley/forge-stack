"""End-to-end airgapped PrintGuard pipeline bridging Python perception/TC-DFM and C++20 printguard_cli."""

from __future__ import annotations

import json
import os
import subprocess
import tempfile
import time
from typing import Any, Dict, Optional

from pdf_ingest import extract_vector_pdf_to_fir

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
CLI_BIN = os.path.join(REPO_ROOT, "build/printguard_cli")
ASSIST_DB = os.path.join(REPO_ROOT, "data/locked/assist_specs.db")


def run_cpp_verifier(
    part_spec: Dict[str, Any],
    step_path: Optional[str] = None,
    assist_db: str = ASSIST_DB,
    skill_rules_path: Optional[str] = None,
    custom_specs_path: Optional[str] = None,
    shop_rules_path: Optional[str] = None,
) -> Dict[str, Any]:
    with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as tf:
        json.dump(part_spec, tf, indent=2)
        tmp_path = tf.name
    try:
        cmd = [CLI_BIN, "--part-json", tmp_path, "--assist-db", assist_db]
        if step_path:
            cmd += ["--step", step_path]
        if skill_rules_path:
            cmd += ["--skill-rules", skill_rules_path]
        if custom_specs_path:
            cmd += ["--custom-specs", custom_specs_path]
        if shop_rules_path:
            cmd += ["--shop-rules", shop_rules_path]
        proc = subprocess.run(cmd, capture_output=True, text=True, check=True)
        return json.loads(proc.stdout)
    finally:
        if os.path.exists(tmp_path):
            os.remove(tmp_path)


def verify_pdf_and_step(
    pdf_path: str,
    step_path: Optional[str] = None,
    custom_specs_path: Optional[str] = None,
    shop_rules_path: Optional[str] = None,
) -> Dict[str, Any]:
    t0 = time.perf_counter()
    part_spec, _ = extract_vector_pdf_to_fir(pdf_path)
    ingest_ms = (time.perf_counter() - t0) * 1000.0
    report = run_cpp_verifier(
        part_spec,
        step_path=step_path,
        custom_specs_path=custom_specs_path,
        shop_rules_path=shop_rules_path,
    )
    report["ingest_ms"] = round(ingest_ms, 2)
    report["part_spec"] = part_spec
    return report


if __name__ == "__main__":
    import glob

    mech_dir = os.path.join(REPO_ROOT, "data/raw/devcom-supi/sUPI Mechanicals")
    for pdf in sorted(glob.glob(os.path.join(mech_dir, "19200_1312251[45678]_v3-3.pdf"))):
        stp = pdf.replace(".pdf", ".stp")
        res = verify_pdf_and_step(pdf, stp if os.path.exists(stp) else None)
        print(f"\n=== {os.path.basename(pdf)} (passed={res['passed']}, ingest={res['ingest_ms']}ms, cpp_verify={res['verify_ms']:.2f}ms) ===")
        print(
            f"  y145={res['y145_violations']} step_drifts={res['step_drifts']} "
            f"spec_viols={res['spec_violations']} abstained={res['abstained_slots']} "
            f"process_ops={len(res['process_dag']['nodes'])}"
        )
        for d in res["diagnostics"]:
            print(f"  [{d['severity']}] {d['rule_id']} ({d['code']}): {d['message']}")
        ops = " -> ".join(f"{n['op_id']}:{n['process_type']}({n['required_brick']})" for n in res["process_dag"]["nodes"])
        print(f"  ProcessDAG: {ops}")
