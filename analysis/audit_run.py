"""Check archived endpoint throughput against actual PPP reception, and jitter against app events."""
import argparse
import csv
import json
import math
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from runner.run import inspect
from runner.store import read_json, write_json


def audit(index_path):
    index_path = Path(index_path).resolve()
    record = inspect(index_path)
    if record["status"] != "completed":
        raise ValueError("只能复算已完成的运行")
    folder = index_path.parent
    def path(name):
        return folder/record["artifacts"][name]["path"]
    stats = read_json(path("summary"))
    lower, upper = (stats["window"][k] for k in ("start_ns","end_ns"))
    receiver = "receiver" if record["business"] == "vobree_uplink" else "sender"
    ip_bytes = 0
    with path("link_frames").open(newline="", encoding="utf-8") as stream:
        for row in csv.DictReader(stream):
            t = int(row["time_ns"])
            if (row["node"] == receiver and row["event"] == "rx" and lower <= t < upper
                    and row["packet_id"].startswith(("ordinary_media-","high_media-"))):
                ip_bytes += int(row["wire_bytes"]) - 7  # This version of INET uses seven octets of PPP framing.
    origin, pairs, previous, arrivals, delivered_bytes = {}, [], None, 0, 0
    frames = {}
    with path("frames").open(encoding="utf-8") as stream:
        for line in stream:
            f = json.loads(line)
            frames[f["tx_frame_id"]] = f
    with path("events").open(encoding="utf-8") as stream:
        for line in stream:
            e=json.loads(line)
            when=e["sim_time_ns"]
            if e["event_type"]=="frame_generated":
                origin[e["tx_frame_id"]]=when
            if e["event_type"]=="frame_delivered":
                fid=e["tx_frame_id"]
                transit=when-origin[fid]
                if lower<=when<upper:
                    arrivals += 1
                    if previous is not None:
                        pairs.append(abs(transit-previous))
                    if when<=frames[fid]["hard_deadline_ns"]:
                        delivered_bytes+=e["details"]["source_bytes"]
                previous=transit
    duration_s=(upper-lower)/1e9
    expected={"receiver_ip_throughput_mbps":ip_bytes*8/1e6/duration_s,
              "on_time_source_goodput_mbps":delivered_bytes*8/1e6/duration_s}
    for key,val in expected.items():
        if not math.isclose(stats[key],val,rel_tol=1e-12,abs_tol=1e-10):
            raise ValueError(f"{key}: archived={stats[key]} independent={val}")
    jitter=sum(pairs)/len(pairs)/1e6 if pairs else None
    archived=stats["mean_frame_jitter_ms"]
    if (archived["sample_count"]!=len(pairs) or (archived["value"] is None)!=(jitter is None)
            or (jitter is not None and not math.isclose(archived["value"],jitter,rel_tol=1e-12,abs_tol=1e-10))):
        raise ValueError(f"平均交付抖动复算不符 {archived}, {jitter}")
    return {"run_id":record["run_id"],"receiver_node":receiver,"ip_bytes":ip_bytes,
            "on_time_source_bytes":delivered_bytes,"deliveries_in_window":arrivals,
            "valid_jitter_pairs":len(pairs),"mean_frame_jitter_ms":jitter,**expected}


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("index",type=Path)
    parser.add_argument("--output",type=Path)
    args=parser.parse_args()
    result=audit(args.index)
    if args.output:
        write_json(args.output,result)
    print(json.dumps(result,ensure_ascii=False))
