"""End-to-end T01/T04, using the actual Windows Cmdenv and INET libraries."""
import csv
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]


def simulate(out, config):
    script = ROOT / "models/network/run.py"
    assert script.is_file(), "missing native network launcher"
    subprocess.run([sys.executable, script, "--ini", ROOT / "configs/network/calibration.ini",
                    "--config", config, "--out", out], check=True)
    with (out / "core-queue.csv").open() as stream:
        return list(csv.DictReader(stream))


def test_t01(tmp_path):
    rows = simulate(tmp_path, "T01")
    sca = (tmp_path / "native.sca").read_text()
    assert re.search(r'scalar CoreNetwork.sender.app\[0\] packetSent:count\s+18\b', sca)
    assert re.search(r'scalar CoreNetwork.receiver.app\[0\] packetReceived:count\s+18\b', sca)
    assert 'CoreNetwork.sender.app[0] packetSent:sum(packetBytes) 18000' in sca
    assert 'CoreNetwork.receiver.app[0] packetReceived:sum(packetBytes) 18000' in sca
    vec = (tmp_path / "native.vec").read_text()
    vector = re.search(r'vector (\d+) CoreNetwork.receiver.app\[0\] endToEndDelay:vector ', vec)[1]
    samples = [float(line.split()[-1]) for line in vec.splitlines() if line.startswith(vector + "\t")]
    expected = .010 + 1035 * 8 * (1/100e6 + 1/10e6 + 1/100e6)
    assert len(samples) == 18 and all(abs(delay - expected) <= 1e-9 for delay in samples)
    for stat in ("mean", "min", "max"):
        value = re.search(r"scalar CoreNetwork.receiver.app\[0\] endToEndDelay:" + stat + r"\s+(\S+)", sca)
        assert value and abs(float(value[1]) - expected) <= 1e-9
    assert len(rows) == 36 and {r['wire_bytes'] for r in rows} == {'1035'}


def test_t04(tmp_path):
    runs = {k: simulate(tmp_path/k, k) for k in ("A", "B", "C", "Washed", "Ordinary")}
    def served(rows):
        return [(r["time_ns"], r["packet_id"]) for r in rows if r["event"] == "dequeue"]
    assert served(runs["A"]) == served(runs["B"])
    assert served(runs["C"]) != served(runs["B"])
    assert {r["outer_dscp"] for r in runs["B"]} == {"0", "34"}
    assert {r["queue_class"] for r in runs["Washed"]} == {"ordinary"}
    assert {r["outer_dscp"] for r in runs["Washed"]} == {"0"}
    available = {"high": 0, "ordinary": 0}
    saturated = []
    for row in runs["C"]:
        kind = row["queue_class"]
        if row["event"] == "enqueue":
            available[kind] += 1
        elif row["event"] == "dequeue":
            if all(available.values()):
                saturated.append(kind)
            available[kind] -= 1
    assert len(saturated) > 16
    assert all(saturated[i:i+4].count("high") == 3 for i in range(len(saturated)-3))
    assert available == {"high": 0, "ordinary": 0}
    assert any(r["event"] == "drop" for r in runs["C"])
    for mode, rows in runs.items():
        sca = (tmp_path / mode / "native.sca").read_text()
        name = "CoreNetwork.r1.ppp[1].queue"
        assert f"{name} queueLength:last 0\n" in sca, "INET queueLength disagrees with the drained queue"
        assert f"{name} incomingPackets:count {sum(r['event'] != 'dequeue' for r in rows)}\n" in sca
        assert f"{name} outgoingPackets:count {sum(r['event'] == 'dequeue' for r in rows)}\n" in sca
    single = [int(t) for t, _ in served(runs["Ordinary"])]
    assert len(single) > 8 and all(b-a == 828000 for a,b in zip(single, single[1:]))
