"""R02/T02/T08: phase history and incremental recovered bytes on 12 genuine consecutive frames."""
import csv
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCENARIO = ROOT / "configs/vobree/continuous/scenario-mid280.json"
sys.path.insert(0, str(ROOT))


def data(ref):
    raw = (ROOT / ref["path"]).read_bytes()
    assert hashlib.sha256(raw).hexdigest() == ref["sha256"]
    return json.loads(raw)


class ContinuousWait(unittest.TestCase):
    def test_source_and_region_coverage(self):
        s = json.loads(SCENARIO.read_bytes())
        media = data(s["media_manifest"])
        catalog = json.loads((ROOT / "media/preview-catalog.json").read_bytes())
        points = data(catalog[s["media_manifest"]["sha256"]]["preview_points"])["frames"]
        regions = data(media["region_map"])["frames"]
        frames = media["frames"]
        ids = list(range(1051, 1063))
        for records in [points, regions, frames]:
            self.assertEqual([f["source_frame_id"] for f in records], ids)
        self.assertEqual([frames[-1][key] for key in ("generated_ns", "release_ns", "hard_deadline_ns")],
                         [735496000, 761923400, 914235352])
        self.assertEqual(s["window"]["end_ns"], 802163000)
        for f, p, r in zip(frames, points, regions):
            units = {u["unit_id"] for u in f["units"]}
            self.assertEqual({entry[6] for entry in p["points"]}, units)
            self.assertEqual({u["unit_id"] for u in r["units"]}, units)
            self.assertGreater(len(p["points"]), 8900)
        from models.apps.vobree.run_vobree import quota_bands
        serialized = b"".join(bytes(band) for f in frames for band in quota_bands(f["units"]))
        # Original quota_table.bin, from byte zero through 7 bands of the first 2,356 groups.
        self.assertEqual(len(serialized), 16492)
        self.assertEqual(hashlib.sha256(serialized).hexdigest(),
                         "cce347f5ba796b62b5bd266246a49c55b6513d1d38da1010a08a87a216917bd8")

    def test_history_and_recovery_on_real_inet_path(self):
        out = ROOT / "build/vobree-continuous"
        out.mkdir(exist_ok=True, parents=True)
        with (out / "worker.log").open("w") as log:
            subprocess.run([sys.executable, "models/apps/vobree/run_vobree.py", "--out", str(out),
                            "--scenario", str(SCENARIO), "--run-id", "continuous-wait"],
                           cwd=ROOT, stdout=log, stderr=log, check=True)
        with (out / "vo-wait.csv").open() as f:
            waits = list(csv.DictReader(f))
        with (out / "events.ndjson").open() as f:
            all_events = [json.loads(line) for line in f]
        first = [w for w in waits if w["event"] == "first_arrival"]
        closes = [w for w in waits if w["event"] == "close"]
        self.assertEqual(len(first), 12)
        self.assertEqual(len(closes), 12)
        self.assertIn("history", {w["decision"] for w in first})
        self.assertIn("cold_start", {w["decision"] for w in first})
        for w in first:
            self.assertEqual(w["decision"] == "history", int(w["history_frames"]) >= 6)
            self.assertLessEqual(int(w["soft_deadline_ns"]), int(w["hard_deadline_ns"]))
        positive = []
        for close in closes:
            fid = int(close["tx_frame_id"])
            checks = [w for w in waits if int(w["tx_frame_id"]) == fid and w["event"] == "soft_check"]
            extended = [w for w in checks if w["decision"] == "extend"]
            self.assertEqual(int(close["checks"]), len(checks))
            self.assertEqual(int(close["extensions"]), len(extended))
            self.assertLessEqual(int(close["time_ns"]), int(close["hard_deadline_ns"]))
            self.assertTrue(all(int(w["time_ns"]) < int(w["next_check_ns"]) <= int(w["hard_deadline_ns"])
                                for w in extended))
            events = [e for e in all_events if e.get("tx_frame_id") == fid]
            unit_events = [e for e in events if e["event_type"] == "unit_recovered"]
            self.assertEqual(int(close["recovered_source_bytes"]), sum(e["details"]["source_bytes"] for e in unit_events))
            self.assertEqual(int(close["recovered_units"]), len(unit_events))
            newly_ready = [e for e in unit_events if extended and e["sim_time_ns"] > int(extended[0]["time_ns"])]
            self.assertEqual(int(close["extra_source_bytes"]), sum(e["details"]["source_bytes"] for e in newly_ready))
            self.assertEqual(int(close["extra_units"]), len(newly_ready))
            if (newly_ready and int(close["history_frames"]) >= 6 and
                    all(int(w["history_horizons"]) > 0 and int(w["fallback_horizons"]) == 0 for w in extended)):
                positive.append(fid)
        self.assertTrue(positive, "The mid280 prefix must exercise an actual history-based extension with later recovery")


if __name__ == "__main__":
    unittest.main()
