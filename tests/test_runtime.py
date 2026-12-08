"""Independent hand calculations and archive failure-path tests for the real runner."""
import csv
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from analysis.metrics import delivery_jitter, ip_mbps, queue_statistics
from runner.store import checked_path, file_ref, read_json, seal, validate_schema


class MeasurementTests(unittest.TestCase):
    def test_t05_jitter_uses_adjacent_deliveries_and_source_spacing(self):
        frames = [dict(generated_ns=g * 1_000_000, delivered_ns=t * 1_000_000)
                  for g, t in [(0, 10), (20, 35), (40, 52)]]
        self.assertEqual(delivery_jitter(frames, 0, 60_000_000), {"value": 4., "sample_count": 2})
        self.assertEqual(delivery_jitter(frames, 35_000_001, 60_000_000), {"value": 3., "sample_count": 1})
        self.assertIsNone(delivery_jitter(frames[:1], 0, 60_000_000)["value"])

    def test_t05_throughput_in_megabits(self):
        self.assertEqual(ip_mbps(125_000, 1_000_000_000), 1)
        with self.assertRaises(ValueError):
            ip_mbps(1, 0)

    def test_buffer_balance_across_observation_window(self):
        with tempfile.TemporaryDirectory(dir=ROOT/"build") as folder:
            path = Path(folder)/"core.csv"
            with path.open("w", newline="") as fp:
                writer = csv.writer(fp)
                writer.writerow("time_ns direction node interface event queue_class traffic packet_id outer_dscp wire_bytes wait_ns".split())
                for t, action, packet, wait in [(1, "enqueue", "a", 0), (5, "dequeue", "a", 4),
                                                (6, "enqueue", "b", 0), (8, "drop", "c", 0)]:
                    writer.writerow([t, "uplink", "r1", "ppp0", action, "high", "high_media", packet, 34, 50, wait])
            result, = queue_statistics(path, "t05", "vobree_uplink", 3, 8)
            self.assertEqual(result["offered_wire_bytes"], 50)
            self.assertEqual(result["start_occupancy_wire_bytes"], 50)
            self.assertEqual(result["end_occupancy_wire_bytes"], 50)
            self.assertEqual(result["mean_wait_ms"], {"value": 4e-6, "sample_count": 1})


class ArchiveTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        (ROOT / "build").mkdir(exist_ok=True)

    def test_receiver_wait_is_receiver_only_and_survives_replay(self):
        from runner.run import adjusted_scenario, cover_receiver_follow_up
        cloud = read_json(ROOT/"contracts/examples/scenario-vobree.json")
        media = read_json(ROOT/cloud["media_manifest"]["path"])
        cloud["window"]["end_ns"] = 40_000_000
        held = adjusted_scenario(cloud, None, "hold_to_deadline", 20)
        self.assertEqual(held["receiver_wait"], {"mode": "hold_to_deadline", "extra_ns": 20_000_000})
        self.assertEqual(held["network"], cloud["network"])
        held["window"]["follow_up_ns"] = 0
        cover_receiver_follow_up(held, media)
        end = held["window"]["end_ns"] + held["window"]["follow_up_ns"]
        self.assertEqual(end, max(f["hard_deadline_ns"] for f in media["frames"]) + 22_000_000)
        self.assertEqual(adjusted_scenario(held, None), held)
        self.assertEqual(adjusted_scenario(held, None, "adaptive", 0)["receiver_wait"]["extra_ns"], 0)
        video = read_json(ROOT/"configs/webrtc/scenario.json")
        eager = adjusted_scenario(cloud, None, wait_cost_per_ms=0.0005)
        self.assertEqual(eager["receiver_wait"]["cost_per_ms"], 0.0005)
        self.assertEqual(adjusted_scenario(eager, None)["receiver_wait"], eager["receiver_wait"])
        self.assertNotIn("cost_per_ms", adjusted_scenario(eager,None,"hold_to_deadline",20)["receiver_wait"])
        with self.assertRaises(ValueError):
            adjusted_scenario(held,None,wait_cost_per_ms=0.0005)
        for scenario, mode, grace in [(video,"adaptive",0), (cloud,"adaptive",20), (cloud,"hold_to_deadline",51)]:
            with self.assertRaises(ValueError):
                adjusted_scenario(scenario,None,mode,grace)

    def test_t02_probe_mode_compiles_and_replays_without_changing_the_hard_limit(self):
        from models.apps.vobree.run_vobree import compile_input
        from runner.run import adjusted_scenario

        cloud = read_json(ROOT / "contracts/examples/trace/scenario-vobree.json")
        media = read_json(ROOT / cloud["media_manifest"]["path"])
        cloud["endpoint_config"] = file_ref(ROOT / "configs/vobree/endpoint.json", ROOT)
        legacy = adjusted_scenario(cloud, None, "adaptive_low", wait_cost_per_ms=0.00075)
        legacy["receiver_wait"]["min_collection_ns"] = 120_000_000
        probe = adjusted_scenario(legacy, None, "adaptive_probe")
        self.assertEqual(probe["receiver_wait"],
                         {"mode": "adaptive_probe", "extra_ns": 0, "cost_per_ms": 0.00075})
        self.assertEqual({k: v for k, v in probe.items() if k != "receiver_wait"}, cloud)
        self.assertEqual(adjusted_scenario(probe, None), probe)
        self.assertEqual(adjusted_scenario(legacy, None), legacy)
        with self.assertRaises(ValueError):
            adjusted_scenario(probe, None, receive_grace_ms=1)
        invalid_probe = {**probe, "receiver_wait": {**probe["receiver_wait"], "min_collection_ns": 0}}
        with self.assertRaises(ValueError):
            adjusted_scenario(invalid_probe, None)

        with tempfile.TemporaryDirectory(dir=ROOT / "build") as folder:
            out = Path(folder)
            # The schema-only fixture counts two symbols. Native VoBREE uses 1,200-byte symbols.
            media["frames"][0]["units"][0]["length_bytes"] = 2400
            manifest = out / "media.json"
            seal(manifest, media, "point-cloud")
            for scenario in (legacy, probe, invalid_probe):
                scenario["media_manifest"] = file_ref(manifest, ROOT)
            compile_input(legacy, out)
            old_packet_plan = (out/"vo-input.tsv").read_bytes()
            compile_input(probe, out)
            self.assertEqual((out/"vo-input.tsv").read_bytes(), old_packet_plan)
            ini = (out/"vo.ini").read_text(encoding="utf8")
            self.assertIn('*.receiver.app[0].waitMode = "adaptive_probe"\n', ini)
            self.assertIn('*.receiver.app[0].waitCostPerMs = 0.00075\n', ini)
            with self.assertRaisesRegex(ValueError, "receiver_wait"):
                compile_input(invalid_probe, out)

    def test_relative_hash_reference_rejects_escape_and_changed_bytes(self):
        with tempfile.TemporaryDirectory(dir=ROOT/"build") as folder:
            base = Path(folder)
            file = base/"a.txt"
            file.write_bytes(b"first")
            ref = file_ref(file, base)
            self.assertEqual(checked_path(ref, base), file)
            file.write_bytes(b"changed")
            with self.assertRaises(ValueError):
                checked_path(ref, base)
            with self.assertRaises(ValueError):
                checked_path(dict(ref, path="../outside.txt"), base)

    def test_terminal_failure_is_validated_before_publication(self):
        with tempfile.TemporaryDirectory(dir=ROOT/"build") as folder:
            dest = Path(folder)/"result.json"
            record = read_json(ROOT/"contracts/examples/run-result.json")
            seal(dest, record, "run-result")
            self.assertEqual(read_json(dest), record)
            record["status"] = "completed"
            with self.assertRaises(ValueError):
                seal(dest, record, "run-result")
            self.assertEqual(read_json(dest)["status"], "failed")


if __name__ == "__main__":
    unittest.main(verbosity=2)
