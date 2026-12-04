"""End-to-end check of measured stereo AUs through the public runner and real receive events."""
from collections import defaultdict
from configparser import ConfigParser
import json
from pathlib import Path
import subprocess
import sys
from uuid import uuid4

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from analysis.audit_run import audit
from runner.store import read_json


@pytest.mark.parametrize("mismatch", ["bitstream", "frames"])
def test_refuse_decoded_preview_from_a_different_encoding_or_frame_set(tmp_path, mismatch):
    from runner.run import freeze_preview
    scenario = read_json(ROOT / "configs/webrtc/scenario-measured-h264.json")
    media_ref = scenario["media_manifest"]
    media = read_json(ROOT / media_ref["path"])
    if mismatch == "bitstream":
        media["media"]["sha256"] = "0" * 64
    else:
        media["frames"].pop()
    with pytest.raises(ValueError, match="码流|帧编号"):
        freeze_preview(media_ref, media, tmp_path, ROOT)


@pytest.mark.parametrize(("sample", "codec", "environment"), [
    ("measured", "h264", "mid280"), ("measured", "h265", "high400"),
    ("head-motion", "h264", "mid280"), ("head-motion", "h265", "burst320"),
])
def test_measured_stereo_from_packets_to_display(sample, codec, environment):
    scenario = ROOT / f"configs/webrtc/scenario-{sample}-{codec}.json"
    run_id = f"stereo-proof-{codec}-{uuid4().hex[:10]}"
    archive = ROOT / "runs" / run_id
    result = subprocess.run(
        [sys.executable, "-B", ROOT / "runner/run.py", "start", "--scenario", scenario,
         "--environment", environment, "--run-id", run_id],
        cwd=ROOT, capture_output=True, encoding="utf-8",
    )
    assert result.returncode == 0, result.stdout + result.stderr
    assert audit(archive / "result.json")["ip_bytes"] > 0
    worker = read_json(archive / "worker-scenario.json")
    source = read_json(archive / worker["media_manifest"]["path"])
    assert source["codec"] == codec and source["payload_mode"] == "encoded_bytes"
    assert (archive / source["media"]["path"]).is_file()
    assert worker["network"]["bottleneck_direction"] == "downlink"

    endpoint = ConfigParser()
    endpoint.read(archive / worker["endpoint_config"]["path"], encoding="utf-8")
    mtu_payload = endpoint["webrtc"].getint("fragment_bytes")
    frames = {r["source_frame_id"]: r for r in source["frames"]}
    received = defaultdict(set)
    transmitted = set()
    displayed = set()
    feedback = 0
    preview = read_json(archive / "preview/stereo.json")
    assert preview["provenance"] == "decoded_stereo_video"
    preview_ids = {f["source_frame_id"] for f in preview["frames"]}
    with (archive / "events.ndjson").open(encoding="utf-8") as stream:
        for line in stream:
            event = json.loads(line)
            kind, detail = event["event_type"], event["details"]
            if kind == "packet_received" and detail["role"] == "feedback":
                assert event["direction"] == "uplink"
                feedback += 1
            if kind in {"packet_sent", "packet_received"} and detail["role"] in {"source", "retransmission"}:
                assert event["direction"] == "downlink"
                source_id = event["source_frame_id"]
                index = detail["symbol_index"]
                total = frames[source_id]["encoded_bytes"]
                assert 0 <= index * mtu_payload < total
                assert detail["source_bytes"] == min(mtu_payload, total - index * mtu_payload)
                if kind == "packet_sent":
                    transmitted.add((source_id, index))
                else:
                    assert (source_id, index) in transmitted
                    received[source_id].add(index)
            if kind == "display_slot" and detail["outcome"] == "new":
                source_id = detail["displayed_source_frame_id"]
                frame_bytes = frames[source_id]["encoded_bytes"]
                expected_fragments = (frame_bytes + mtu_payload - 1) // mtu_payload
                assert len(received[source_id]) == expected_fragments
                assert source_id in preview_ids
                displayed.add(source_id)
    assert displayed and feedback
