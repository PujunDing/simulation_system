"""R02/T02. Keep the packet tape fixed while moving only the receiver's close limit."""
import csv
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build/vobree-grace"
BASE = ROOT / "configs/vobree/continuous/scenario-mid280.json"


def run(name, config):
    path = BUILD / name
    path.mkdir(exist_ok=True, parents=True)
    scenario = path / "scenario.json"
    scenario.write_text(json.dumps(config), encoding="utf8")
    with (path / "worker.log").open("w") as log:
        subprocess.run([sys.executable, "models/apps/vobree/run_vobree.py", "--out", str(path),
                        "--scenario", str(scenario), "--run-id", name], cwd=ROOT, stdout=log,
                       stderr=subprocess.STDOUT, check=True)
    with (path / "events.ndjson").open() as events:
        return [json.loads(e) for e in events]


def select(events, kind, frame):
    return [(e["sim_time_ns"], e["details"]) for e in events if e["event_type"] == kind
            and e.get("tx_frame_id") == frame]


def store_media(config, media):
    path = BUILD / "controlled-input.json"
    path.write_text(json.dumps(media), encoding="utf8")
    config["media_manifest"] = dict(path=path.relative_to(ROOT).as_posix(),
                                    sha256=hashlib.sha256(path.read_bytes()).hexdigest())


class ReceiveGrace(unittest.TestCase):
    def test_low_completeness_mode_uses_original_hard_deadline(self):
        sys.path.insert(0, str(ROOT))
        from runner.run import adjusted_scenario
        config = json.loads(BASE.read_bytes())
        guarded = adjusted_scenario(config, None, "adaptive_low", wait_cost_per_ms=.00075)
        self.assertEqual(guarded["receiver_wait"],
                         dict(mode="adaptive_low", extra_ns=0, cost_per_ms=.00075))
        self.assertEqual(guarded["network"], config["network"])
        self.assertEqual(guarded["window"], config["window"])
        self.assertEqual(guarded["media_manifest"], config["media_manifest"])
        with self.assertRaisesRegex(ValueError, "receiver_wait"):
            adjusted_scenario(config, None, "adaptive_low", receive_grace_ms=1)

    def test_holding_incomplete_frames_in_the_mid280_prefix(self):
        config = json.loads(BASE.read_bytes())
        normal = run("mid280-adaptive", config)
        config["receiver_wait"] = dict(mode="hold_to_deadline", extra_ns=0)
        held = run("mid280-hold", config)
        config["receiver_wait"]["extra_ns"] = 20000000
        extended = run("mid280-hold20", config)
        media = json.loads((ROOT / config["media_manifest"]["path"]).read_bytes())
        prolonged = 0
        for i, frame in enumerate(media["frames"]):
            t0, d0 = select(normal, "frame_closed", i)[0]
            t1, d1 = select(held, "frame_closed", i)[0]
            t2, d2 = select(extended, "frame_closed", i)[0]
            self.assertLessEqual(t0, t1)
            self.assertLessEqual(t1, t2)
            if d1["reason"] != "complete":
                self.assertEqual(t1, frame["hard_deadline_ns"])
            if d2["reason"] != "complete":
                self.assertEqual(t2, frame["hard_deadline_ns"] + 20000000)
            if t1 > t0:
                prolonged += 1
            for kind in ("packet_sent", "packet_received"):
                self.assertEqual(select(normal, kind, i), select(held, kind, i))
                self.assertEqual(select(normal, kind, i), select(extended, kind, i))
        self.assertGreater(prolonged, 0)

    def test_budgeted_soft_deadline_keeps_partial_frame_open(self):
        sys.path.insert(0, str(ROOT))
        from runner.run import adjusted_scenario

        config = json.loads(BASE.read_bytes())
        media = json.loads((ROOT / config["media_manifest"]["path"]).read_bytes())
        config["receiver_wait"] = dict(mode="adaptive_low", extra_ns=0, min_collection_ns=120000000)
        candidate = adjusted_scenario(config, None, wait_cost_per_ms=.00075)
        self.assertEqual(candidate["receiver_wait"]["min_collection_ns"], 120000000)
        held = run("mid280-budgeted-soft", candidate)
        partial = 0
        for i, frame in enumerate(media["frames"]):
            time_ns, close = select(held, "frame_closed", i)[0]
            if close["reason"] != "complete":
                earliest = min(frame["release_ns"] + 120000000, frame["hard_deadline_ns"])
                self.assertGreaterEqual(time_ns, earliest)
                self.assertLessEqual(time_ns, frame["hard_deadline_ns"])
                partial += 1
        self.assertGreater(partial, 0)

    def test_only_receiver_limit_moves_and_late_group_is_observed(self):
        BUILD.mkdir(exist_ok=True, parents=True)
        config = json.loads(BASE.read_bytes())
        config["network"]["impairments"] = dict(mode="none")
        config["network"]["uplink"]["core"]["propagation_ns"] = 65_000_000
        config["window"] = dict(start_ns=0, end_ns=250_000_000, follow_up_ns=250_000_000)
        config["codec_timing"]["encode"] = dict(mode="fixed", duration_ns=0, basis="estimated",
                                                 source_note="Controlled absolute release clock.")
        units = [dict(unit_id=i, length_bytes=14400, source_symbols=12, score=.75) for i in [4, 7]]
        frames = [dict(source_frame_id=i, generated_ns=t, release_ns=t + 1000000,
                       hard_deadline_ns=t + 180000000, units=units) for i, t in enumerate([0, 200000000])]
        media = dict(schema_version="1.0", provenance="synthetic_trace", business="vobree_uplink",
                     asset_id="controlled-receiver-late-group", payload_mode="trace_only", codec="octree",
                     unit_kind="fec_group", frames=frames)
        store_media(config, media)
        calibration = run("calibration", config)
        recoveries = select(calibration, "unit_recovered", 0)
        self.assertEqual(len(recoveries), 2)
        hard = sum(t for t, _ in recoveries) // 2
        frames[0]["hard_deadline_ns"] = hard
        store_media(config, media)
        fixed = {}
        for mode, grace in [("adaptive", 0), ("hold_to_deadline", 0), ("hold_to_deadline", 20000000)]:
            name = f"{mode}-{grace}"
            config["receiver_wait"] = dict(mode=mode, extra_ns=grace)
            events = fixed[name] = run(name, config)
            units_at_close = select(events, "unit_recovered", 0)
            self.assertEqual(len(units_at_close), 2 if grace else 1)
            self.assertEqual(len(select(events, "unit_recovered", 1)), 2)
            with (BUILD / name / "vo-wait.csv").open() as f:
                close = next(r for r in csv.DictReader(f) if r["event"] == "close" and r["tx_frame_id"] == "0")
            self.assertEqual(int(close["hard_deadline_ns"]), hard)
            self.assertEqual(int(close["receiver_deadline_ns"]), hard + grace)
            self.assertEqual(int(close["recovered_by_original_deadline_bytes"]), 14400)
            self.assertEqual(int(close["recovered_by_original_deadline_units"]), 1)
            self.assertEqual(int(close["recovered_source_bytes"]), len(units_at_close) * 14400)
            self.assertEqual(close["wait_mode"], mode)
            if grace:
                self.assertGreater(units_at_close[-1][0], hard)
                self.assertLess(units_at_close[-1][0], hard + grace)
                self.assertEqual(select(events, "frame_closed", 0)[0][0], units_at_close[-1][0])
                late_group = units_at_close[-1][1]["unit_id"]
                received_late = [(t,d) for t,d in select(events,"packet_received",0) if t>hard
                                 and d.get("unit_id")==late_group and d["role"]=="source"]
                self.assertTrue(received_late)
                self.assertEqual(received_late[-1][0], units_at_close[-1][0])
        for other in ("hold_to_deadline-0", "hold_to_deadline-20000000"):
            for fid in (0, 1, None):
                for kind in ("packet_sent", "packet_received"):
                    self.assertEqual(select(fixed["adaptive-0"], kind, fid), select(fixed[other], kind, fid))
            self.assertEqual(select(fixed["adaptive-0"], "frame_closed", 1), select(fixed[other], "frame_closed", 1))
            self.assertEqual((BUILD / "adaptive-0/vo-budget.csv").read_bytes(),
                             (BUILD / other / "vo-budget.csv").read_bytes())

    def test_rejects_incompatible_grace_and_clipped_followup(self):
        sys.path.insert(0, str(ROOT))
        from models.apps.vobree.run_vobree import compile_input
        folder = BUILD / "validation"
        folder.mkdir(parents=True, exist_ok=True)
        cfg = json.loads(BASE.read_bytes())
        for mode, extra in [("adaptive", 1), ("hold_to_deadline", 50000001), ("hold_to_deadline", -1)]:
            cfg["receiver_wait"] = dict(mode=mode, extra_ns=extra)
            with self.assertRaisesRegex(ValueError, "receiver_wait"):
                compile_input(cfg, folder)
        cfg["receiver_wait"] = dict(mode="hold_to_deadline", extra_ns=50000000)
        cfg["window"]["follow_up_ns"] = 0
        with self.assertRaisesRegex(ValueError, "follow_up_ns"):
            compile_input(cfg, folder)


if __name__ == "__main__":
    unittest.main()
