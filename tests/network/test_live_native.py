"""R07/T07-T08. Compare live frame records to the native packet/frame archive."""

import csv
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

import pytest


ROOT = Path(__file__).resolve().parents[2]
MILESTONES = {
    "frame_generated", "frame_released", "frame_delivered", "frame_closed",
    "decode_ready", "display_slot",
}


def records(path):
    with path.open(encoding="utf-8") as trace:
        return [json.loads(line) for line in trace]


def projected(events):
    first_sources = set()
    for event in events:
        kind = event["event_type"]
        tx_id = event.get("tx_frame_id", -1)
        details = event["details"]
        if kind == "packet_sent" and details["role"] == "source" and tx_id not in first_sources:
            first_sources.add(tx_id)
            kind, details = "first_source_sent", {}
        elif kind not in MILESTONES:
            continue
        yield dict(sim_time_ns=event["sim_time_ns"], event_type=kind, tx_frame_id=tx_id,
                   source_frame_id=event.get("source_frame_id", -1), details=details)


@pytest.mark.parametrize("business", ["vobree", "webrtc"])
def test_live_native_frame_records_equal_archived_observations(business):
    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    with TemporaryDirectory(dir=build, prefix=f"live-{business}-") as job:
        folder = Path(job)
        command = [
            sys.executable, "-B", ROOT / f"models/apps/{business}/run_{business}.py",
            "--scenario", ROOT / f"configs/{business}/scenario.json",
            "--run-id", f"live-native-{business}", "--out",
        ]
        ordinary = folder / "ordinary"
        live = folder / "live"
        env = dict(os.environ, TEMP=job, TMP=job, TMPDIR=job, SIM_WORKBENCH_LIVE="0")
        subprocess.run([*command, ordinary], cwd=ROOT, env=env, check=True)
        env["SIM_WORKBENCH_LIVE"] = "1"
        subprocess.run([*command, live], cwd=ROOT, env=env, check=True)

        assert not (ordinary / "live.ndjson").exists()
        finalized = records(live / "events.ndjson")
        assert finalized == records(ordinary / "events.ndjson")
        windows = records(live / "network-activity.ndjson")
        first = windows[0]
        assert (first["version"], first["run_id"], first["start_ns"], first["end_ns"]) == (
            1, f"live-native-{business}", 0, 100_000_000
        )
        direction = "uplink" if business == "vobree" else "downlink"
        ports = (("sender", "ppp0"), ("r1", "ppp1"), ("r2", "ppp1")) if business == "vobree" else (
            ("receiver", "ppp0"), ("r2", "ppp0"), ("r1", "ppp0")
        )
        sent = dict.fromkeys(ports, 0)
        with (live / "ppp-frames.csv").open(newline="") as raw:
            for row in csv.DictReader(raw):
                port = row["node"], row["interface"]
                if int(row["time_ns"]) >= first["end_ns"]:
                    break
                if port in sent and row["event"] == "tx" and row["packet_id"].startswith(("high_media-", "ordinary_media-")):
                    sent[port] += int(row["wire_bytes"])
        assert sum(sent.values()) > 0
        assert [hop[0] for hop in first[direction]] == list(sent.values())
        assert windows == records(ordinary / "network-activity.ndjson")
        compact = folder / "compact"
        subprocess.run([*command, compact], cwd=ROOT,
                       env={**env, "SIM_WORKBENCH_LIVE": "0", "SIM_WORKBENCH_COMPACT": "1"}, check=True)
        assert records(compact / "events.ndjson") == finalized
        assert records(compact / "network-activity.ndjson") == windows
        assert not (compact / "core-queue.csv").exists()
        vector = compact / "native.vec"
        if vector.exists():
            assert not any(line[:1].isdigit() for line in vector.read_text().splitlines())
        from analysis.metrics import compact_queue_statistics, queue_statistics
        window = json.loads((ROOT / f"configs/{business}/scenario.json").read_bytes())["window"]
        label = "vobree_uplink" if business == "vobree" else "webrtc_stereo_downlink"
        args = (f"live-native-{business}", label, window["start_ns"], window["end_ns"])
        assert sorted(map(lambda r: json.dumps(r, sort_keys=True), compact_queue_statistics(compact / "queue-summary.csv", *args))) == sorted(
            map(lambda r: json.dumps(r, sort_keys=True), queue_statistics(ordinary / "core-queue.csv", *args))
        )
        emitted = records(live / "live.ndjson")
        timestamps = [event["sim_time_ns"] for event in emitted]
        assert timestamps and timestamps == sorted(timestamps)
        assert {"first_source_sent", "frame_delivered", "decode_ready"} <= {
            event["event_type"] for event in emitted
        }
        key = lambda row: json.dumps(row, sort_keys=True)
        assert sorted(map(key, emitted)) == sorted(map(key, projected(finalized)))
