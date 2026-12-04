"""Real process and network checks for paired processing delays and damaged inputs."""
import json
import subprocess
import sys
import tempfile
import unittest
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from analysis.audit_run import audit
from runner.store import read_json, write_json


def start(scenario, rid):
    return subprocess.run([sys.executable,"-B",str(ROOT/"runner/run.py"),"start",
                           "--scenario",str(scenario),"--run-id",rid],cwd=ROOT,
                          stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True,encoding="utf-8")


class SessionTests(unittest.TestCase):
    def test_fixed_network_with_two_decoding_costs(self):
        (ROOT/"build").mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=ROOT/"build") as temp:
            outcomes, arrivals = {}, {}
            for ns in (1_000_000,100_000_000):
                scenario=read_json(ROOT/"configs/webrtc/scenario.json")
                scenario["codec_timing"]["decode"]={"mode":"fixed","duration_ns":ns,"basis":"estimated",
                                                   "source_note":"Controlled decoder-service sensitivity test"}
                file=Path(temp)/f"{ns}.json"
                write_json(file,scenario)
                run_id="codec-"+uuid.uuid4().hex[:10]
                proc=start(file,run_id)
                self.assertEqual(proc.returncode,0,proc.stdout+proc.stderr)
                folder=ROOT/"runs"/run_id
                evidence=audit(folder/"result.json")
                self.assertGreater(evidence["ip_bytes"],0)
                outcomes[ns]=read_json(folder/"summary.json")["stereo_video"]["on_time_new_display_pct"]["value"]
                with (folder/"events.ndjson").open(encoding="utf-8") as stream:
                    events=(json.loads(line) for line in stream)
                    arrivals[ns]=[(e["details"]["packet_id"],e["sim_time_ns"]) for e in events
                                  if e["event_type"]=="packet_received" and e["direction"]=="downlink"]
            self.assertEqual(arrivals[1_000_000],arrivals[100_000_000])
            self.assertGreater(outcomes[1_000_000],outcomes[100_000_000])

    def test_changed_digest_fails_and_retry_cannot_replace_archive(self):
        (ROOT/"build").mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=ROOT/"build") as temp:
            scenario=read_json(ROOT/"configs/webrtc/scenario.json")
            scenario["media_manifest"]["sha256"]="0"*64
            path=Path(temp)/"invalid.json"
            write_json(path,scenario)
            identifier="bad-input-"+uuid.uuid4().hex[:10]
            run=ROOT/"runs"/identifier
            self.assertNotEqual(start(path,identifier).returncode,0)
            failed=read_json(run/"result.json")
            self.assertEqual(failed["status"],"failed")
            self.assertIsNone(failed["exit_code"])
            self.assertFalse((run/"summary.json").exists())
            self.assertNotEqual(start(ROOT/"configs/webrtc/scenario.json",identifier).returncode,0)
            self.assertEqual(failed,read_json(run/"result.json"))


if __name__=="__main__":
    unittest.main(verbosity=2)
