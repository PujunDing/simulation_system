"""Exercise scenario-to-INI, independent arrival loss and real background direction."""
import csv
import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))


def test_scenario_direction_and_damage(tmp_path):
    from models.network.scenario import network_ini
    scenario = json.loads((ROOT/"contracts/examples/scenario-webrtc.json").read_text())
    scenario["window"] = {"start_ns": 0, "end_ns": 30_000_000, "follow_up_ns": 40_000_000}
    def trace(name, data):
        path = (tmp_path/name).resolve()
        path.write_bytes(data.encode())
        return {"mode":"trace", "trace":{"path":str(path), "sha256":hashlib.sha256(path.read_bytes()).hexdigest()}}
    scenario["network"]["background"] = trace("bg.csv", "time_ns,packet_bytes\n1000000,200\n2000000,300\n2000000,400\n")
    scenario["network"]["impairments"] = trace("loss.csv", "direction,packet_id,action\ndownlink,background-1,drop\n")
    ini = tmp_path/"test.ini"
    ini.write_text("include "+(ROOT/"configs/network/base.ini").as_posix()+"\n[General]\n"+"\n".join(network_ini(scenario))+"\n")
    subprocess.run([sys.executable, ROOT/"models/network/run.py", "--ini", ini, "--out", tmp_path], check=True)
    sca = (tmp_path/"native.sca").read_text()
    by_name = {tuple(line.split()[1:3]): line.split()[3] for line in sca.splitlines() if line.startswith("scalar ")}
    assert by_name["CoreNetwork.bgLeft.app[0]", "packetReceived:count"] == "2"
    assert by_name["CoreNetwork.bgRight.app[0]", "packetSent:count"] == "3"
    with (tmp_path/"core-queue.csv").open() as stream:
        rows = list(csv.DictReader(stream))
    assert {r["direction"] for r in rows} == {"downlink"}
    assert [int(r["wire_bytes"]) for r in rows if r["event"] == "dequeue"] == [235, 335, 435]
    with (tmp_path/"ppp-frames.csv").open() as stream:
        physical = list(csv.DictReader(stream))
    src_tx = [r for r in physical if r["event"] == "tx" and r["node"] == "bgRight"]
    assert [int(r["time_ns"]) for r in src_tx] == [1_000_000, 2_000_000, 2_026_800]
    errors = [r for r in physical if r["event"] == "rx_error"]
    assert [(r["node"], r["packet_id"], r["wire_bytes"]) for r in errors] == [("r1","background-1","335")]
