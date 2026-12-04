"""R03/T03/T08 regression checks on actual INET packet and playout events."""
import csv
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from jsonschema import Draft202012Validator

ROOT = Path(__file__).resolve().parents[2]
BACKEND = ROOT / "models/apps/webrtc/run_webrtc.py"
CONFIG = ROOT / "configs/webrtc"


class RtcPath(unittest.TestCase):
    def run_case(self, name):
        build = ROOT / "build/webrtc-tests"
        build.mkdir(parents=True, exist_ok=True)
        directory = tempfile.TemporaryDirectory(dir=build)
        self.addCleanup(directory.cleanup)
        out = Path(directory.name)
        subprocess.run([sys.executable, str(BACKEND), "--scenario", str(CONFIG / name),
                        "--out", str(out), "--run-id", "test-rtc"], check=True, cwd=ROOT)
        events = [json.loads(s) for s in (out / "events.ndjson").read_text().splitlines()]
        validator = Draft202012Validator(json.loads((ROOT / "contracts/v1/event.schema.json").read_text("utf-8")))
        for event in events:
            validator.validate(event)
        self.assertEqual([e["seq"] for e in events], list(range(len(events))))
        self.assertEqual(sorted(e["sim_time_ns"] for e in events), [e["sim_time_ns"] for e in events])
        with (out / "ppp-frames.csv").open(newline="") as stream:
            wire = {(row["node"], row["event"], row["packet_id"].rsplit("-", 1)[-1]): row
                    for row in csv.DictReader(stream) if row["node"] in {"sender", "receiver"}}
        for event in events:
            action = {"packet_sent": "tx", "packet_received": "rx"}.get(event["event_type"])
            if action is None:
                continue
            packet = event["details"]
            row = wire[packet["node"], action, str(packet["packet_id"])]
            self.assertEqual(event["sim_time_ns"], int(row["time_ns"]))
            self.assertEqual(packet["wire_bytes"], int(row["wire_bytes"]))
        return events

    def test_au_service_plan_recorded_release_and_unknown_references(self):
        sys.path.insert(0, str(ROOT))
        from models.apps.webrtc.run_webrtc import load_profile, plan_rows
        scenario = json.loads((CONFIG / "scenario.json").read_bytes())
        media = json.loads((CONFIG / "au-h264.json").read_bytes())
        media["frames"][1]["generated_ns"] = 1
        media["frames"][1]["reference_ids"] = None
        profile = load_profile(CONFIG / "endpoint.ini")
        timing = scenario["codec_timing"]
        timing["decode"] = dict(mode="by_source_frame", frames=[
            {"source_frame_id": i, "duration_ns": i+111} for i in range(4)])
        rows = plan_rows(scenario, media, profile)
        self.assertEqual(rows[1][2:4], [3_000_000, 6_000_000])
        self.assertEqual(rows[1][5],112)
        self.assertEqual(rows[1][11],-1)
        timing["release_rule"] = "use_recorded_release"
        with self.assertRaisesRegex(ValueError, "Recorded release"):
            plan_rows(scenario, media, profile)
        for au in media["frames"]:
            au["release_ns"] = au["generated_ns"] + 20_000_000
        rows = plan_rows(scenario, media, profile)
        self.assertEqual(rows[1][2:4], [-1, 20_000_001])

    def test_nack_round_trip_and_timely_rtx(self):
        events = self.run_case("scenario.json")
        packets = [e for e in events if e["event_type"].startswith("packet_")]
        def first(kind, role):
            return next(e for e in packets if e["event_type"] == kind and e["details"]["role"] == role)
        times = [first(kind, role)["sim_time_ns"] for kind, role in [
            ("packet_sent", "feedback"), ("packet_received", "feedback"),
            ("packet_sent", "retransmission"), ("packet_received", "retransmission")]]
        self.assertTrue(all(a <= b for a, b in zip(times, times[1:])))
        self.assertLess(times[0], times[1])
        self.assertLess(times[2], times[3])
        repair = first("packet_received", "retransmission")
        self.assertEqual(repair["details"]["original_packet_id"], 2)
        decoded = [e for e in events if e["event_type"] == "decode_ready"]
        self.assertEqual([e["tx_frame_id"] for e in decoded], [0, 1, 2, 3])
        self.assertEqual(len([e for e in events if e["event_type"] == "frame_generated"]), 4)
        self.assertTrue(all(e["sim_time_ns"] - e["details"]["codec_start_ns"] == 1_000_000 for e in decoded))
        self.assertTrue(any(e["details"].get("outcome") == "initial_wait" for e in events))
        self.assertTrue(any(e["details"].get("outcome") == "repeat" for e in events))
        self.assertTrue(any(e["details"].get("role") == "pose" and e["direction"] == "uplink" for e in events))

    def test_late_rtx_and_hevc_recovery(self):
        events = self.run_case("scenario-late.json")
        late = next(e for e in events if e["event_type"] == "packet_received" and e["details"].get("role") == "retransmission")
        closes = {e["tx_frame_id"]: e for e in events if e["event_type"] == "frame_closed"}
        self.assertGreater(late["sim_time_ns"], closes[0]["sim_time_ns"])
        self.assertEqual(closes[0]["details"]["reason"], "deadline")
        self.assertEqual(closes[1]["details"]["reason"], "dependency_missing")
        shown = [e["details"]["displayed_tx_frame_id"] for e in events if e["details"].get("outcome") == "new"]
        self.assertEqual(shown, [2, 3])


if __name__ == "__main__":
    unittest.main()
