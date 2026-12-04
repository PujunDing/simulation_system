"""R02/T02/T08. Check the original quota table and group receiver independently."""
import json
import subprocess
import sys
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
ENGINE = ROOT / "models/apps/vobree"
CONFIG = ROOT / "configs/vobree"

class Allocation(unittest.TestCase):
    def test_all_seven_bands_equal_original_seed_62101_bytes(self):
        self.assertTrue((ENGINE / "run_vobree.py").exists(), "VoBREE scenario compiler missing")
        from models.apps.vobree.run_vobree import quota_bands
        frames = json.loads((CONFIG / "media.json").read_text(encoding="utf8"))["frames"]
        actual = bytearray()
        for f in frames:
            bands = quota_bands(f["units"])
            k = [u["source_symbols"] for u in f["units"]]
            for percent, band in zip(range(0,31,5), bands):
                self.assertEqual(sum(band), sum(k)*percent//100)
                self.assertTrue(all(x+y<=255 for x,y in zip(k,band)))
                actual.extend(band)
        self.assertEqual(bytes(actual), (ROOT/"tests/vobree/quota-reference.bin").read_bytes())

    def test_public_sender_port_rejects_invalid_stale_or_unaggregated_reports(self):
        exe=ROOT/"build/vobree-sender-port-test.exe"
        subprocess.run(["g++","-std=c++17","-I",str(ROOT/"include"),"-I",str(ENGINE),
                        str(ROOT/"tests/vobree/sender_port.cpp"),"-o",str(exe)],check=True)
        subprocess.run([str(exe),str(CONFIG/"fec_lookup.csv")],check=True)

    def test_rs_receiver_with_repair_metadata_duplicates_and_deadline(self):
        self.assertTrue((ENGINE / "Receiver.h").exists(), "VoBREE receiver missing")
        exe = ROOT / "build/vobree-receiver-test.exe"
        subprocess.run(["g++", "-std=c++17", "-I", str(ENGINE), str(ROOT/"tests/vobree/receiver.cpp"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)

class InterfaceClock(unittest.TestCase):
    def test_paced_offer_can_wait_for_ppp_and_unsent_offer_is_excluded(self):
        import tempfile
        from models.apps.vobree.run_vobree import normalize_events
        with tempfile.TemporaryDirectory(dir=ROOT/"build") as tmp:
            folder=Path(tmp)
            details=dict(role="source",ip_bytes=1248,wire_bytes=1255,source_bytes=1200,dscp=0,
                         node="sender",interface="ppp0",unit_id=1,symbol_index=0)
            records=[]
            for packet,ts in [(1,10),(2,20)]:
                records.append(f"{ts}\t{ts}\t0\tuplink\tpacket_sent\t{json.dumps(dict(details,packet_id=packet))}\n")
            (folder/"vo-sender.tsv").write_text("".join(records))
            (folder/"vo-receiver.tsv").write_text("")
            (folder/"ppp-frames.csv").write_text("time_ns,event,node,interface,packet_id,wire_bytes\n"
                                                 "60,tx,sender,ppp0,ordinary_media-1,1255\n")
            normalize_events(folder,[{"source_frame_id":42}],"clock")
            actual=[json.loads(x) for x in (folder/"events.ndjson").read_text().splitlines()]
            self.assertEqual([(r["details"]["packet_id"],r["sim_time_ns"]) for r in actual],[(1,60)])


if __name__ == "__main__":
    unittest.main(verbosity=2)
