"""Portable frozen experiment inputs, including a real restart after relocating the bundle."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from runner.store import file_ref, read_json, write_json


class FrozenInputs(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=ROOT/"build")
        self.addCleanup(self.temp.cleanup)
        self.base = Path(self.temp.name)
        self.src, self.run = self.base/"source", self.base/"archive"
        self.src.mkdir()
        self.run.mkdir()

    def stage(self, data, name):
        path = self.src/name
        path.write_bytes(data)
        return {"path": str(path), "sha256": hashlib.sha256(data).hexdigest()}

    def major(self, scenario, media, endpoint, extension):
        scenario["media_manifest"] = self.stage(json.dumps(media).encode(), "media.json")
        scenario["endpoint_config"] = self.stage(endpoint, "endpoint"+extension)
        artifacts = {}
        for k, dest in (("media_manifest","media.json"), ("endpoint_config","endpoint"+extension)):
            shutil.copyfile(scenario[k]["path"], self.run/dest)
            artifacts[k] = file_ref(self.run/dest, self.run)
        return artifacts

    def test_relocated_webrtc_simulation(self):
        from runner.freeze import freeze_worker_inputs, verify_worker_inputs
        source = read_json(ROOT/"configs/webrtc/scenario.json")
        media = read_json(ROOT/source["media_manifest"]["path"])
        endpoint = (ROOT/source["endpoint_config"]["path"]).read_bytes()
        refs = self.major(source, media, endpoint, ".ini")
        trace = self.stage(b"direction,packet_id,action\ndownlink,high_media-1,drop\n", "timing.csv")
        source["network"]["impairments"]["trace"] = trace
        shutil.copyfile(trace["path"], self.run/"impairments.csv")
        dest = freeze_worker_inputs(source, self.run, media, refs)
        self.assertTrue(dest.is_file())
        moved = self.run.rename(self.base/"relocated")
        self.src.rename(self.base/"hidden")
        verify_worker_inputs(moved/dest.name)
        proc = subprocess.run([sys.executable, ROOT/"models/apps/webrtc/run_webrtc.py",
                        "--scenario", moved/dest.name, "--out", moved/"repeat",
                        "--run-id", "detached-test"], capture_output=True)
        self.assertEqual(proc.returncode,0,proc.stderr.decode(errors="replace"))
        self.assertTrue((moved/"repeat/events.ndjson").is_file())

    def test_fec_packs_and_regions_remain_verifiable(self):
        from runner.freeze import freeze_worker_inputs, verify_worker_inputs
        scenario = read_json(ROOT/"configs/vobree/scenario.json")
        media = read_json(ROOT/"contracts/examples/point-cloud.json")
        media["frames"][0]["pack"] = self.stage(bytes(range(64)), "payload.pack")
        media["region_map"] = self.stage(b'{"regions":[]}', "regions.json")
        fec = self.stage(b"sample,data\n1,2\n","fec.csv")
        refs = self.major(scenario, media, json.dumps({"fec_lookup":fec}).encode(), ".json")
        shutil.copyfile(media["region_map"]["path"], self.run/"regions.json")
        refs["region_map"] = file_ref(self.run/"regions.json", self.run)
        dest = freeze_worker_inputs(scenario, self.run, media, refs)
        self.src.rename(self.base/"hidden")
        verify_worker_inputs(dest)
        frozen = read_json(dest)
        manifest = read_json(self.run/frozen["media_manifest"]["path"])
        pack = self.run/manifest["frames"][0]["pack"]["path"]
        self.assertEqual(pack.read_bytes(), bytes(range(64)))
        pack.write_bytes(b"changed")
        with self.assertRaises(ValueError):
            verify_worker_inputs(dest)

    def test_relocated_vobree_simulation(self):
        from runner.freeze import freeze_worker_inputs
        scenario = read_json(ROOT/"configs/vobree/scenario.json")
        media = read_json(ROOT/scenario["media_manifest"]["path"])
        endpoint = (ROOT/scenario["endpoint_config"]["path"]).read_bytes()
        refs = self.major(scenario,media,endpoint,".json")
        dest = freeze_worker_inputs(scenario,self.run,media,refs)
        moved = self.run.rename(self.base/"relocated")
        self.src.rename(self.base/"hidden")
        proc = subprocess.run([sys.executable, ROOT/"models/apps/vobree/run_vobree.py",
                        "--scenario", moved/dest.name, "--out", moved/"repeat",
                        "--run-id", "detached-cloud"], capture_output=True)
        self.assertEqual(proc.returncode,0,proc.stderr.decode(errors="replace"))
        self.assertTrue((moved/"repeat/vo-budget.csv").is_file())


if __name__ == "__main__":
    unittest.main()
