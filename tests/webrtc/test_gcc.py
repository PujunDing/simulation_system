"""Verify that real receiver-side GCC only changes shared media/RTX pacing after reverse delivery."""
import csv
import json
import hashlib
from pathlib import Path
import subprocess
import sys
import unittest
ROOT=Path(__file__).resolve().parents[2]


class GccLoop(unittest.TestCase):
    def test_report_delivery_and_shared_pacer(self):
        cfg=ROOT/"configs/webrtc/scenario-gcc.json"
        self.assertTrue(cfg.exists(),"The native GCC scenario must be available.")
        out=ROOT/"build/webrtc-gcc-check"
        out.mkdir(parents=True,exist_ok=True)
        with (out/"worker.log").open("w",encoding="utf8") as log:
            subprocess.run([sys.executable,str(ROOT/"models/apps/webrtc/run_webrtc.py"),"--scenario",str(cfg),
                            "--out",str(out),"--run-id","gcc-loop"],stdout=log,stderr=subprocess.STDOUT,check=True)
        with (out/"rtc-gcc-receiver.csv").open() as f:
            reports={int(r["id"]):r for r in csv.DictReader(f)}
        with (out/"rtc-gcc-sender.csv").open() as f:
            series=list(csv.DictReader(f))
        events=[json.loads(s) for s in (out/"events.ndjson").read_text().splitlines()]
        receipts={e["details"]["packet_id"]:e["sim_time_ns"] for e in events if e["event_type"]=="packet_received" and e["details"]["role"]=="feedback"}
        applied=None
        changed=set()
        previous=None
        for r in series:
            t=int(r["time_ns"]);rate=int(r["rate_bps"]);i=int(r["id"])
            if r["event"]=="applied":
                self.assertEqual(receipts[i],t)
                self.assertLess(int(reports[i]["time_ns"]),t)
                self.assertEqual(int(reports[i]["rate_bps"]),rate)
                applied=rate
            else:
                self.assertEqual(rate,applied if applied is not None else 20000000)
                if applied is not None and applied!=20000000:changed.add(r["event"])
                if previous is not None:
                    # A previously begun paced interval survives a feedback arrival.
                    self.assertGreaterEqual(t,previous)
                previous=t+int(r["spacing_ns"])
        self.assertEqual(changed,{"source","retransmission"})

        # Drop exactly the first bandwidth report (NACKs and pose remain on the return link).
        first_id=next(iter(reports))
        sc=json.loads(cfg.read_text(encoding="utf8"))
        trace=out/"drop-first-report.csv"
        previous=ROOT/sc["network"]["impairments"]["trace"]["path"]
        trace.write_text(previous.read_text(encoding="ascii")+f"uplink,feedback-{first_id},drop\n",encoding="ascii")
        sc["network"]["impairments"]["trace"]=dict(path=trace.as_posix(),sha256=hashlib.sha256(trace.read_bytes()).hexdigest())
        missing_cfg=out/"drop-report.json"
        missing_cfg.write_text(json.dumps(sc),encoding="utf8")
        missing_out=out/"missing-report"
        with (out/"drop-report-worker.log").open("w",encoding="utf8") as log:
            subprocess.run([sys.executable,str(ROOT/"models/apps/webrtc/run_webrtc.py"),"--scenario",str(missing_cfg),
                            "--out",str(missing_out),"--run-id","gcc-no-first-report"],stdout=log,stderr=subprocess.STDOUT,check=True)
        with (missing_out/"rtc-gcc-sender.csv").open() as f: missing_series=list(csv.DictReader(f))
        late_reports=[r for r in missing_series if r["event"]=="applied"]
        self.assertTrue(late_reports)
        self.assertNotIn(str(first_id),[r["id"] for r in late_reports])
        first_apply=int(late_reports[0]["time_ns"])
        affected=[r for r in missing_series if int(reports[first_id]["time_ns"])<int(r["time_ns"])<first_apply]
        self.assertTrue(affected)
        self.assertEqual({r["rate_bps"] for r in affected},{"20000000"})


if __name__=="__main__":unittest.main(verbosity=2)
