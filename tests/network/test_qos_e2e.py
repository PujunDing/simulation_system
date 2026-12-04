"""T04/T08 paired experiment. Exercise the same CLI used by the workbench, retain run bundles."""
import csv
import json
from pathlib import Path
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from uuid import uuid4

ROOT = Path(__file__).resolve().parents[2]
RUNNER = ROOT / "runner/run.py"
MODES = {"A": "A_fifo", "B": "B_marked_fifo", "C": "C_marked_wrr", "Washed": "C_marked_wrr"}


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def run_policy(args):
    name, mode, batch, root = args
    scenario = read_json(ROOT/f"configs/network/{name}-competition.json")
    scenario["network"]["ingress_clear_dscp"] = mode == "Washed"
    snapshot = root/f"{name}-{mode}.json"
    snapshot.write_text(json.dumps(scenario, ensure_ascii=False), encoding="utf-8")
    identifier = f"qos-{batch}-{name}-{mode.lower()}"
    folder = ROOT / "runs" / identifier
    command = [sys.executable, "-B", RUNNER, "start", "--scenario", snapshot,
               "--comparison", MODES[mode], "--run-id", identifier]
    proc = subprocess.run(command, capture_output=True, cwd=ROOT)
    status = read_json(folder / "status.json")
    assert proc.returncode == 0 and status["state"] == "completed", (folder, status, proc.stderr)
    subprocess.run([sys.executable, "-B", RUNNER, "verify", folder/"result.json"], check=True)
    return (name,mode), folder


def service(folder, direction):
    with (folder/"native/core-queue.csv").open() as f:
        return [r for r in csv.DictReader(f) if r["direction"] == direction]


def sequence(rows):
    return [(r["time_ns"], r["event"], r["packet_id"], r["wire_bytes"]) for r in rows]


def verify_endpoint_timestamps(folder):
    endpoint = {}
    with (folder/"native/ppp-frames.csv").open() as trace:
        for row in csv.DictReader(trace):
            if row["node"] in ("sender","receiver") and row["event"] in ("tx","rx"):
                attempt = int(row["packet_id"].rsplit("-", 1)[1])
                endpoint[row["event"], row["node"], attempt] = (int(row["time_ns"]), int(row["wire_bytes"]))
    with (folder/"events.ndjson").open() as stream:
        for data in stream:
            event = json.loads(data)
            action = {"packet_sent":"tx", "packet_received":"rx"}.get(event["event_type"])
            if action:
                d = event["details"]
                assert endpoint[action,d["node"],d["packet_id"]] == (event["sim_time_ns"], d["wire_bytes"])


def verify_gcc_feedback(folder):
    with (folder/"native/rtc-gcc-receiver.csv").open() as f:
        reports = {r["id"]: r for r in csv.DictReader(f) if r["event"] == "reported"}
    with (folder/"native/rtc-gcc-sender.csv").open() as f:
        applied = [r for r in csv.DictReader(f) if r["event"] == "applied"]
    assert applied
    for r in applied:
        report = reports[r["id"]]
        assert int(r["time_ns"]) > int(report["time_ns"])
        assert int(r["rate_bps"]) == int(report["rate_bps"])


def test_shared_bottleneck_pairs():
    names = ("vobree", "webrtc")
    assert all((ROOT/f"configs/network/{name}-competition.json").is_file() for name in names), "missing paired scenarios"
    batch = uuid4().hex[:10]
    root = ROOT / "build/network-pairs" / batch
    root.mkdir(parents=True)
    jobs = [(name, mode, batch, root) for name in names for mode in MODES]
    with ThreadPoolExecutor(max_workers=3) as pool:
        folders = dict(pool.map(run_policy, jobs))
    report = {}
    for name in names:
        direction = "uplink" if name == "vobree" else "downlink"
        records = {mode: service(folders[name,mode], direction) for mode in MODES}
        assert sequence(records["A"]) == sequence(records["B"]) == sequence(records["Washed"])
        assert sequence(records["C"]) != sequence(records["B"])
        assert all(r["outer_dscp"] == "0" and r["queue_class"] == "ordinary" for r in records["Washed"])
        assert all(r["outer_dscp"] == "0" and r["queue_class"] == "fifo" for r in records["A"])
        assert {r["outer_dscp"] for r in records["B"]} == {"0","34"}
        assert {r["queue_class"] for r in records["C"]} == {"high","ordinary"}
        summaries = {}
        for mode in MODES:
            folder = folders[name,mode]
            verify_endpoint_timestamps(folder)
            if name == "webrtc":
                verify_gcc_feedback(folder)
            result = read_json(folder/"summary.json")
            result.pop("run_id")
            assert result.pop("comparison") == MODES[mode]
            summaries[mode] = result
            qos = [json.loads(line) for line in (folder/"queue-stats.ndjson").read_text().splitlines()]
            active = [q for q in qos if q["direction"] == direction]
            classes = {}
            for row in active:
                assert row["offered_wire_bytes"] == row["admitted_wire_bytes"] + row["admission_drop_wire_bytes"]
                assert row["start_occupancy_wire_bytes"] + row["admitted_wire_bytes"] == row["dequeued_wire_bytes"] + row["end_occupancy_wire_bytes"]
                classes[row["traffic"]] = {"dequeued_wire_bytes":row["dequeued_wire_bytes"],
                                           "mean_wait_ms": row["mean_wait_ms"]["value"]}
            for traffic in ("background","ordinary_media","high_media"):
                assert classes[traffic]["dequeued_wire_bytes"] > 0
            metric = "point_cloud" if name == "vobree" else "stereo_video"
            report[f"{name}-{mode}"] = {"run_id":folder.name, "business_metrics":result[metric],
                                        "receiver_ip_throughput_mbps":result["receiver_ip_throughput_mbps"],
                                        "queue_service":classes}
        assert summaries["A"] == summaries["B"] == summaries["Washed"]
    (root/"report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    print("Paired simulation report", root/"report.json")


if __name__ == "__main__":
    test_shared_bottleneck_pairs()
