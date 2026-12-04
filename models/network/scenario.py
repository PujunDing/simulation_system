"""Translate the v1 network parameters into an INET configuration."""
import csv
import hashlib
import io
import json
import math
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
POLICIES = {"A_fifo":"A", "B_marked_fifo":"B", "C_marked_wrr":"C"}
PACKET_ID = re.compile(r"[A-Za-z0-9_.-]+")
PATH_HEADER = "time_ns,capacity_mbps,forward_base_ns,reverse_base_ns,loss_probability,burst,reorder_probability,reorder_max_ns".split(",")
PAPER_TRACE_END_NS = 150_000_000_000


def check_paper_window(scenario, trace_end_ns=PAPER_TRACE_END_NS):
    """Selected service windows and receiver follow-up must fit the archived timeline."""
    if "paper_environment" not in scenario:
        return
    offset_ms = scenario.get("path_offset_ms", 0)
    window = scenario["window"]
    if (type(offset_ms) is not int or offset_ms < 0 or
            offset_ms * 1_000_000 + window["end_ns"] + window["follow_up_ns"] > trace_end_ns):
        raise ValueError("轨迹起点、观测与接收随访超出论文服务表的时间范围")


def checked_trace(ref, headers, base):
    path = (Path(base) / ref["path"]).resolve()
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != ref["sha256"]:
        raise ValueError(f"Network trace SHA-256 mismatch: {path}")
    lines = csv.reader(io.StringIO(data.decode("utf-8")), strict=True)
    header = next(lines, [])
    if header not in headers:
        raise ValueError(f"Unsupported CSV header {header} in {path}")
    rows = list(lines)
    if any(len(row) != len(header) for row in rows):
        raise ValueError(f"Unexpected column count in {path}")
    return path, header, rows


def background_ini(bg, direction, window, base):
    if bg["mode"] == "none":
        return []
    source, sink = ("bgLeft","bgRight") if direction == "uplink" else ("bgRight","bgLeft")
    app = f"*.{source}.app[0]"
    lines = [f"*.{source}.numApps = 1", f"*.{sink}.numApps = 1",
             f'*.{sink}.app[0].typename = "UdpSink"', f"*.{sink}.app[0].localPort = 48000",
             f'{app}.destAddresses = "{sink}"', f"{app}.destPort = 48000",
             f'{app}.packetName = "background"', f"{app}.dscp = 0", f"{app}.dontFragment = true"]
    if bg["mode"] == "constant":
        size = bg["packet_bytes"]
        if not 1 <= size <= 1472:
            raise ValueError("Background UDP payload must be 1..1472 B for the PPP MTU")
        # Offered Mbps is measured in PPP wire bytes, including UDP/IP/PPP once.
        gap_ns = round((size + 35) * 8000 / bg["offered_mbps"])
        if gap_ns < 1:
            raise ValueError("Background packet interval is below 1 ns")
        return lines + [f'{app}.typename = "UdpBasicApp"', f"{app}.messageLength = {size}B",
                        f"{app}.startTime = {window['start_ns']}ns", f"{app}.stopTime = {window['end_ns']}ns",
                        f"{app}.sendInterval = {gap_ns}ns"]
    if bg["mode"] != "trace":
        raise ValueError("Unknown background mode")
    path, _, rows = checked_trace(bg["trace"], [["time_ns","packet_bytes"]], base)
    previous = -1
    for t, size in rows:
        if not t.isascii() or not t.isdecimal() or int(t) < previous or int(t) >= window["end_ns"]:
            raise ValueError(f"Background releases must be ordered and before window end: {t}")
        if not size.isascii() or not size.isdecimal() or not 1 <= int(size) <= 1472:
            raise ValueError(f"Invalid background UDP payload size: {size}")
        previous = int(t)
    if not rows:
        return []
    return lines + [f'{app}.typename = "BackgroundTraceApp"', f"{app}.startTime = {rows[0][0]}ns",
                    f"{app}.traceFile = {json.dumps(path.as_posix(),ensure_ascii=False)}"]


def network_ini(scenario, base=ROOT):
    net = scenario["network"]
    win = scenario["window"]
    direction = net["bottleneck_direction"]
    policy = POLICIES[scenario["comparison"]]
    seeds = scenario["seeds"]
    lines = [f"sim-time-limit = {win['end_ns'] + win['follow_up_ns']}ns", "num-rngs = 3",
             f"seed-0-mt = {seeds['network']}", f"seed-1-mt = {seeds['media']}",
             f"seed-2-mt = {seeds['background']}", "*.sender.app[*].rng-0 = 1",
             "*.receiver.app[*].rng-0 = 1", "*.bg*.app[*].rng-0 = 2"]
    for name, prefix in (("uplink","up"), ("downlink","down")):
        for hop in ("ingress","core","egress"):
            link = net[name][hop]
            par = prefix + hop.capitalize()
            lines += [f"*.{par}Rate = {link['capacity_mbps']}Mbps",
                      f"*.{par}Delay = {link['propagation_ns']}ns"]
        queue = "*.r1.ppp[1].queue" if name == "uplink" else "*.r2.ppp[0].queue"
        lines.append(f"{queue}.bufferBytes = {net['buffer_bytes']}B")
        if name == direction:
            lines += [f'{queue}.policy = "{policy}"', f"{queue}.highDscp = {net['high_dscp']}",
                      f"{queue}.clearDscp = {str(net['ingress_clear_dscp']).lower()}"]
            if policy == "C":
                weights = net["wrr_weights"]
                lines += [f"{queue}.highWeight = {weights['high']}", f"{queue}.ordinaryWeight = {weights['ordinary']}"]
    damage = net["impairments"]
    offset_ms = scenario.get("path_offset_ms", 0)
    if offset_ms and damage["mode"] != "trace":
        raise ValueError("论文轨迹起点需要连续服务表")
    if damage["mode"] == "trace":
        path, header, rows = checked_trace(damage["trace"], [["direction","packet_id","action"], PATH_HEADER], base)
        if header == PATH_HEADER:
            if not rows or offset_ms * 1_000_000 >= len(rows) * 50_000_000:
                raise ValueError("The requested start is outside the service table")
            check_paper_window(scenario, int(rows[-1][0]))
            for i,(stamp,rate,fwd,rev,p,burst,q,max_delay) in enumerate(rows):
                if (int(stamp) != i*50_000_000 or not math.isfinite(float(rate)) or float(rate)<=0
                        or int(fwd)<0 or int(rev)<0 or not 0 <= float(p)<1 or burst not in ("0","1")
                        or not 0 <= float(q)<=1 or int(max_delay)<0):
                    raise ValueError(f"Invalid 50 ms paper service slot {i} in {path}")
            host = "sender" if direction == "uplink" else "receiver"
            lines += [f"*.pathSeed = {seeds['network']}", f'*.pathForwardDirection = "{direction}"',
                      f"*.pathOffset = {offset_ms}ms", f"*.{host}.ppp[0].queue.packetCapacity = -1",
                      f"*.{host}.ppp[0].queue.dataCapacity = 8000000b",
                      f"*.impairmentFile = {json.dumps(path.as_posix(), ensure_ascii=False)}"]
            return lines + background_ini(net["background"], direction, win, base)
        if offset_ms:
            raise ValueError("逐包损伤清单没有可平移的论文服务时钟")
        seen = set()
        for lane, packet, action in rows:
            if (lane not in {"uplink","downlink"} or not PACKET_ID.fullmatch(packet) or
                    action != "drop" or (lane,packet) in seen):
                raise ValueError(f"Invalid or duplicate impairment row: {lane},{packet},{action}")
            seen.add((lane,packet))
        lines.append(f"*.impairmentFile = {json.dumps(path.as_posix(), ensure_ascii=False)}")
    elif damage["mode"] != "none":
        raise ValueError("Unknown impairment mode")
    return lines + background_ini(net["background"], direction, win, base)
