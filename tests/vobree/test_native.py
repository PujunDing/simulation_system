"""T02/T08 native tests with known losses on real INET PPP links."""
import csv
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import unittest

ROOT=Path(__file__).resolve().parents[2]
CFG=ROOT/"configs/vobree"
BUILD=ROOT/"build/vobree-fault-test"


def read(path):
    return json.loads(path.read_text(encoding="utf8"))


def ref(path):
    return dict(path=path.as_posix(),sha256=hashlib.sha256(path.read_bytes()).hexdigest())


def run(name,scenario):
    out=BUILD/name
    out.mkdir(exist_ok=True,parents=True)
    sc=out/"scenario.json"
    sc.write_text(json.dumps(scenario),encoding="utf8")
    with (out/"worker.log").open("w",encoding="utf8") as log:
        subprocess.run([sys.executable,str(ROOT/"models/apps/vobree/run_vobree.py"),"--scenario",str(sc),
                        "--out",str(out),"--run-id",name],cwd=ROOT,stdout=log,stderr=subprocess.STDOUT,check=True)
    return [json.loads(x) for x in (out/"events.ndjson").read_text(encoding="utf8").splitlines()]


class NativeReceiver(unittest.TestCase):
    def test_controlled_loss_selective_recovery_and_return_feedback(self):
        BUILD.mkdir(exist_ok=True,parents=True)
        sc=read(CFG/"scenario.json")
        media=read(CFG/"media.json")
        media.pop("region_map",None)
        media.update(provenance="synthetic_trace",asset_id="known-two-group-load",payload_mode="trace_only",frames=[])
        for i in range(2):
            generated=i*100000000
            media["frames"].append(dict(source_frame_id=i,generated_ns=generated,release_ns=generated+1000000,
                                        hard_deadline_ns=generated+180000000,
                                        units=[dict(unit_id=j,score=.75,length_bytes=14400,source_symbols=12) for j in (4,7)]))
        path=BUILD/"point-cloud.json"
        path.write_text(json.dumps(media),encoding="utf8")
        sc.update(media_manifest=ref(path),scenario_id="known-two-group")
        sc["network"]["background"]={"mode":"none"}
        sc["network"]["buffer_bytes"]=100000
        sc["window"]=dict(start_ns=0,end_ns=150000000,follow_up_ns=160000000)
        sc["codec_timing"]["encode"]=dict(mode="fixed",duration_ns=0,basis="estimated",source_note="Explicit release clock.")
        baseline=run("known-clean",sc)
        self.assertEqual([e["details"]["mode"] for e in baseline if e["event_type"]=="frame_delivered"],["complete","complete"])
        trace=BUILD/"impairment.csv"
        dropped=set()
        with trace.open("w",encoding="ascii",newline="") as target:
            writer=csv.writer(target,lineterminator="\n")
            writer.writerow(["direction","packet_id","action"])
            for e in baseline:
                d=e["details"]
                if e.get("tx_frame_id")!=0 or e["event_type"]!="packet_sent":continue
                if (d["role"]=="source" and d["symbol_index"]==0) or (d["role"]=="repair" and d["unit_id"]==7):
                    dropped.add(d["packet_id"])
                    writer.writerow(["uplink","high_media-"+str(d["packet_id"]),"drop"])
            writer.writerow(["downlink","feedback-1073741825","drop"])
        self.assertGreaterEqual(len(dropped),3)
        sc["network"]["impairments"]=dict(mode="trace",trace=ref(trace))
        impaired=run("known-loss",sc)
        arrivals={e["details"]["packet_id"]:e["sim_time_ns"] for e in impaired if e["event_type"]=="packet_received"}
        self.assertTrue(dropped.isdisjoint(arrivals))
        self.assertNotIn(1073741825,arrivals)
        recovered=[e["details"] for e in impaired if e["event_type"]=="unit_recovered" and e["tx_frame_id"]==0]
        self.assertEqual(recovered,[dict(unit_id=4,source_bytes=14400,method="fec")])
        delivered=[e["details"] for e in impaired if e["event_type"]=="frame_delivered" and e["tx_frame_id"]==0]
        self.assertEqual(delivered,[dict(mode="partial",source_bytes=14400,unit_ids=[4])])
        for name,report_id in [("known-clean","1"),("known-loss","0")]:
            with (BUILD/name/"vo-budget.csv").open() as source:
                second=[row for row in csv.DictReader(source) if row["frame"]=="1"]
            self.assertEqual({r["feedback_id"] for r in second},{report_id})
            self.assertEqual(sum(int(r["quota"]) for r in second),int(second[0]["total_budget"]))
        with (BUILD/"known-loss"/"vo-sender-control.csv").open() as source:
            for row in csv.DictReader(source):
                self.assertEqual(int(row["time_ns"]),arrivals[(1<<30)+int(row["report_id"])])
                self.assertGreater(int(row["time_ns"]),int(row["sample_ns"]))


if __name__=="__main__":
    unittest.main(verbosity=2)
