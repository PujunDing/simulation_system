"""Run the two desktop media on all eight paper paths; retain independently audited archives."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import sys
from uuid import uuid4

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from analysis.audit_run import audit
from runner.environments import CATALOG
from runner.store import read_json, write_json

SOURCES = {
    "cloud": ("configs/vobree/environments/scenario-mid280.json", "uplink"),
    "vr": ("configs/webrtc/scenario-measured-h264.json", "downlink"),
}


def check(job):
    batch, name, entry = job
    config, direction = SOURCES[name]
    run_id = f"matrix-{batch}-{name}-{entry['id']}"
    offset = entry["step_ms"][0] - 100 if entry["step_ms"] else 0
    args = [sys.executable, "-B", "runner/run.py", "start", "--scenario", config,
            "--environment", entry["id"], "--path-offset-ms", str(offset),
            "--comparison", "A_fifo", "--run-id", run_id]
    proc = subprocess.run(args, cwd=ROOT, capture_output=True, encoding="utf-8")
    if proc.returncode:
        raise RuntimeError(f"{run_id}\n{proc.stdout}\n{proc.stderr}")
    archive = ROOT / "runs" / run_id
    accounting = audit(archive / "result.json")
    snapshot = read_json(archive / "scenario.json")
    summary = read_json(archive / "summary.json")
    condition = summary["network_condition"]
    if (condition["paper_environment"] != entry["id"] or condition["media_direction"] != direction
            or condition["path_offset_ms"] != offset or condition["background_mode"] != "none"
            or snapshot["network"]["impairments"]["trace"]["sha256"] != entry["trace_sha256"]):
        raise ValueError(f"{run_id} used a different network than the selected paper environment")
    if not accounting["ip_bytes"]:
        raise ValueError(f"{run_id} has no received media in the measurement window")
    with (archive / "frames.ndjson").open(encoding="utf-8") as stream:
        count = sum(1 for _ in stream)
    return {"run_id":run_id, "source":config, "comparison":summary["comparison"],
            "network_condition":condition, "frames":count,
            "trace_sha256":entry["trace_sha256"], "audit":accounting}


def main():
    batch = uuid4().hex[:10]
    entries = read_json(CATALOG)["entries"]
    jobs = [(batch, name, entry) for name in SOURCES for entry in entries]
    destination = ROOT / "build" / f"dual-matrix-{batch}"
    destination.mkdir(parents=True)
    with ThreadPoolExecutor(max_workers=2) as workers:
        rows = list(workers.map(check, jobs))
    write_json(destination / "results.json", rows)
    print(f"{len(rows)} runs verified. {destination / 'results.json'}")


if __name__ == "__main__":
    main()
