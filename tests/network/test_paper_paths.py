"""Check the eight imported paper profiles and native INET transmission across a 50 ms rate boundary."""
import csv
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from models.network.scenario import network_ini


def draw(value):
    mask = (1<<64)-1
    value &= mask
    value = ((value^(value>>30))*0xbf58476d1ce4e5b9) & mask
    value = ((value^(value>>27))*0x94d049bb133111eb) & mask
    return ((value^(value>>31))>>11) / (1<<53)


def audit_original_trace(case, path, media_direction, *, offset_ms=0, expected_count=2000):
    """Compare every downstream physical receive/error to an independent last-bit replay."""
    sc = json.loads((ROOT/f"configs/vobree/environments/scenario-{case}.json").read_bytes())
    slots=list(csv.DictReader((ROOT/sc["network"]["impairments"]["trace"]["path"]).open()))
    with (path/"ppp-frames.csv").open() as stream:
        records=list(csv.DictReader(stream))
    near, far = ("r1", "ppp1"), ("r2", "ppp0")
    if media_direction == "downlink":
        near, far = far, near
    with (path/"core-queue.csv").open() as stream:
        enqueue = [r for r in csv.DictReader(stream) if r["event"]=="enqueue"]
    for r in enqueue:
        media = r["direction"]==media_direction
        assert (r["node"],r["interface"]) == (near if media else far)
        # The WebRTC scenario uses marked WRR on its media exit; the probes carry DSCP 0.
        expected_class = "ordinary" if media and media_direction=="downlink" else "fifo"
        assert r["queue_class"]==expected_class
    received={r["packet_id"]:r for r in records if (r["node"],r["interface"])==far
              and r["event"] in ("rx_error","rx")}
    seed=sc["seeds"]["network"]
    tx=[r for r in records if (r["node"],r["interface"])==near and r["event"]=="tx"]
    bad=None
    delays=losses=0
    for ordinal,r in enumerate(tx,1):
        start=int(r["time_ns"])
        service_start=start+offset_ms*1_000_000
        slot=slots[service_start//50_000_000]
        size=int(r["wire_bytes"])
        duration=size*8000/float(slot["capacity_mbps"])
        # Probe release is 10 ms inside every slot; these frames never straddle a boundary.
        assert (service_start//50_000_000)==(int(service_start+duration)//50_000_000)
        uniform=lambda salt: draw(seed+0x9e3779b97f4a7c15*(ordinal+salt))
        prob=float(slot["loss_probability"])
        if int(slot["burst"]):
            if bad is None: bad=uniform(5104018)<prob
            lost=bad
            bad=uniform(5104017)>=.25 if bad else uniform(5104017)<prob*.25/(1-prob)
        else:
            bad=None
            lost=uniform(1100301)<prob
        reorder=lambda salt: draw((seed^salt)+0x9e3779b97f4a7c15*ordinal)
        extra=0
        if not lost and reorder(0x62cfe742ad93741b)<float(slot["reorder_probability"]):
            extra=int(slot["reorder_max_ns"])*reorder(0xbafa951c36e54109)
            delays+=1
        rx=received[r["packet_id"]]
        assert (rx["event"]=="rx_error")==lost
        expected=start+duration+int(slot["forward_base_ns"])+extra
        assert abs(int(rx["time_ns"])-expected)<=2
        losses+=lost
    assert len(tx)==expected_count
    if expected_count >= 2000:
        assert delays>0 and losses>0
    back={r["packet_id"]:r for r in records if (r["node"],r["interface"])==near and r["event"]=="rx"}
    last=-1
    for r in records:
        if (r["node"],r["interface"])==far and r["event"]=="tx":
            t=int(r["time_ns"])
            slot=slots[(t+offset_ms*1_000_000)//50_000_000]
            last=max(last+1,t+int(r["wire_bytes"])*8000/40+int(slot["reverse_base_ns"]))
            assert abs(int(back[r["packet_id"]]["time_ns"])-last)<=2
    assert len(back)==expected_count


@pytest.mark.parametrize("offset_ms", [49_800, 99_450])
def test_cold_start_across_paper_transition(tmp_path, offset_ms):
    from runner.environments import apply_paper_environment
    base = json.loads((ROOT/"configs/webrtc/scenario-gcc.json").read_bytes())
    sc = apply_paper_environment(base, "step400", offset_ms)
    sc["window"] = {"start_ns": 0, "end_ns": 260_000_000, "follow_up_ns": 80_000_000}
    ini = tmp_path/"offset-probes.ini"
    lines = [f"include {(ROOT/'configs/network/base.ini').as_posix()}", "[General]", *network_ini(sc)]
    for node, peer in (("receiver","sender"),("sender","receiver")):
        app = f"*.{node}.app[0]"
        lines += [f"*.{node}.numApps = 2", f'{app}.typename = "UdpBasicApp"',
                  f'*.{node}.app[1].typename = "UdpSink"', f"*.{node}.app[1].localPort = 9000",
                  f'{app}.destAddresses = "{peer}"', f'{app}.packetName = "{node}"',
                  f"{app}.destPort = 9000", f"{app}.localPort = 9001", f"{app}.messageLength = 1000B",
                  f"{app}.startTime = 10ms", f"{app}.stopTime = 260ms", f"{app}.sendInterval = 1ms"]
    ini.write_text("\n".join(lines)+"\n")
    subprocess.run([sys.executable, ROOT/"models/network/run.py", "--ini", ini, "--out", tmp_path],check=True)
    audit_original_trace("step400",tmp_path,"downlink",offset_ms=offset_ms,expected_count=250)


@pytest.mark.parametrize("media_direction", ["uplink", "downlink"])
def test_native_paper_damage_and_switches(tmp_path, media_direction):
    # 2,000 small probes cover both actual stage transitions without storing 100 s of media.
    for case in ("step400","burst320"):
        out=tmp_path/case
        out.mkdir()
        sc=json.loads((ROOT/f"configs/vobree/environments/scenario-{case}.json").read_bytes())
        if media_direction == "downlink":
            from runner.environments import apply_paper_environment
            sc=apply_paper_environment(json.loads((ROOT/"configs/webrtc/scenario-gcc.json").read_bytes()),case)
        sc["window"]={"start_ns":0,"end_ns":100_000_000_000,"follow_up_ns":150_000_000}
        lines=[f"include {(ROOT/'configs/network/base.ini').as_posix()}","[General]",*network_ini(sc)]
        for host,peer in (("sender","receiver"),("receiver","sender")):
            app=f"*.{host}.app[0]"
            lines += [f"*.{host}.numApps = 1",f'{app}.typename = "UdpBasicApp"',
                      f'{app}.destAddresses = "{peer}"',f'{app}.packetName = "{host}"',
                      f"{app}.destPort = 9000",f"{app}.localPort = 9000",f"{app}.messageLength = 1000B",
                      f"{app}.startTime = 10ms",f"{app}.sendInterval = 50ms",f"{app}.stopTime = 100s"]
        ini=out/"probes.ini"
        ini.write_text("\n".join(lines)+"\n")
        subprocess.run([sys.executable,ROOT/"models/network/run.py","--ini",ini,"--out",out],check=True)
        audit_original_trace(case,out,media_direction)


def test_paper_catalog():
    folder = ROOT/"configs/vobree/environments"
    assert (folder/"catalog.json").is_file(), "missing the eight archived service paths"
    catalog = json.loads((folder/"catalog.json").read_bytes())
    assert len(catalog["entries"]) == 8
    for e in catalog["entries"]:
        cfg = json.loads((folder/e["scenario"]).read_bytes())
        assert cfg["network"]["background"] == {"mode":"none"}
        ref = cfg["network"]["impairments"]["trace"]
        data = (ROOT/ref["path"]).read_bytes()
        assert hashlib.sha256(data).hexdigest() == e["trace_sha256"] == ref["sha256"]
        rows = list(csv.DictReader(data.decode().splitlines()))
        assert len(rows) == 3001 and int(rows[-1]["time_ns"]) == 150_000_000_000
        assert [int(r["time_ns"]) for r in rows] == [i*50_000_000 for i in range(3001)]
        assert any(r["capacity_mbps"] != rows[0]["capacity_mbps"] for r in rows)
        assert all(float(r["reorder_probability"]) == e["reorder_probability"] for r in rows)
        network_ini(cfg)
    step = next(e for e in catalog["entries"] if e["id"] == "step400")
    assert step["step_ms"] == [49900,99550]


def test_integrated_rate_and_propagation(tmp_path):
    # The PPP frame hits the core at 49.910 ms: first 900 bits at 10Mbps,
    # remaining 7380 bits at 20Mbps. Its final-bit slot selects 3ms forward propagation.
    trace = tmp_path/"path.csv"
    trace.write_text("time_ns,capacity_mbps,forward_base_ns,reverse_base_ns,loss_probability,burst,reorder_probability,reorder_max_ns\n"
                     "0,10,1000000,7000000,0,0,0,0\n50000000,20,3000000,8000000,0,0,0,0\n")
    s = json.loads((ROOT/"configs/vobree/scenario.json").read_bytes())
    s["network"]["impairments"] = {"mode":"trace","trace":{"path":str(trace),"sha256":hashlib.sha256(trace.read_bytes()).hexdigest()}}
    s["network"]["background"] = {"mode":"none"}
    for direction in ("uplink","downlink"):
        for part in ("ingress","core","egress"):
            s["network"][direction][part].update(capacity_mbps=1000,propagation_ns=0)
    ini=tmp_path/"case.ini"
    lines=[f"include {(ROOT/'configs/network/base.ini').as_posix()}", "[General]", *network_ini(s),
           "*.sender.numApps = 1", "*.receiver.numApps = 1", '*.sender.app[0].typename = "UdpBasicApp"',
           '*.sender.app[0].destAddresses = "receiver"', "*.sender.app[0].destPort = 9000",
           "*.sender.app[0].messageLength = 1000B", "*.sender.app[0].sendInterval = 1s",
           "*.sender.app[0].startTime = 49901720ns", "*.sender.app[0].stopTime = 50ms",
           '*.receiver.app[0].typename = "UdpSink"', "*.receiver.app[0].localPort = 9000"]
    ini.write_text("\n".join(lines)+"\n")
    subprocess.run([sys.executable,ROOT/"models/network/run.py","--ini",ini,"--out",tmp_path],check=True)
    rows=list(csv.DictReader((tmp_path/"ppp-frames.csv").open()))
    capture={(r["node"],r["event"]):int(r["time_ns"]) for r in rows}
    assert capture["r1","tx"] == 49_910_000
    assert abs(capture["r2","rx"] - (50_000_000+369_000+3_000_000)) <= 1
