"""The archived seed-62101 native sender used libstdc++ random distributions.

These two oracles were read from the high-load mid280/62101 arrivals.bin and
channel.csv. The first 192 distinct source-group IDs, ordered by transmit sequence
from arrival_packet_trace.bin, include every group of frame 0.
"""
import csv
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import unittest

ROOT=Path(__file__).resolve().parents[2]


class NativeSeed(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.out=ROOT/"build/vobree-native-seed-test"
        cls.out.mkdir(parents=True,exist_ok=True)
        # Pin the historical source seed and observation interval even when the interactive default changes.
        sc=json.loads((ROOT/"configs/vobree/scenario.json").read_text(encoding="utf8"))
        sc["seeds"]["media"]=62101
        sc["window"]=dict(start_ns=0,end_ns=270000000,follow_up_ns=200000000)
        sc["network"]["background"]={"mode":"none"}
        scenario=cls.out/"historical-seed.json"
        scenario.write_text(json.dumps(sc),encoding="utf8")
        with (cls.out/"worker.log").open("w",encoding="utf8") as log:
            subprocess.run([sys.executable,str(ROOT/"models/apps/vobree/run_vobree.py"),
                            "--scenario",str(scenario),
                            "--out",str(cls.out),"--run-id","native-seed"],cwd=ROOT,stdout=log,stderr=log,check=True)

    def test_native_frame_zero_transmission_permutation(self):
        with (self.out/"events.ndjson").open() as f:
            rows=(json.loads(line) for line in f)
            groups=list(dict.fromkeys(e["details"]["unit_id"] for e in rows if e["event_type"]=="packet_sent"
                                      and e["details"]["role"]=="source" and e["tx_frame_id"]==0))
        self.assertEqual(len(groups),192)
        self.assertEqual(groups[:3],[88,10,77])
        self.assertEqual(hashlib.sha256(bytes(groups)).hexdigest(),"e66a7674832ed049ec3f3ac73be3191cbc7ad215cd69e0e69aaa3e1409cb6337")

    def test_feedback_sampling_clock_from_original_calibration(self):
        with (self.out/"vo-receiver-control.csv").open() as f:
            observed=[int(r["time_ns"]) for r in csv.DictReader(f)]
        expected=[75000000,172130426,271464468,378756222,463756222]
        self.assertEqual(len(observed),len(expected))
        for actual,target in zip(observed,expected):
            self.assertLessEqual(abs(actual-target),1)

if __name__=="__main__": unittest.main(verbosity=2)
