"""Compile authenticated v1 VoBREE inputs, run native INET, and normalize endpoint events."""
import argparse
import csv
from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
import sys
import math

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))


def verified(ref, base=ROOT):
    path = Path(base) / ref["path"]
    data = path.read_bytes()
    if sha256(data).hexdigest() != ref["sha256"]:
        raise ValueError(f"SHA-256 mismatch: {path}")
    return data


def allocate(weights, budget, caps):
    """Stable largest remainder with saturated positions removed, from simulate_iid.py."""
    active = [i for i,(w,c) in enumerate(zip(weights,caps)) if w>0 and c>0]
    counts = [0]*len(caps)
    if budget > sum(caps[i] for i in active):
        raise ValueError("Requested repair budget exceeds RS(255,k) capacity")
    while budget:
        total = sum(weights[i] for i in active)
        shares = {i: budget*(weights[i]/total) for i in active}
        clipped = [i for i in active if shares[i]>caps[i]]
        if clipped:
            for i in clipped:
                counts[i]=caps[i]
                budget-=caps[i]
                active.remove(i)
            continue
        for i in active:
            counts[i]=math.floor(shares[i])
        order=sorted((i for i in active if counts[i]<caps[i]),key=lambda i: counts[i]-shares[i])
        for i in order[:budget-sum(counts[i] for i in active)]:
            counts[i]+=1
        break
    return counts


def quota_bands(units):
    """All native ratio candidates indexed by ratio_percent / 5."""
    k=[u["source_symbols"] for u in units]
    scores=[u["score"] for u in units]
    if any(not 1<=n<=255 for n in k) or any(not 0<=s<=1 for s in scores):
        raise ValueError("Invalid RS geometry or protection score")
    caps=[255-n for n in k]
    weights=[n*s**.25 for n,s in zip(k,scores)] if any(scores) else k
    positive_capacity=sum(c for c,s in zip(caps,scores) if s>0)
    bands=[]
    for pct in range(0,31,5):
        budget=sum(k)*pct//100
        if budget>sum(caps):
            bands.append([-1]*len(k))
        elif any(scores) and positive_capacity<budget:
            first=[c if s>0 else 0 for c,s in zip(caps,scores)]
            rest=allocate(k,budget-positive_capacity,[c-n for c,n in zip(caps,first)])
            bands.append([x+y for x,y in zip(first,rest)])
        else:
            bands.append(allocate(weights,budget,caps))
    return bands


def duration(stage, fid):
    if stage["mode"]=="fixed":
        return stage["duration_ns"]
    return next(r["duration_ns"] for r in stage["frames"] if r["source_frame_id"]==fid)


def compile_input(scenario, out, base=ROOT):
    from models.network.scenario import network_ini
    media=json.loads(verified(scenario["media_manifest"], base))
    endpoint=json.loads(verified(scenario["endpoint_config"], base))
    if endpoint["profile"]!="vo_measured-adaptive_smooth-v1" or media["business"]!="vobree_uplink":
        raise ValueError("Unsupported VoBREE media or endpoint profile")
    rebase=endpoint.get("rebase_delay_floor", False)
    corroborate=endpoint.get("corroborate_drain", False)
    if type(rebase) is not bool:
        raise ValueError("rebase_delay_floor must be a boolean")
    if type(corroborate) is not bool:
        raise ValueError("corroborate_drain must be a boolean")
    (out/"fec_lookup.csv").write_bytes(verified(endpoint["fec_lookup"], base))
    timing=scenario["codec_timing"]
    win=scenario["window"]
    frames=[f for f in media["frames"] if f["generated_ns"]<win["end_ns"]]
    if not frames:
        raise ValueError("No VoBREE generation before observation end")
    wait=scenario.get("receiver_wait",{"mode":"adaptive","extra_ns":0})
    wait_mode=wait["mode"]
    cost_per_ms=wait.get("cost_per_ms",.001)
    adaptive_wait = wait_mode in ("adaptive", "adaptive_low", "adaptive_probe")
    if cost_per_ms not in (.0005,.00075,.001,.0015,.002) or ("cost_per_ms" in wait and not adaptive_wait):
        raise ValueError("Waiting cost must be one of the five paper values and applies to adaptive waiting only")
    grace=wait["extra_ns"]
    min_collection=wait.get("min_collection_ns",0)
    if ((not adaptive_wait and wait_mode != "hold_to_deadline") or type(grace) is not int
            or not 0 <= grace <= 50_000_000 or (adaptive_wait and grace)):
        raise ValueError("Invalid receiver_wait: adaptive modes require zero grace, hold_to_deadline allows 0..50000000 ns")
    if (type(min_collection) is not int or not 0 <= min_collection <= 150_000_000
            or ("min_collection_ns" in wait and wait_mode != "adaptive_low")):
        raise ValueError("Invalid receiver_wait: min_collection_ns requires adaptive_low and must be 0..150000000 ns")
    if grace and any(f["hard_deadline_ns"]+grace+duration(timing["decode"],f["source_frame_id"])
                     >win["end_ns"]+win["follow_up_ns"] for f in frames):
        raise ValueError("follow_up_ns must cover receiver grace and subsequent decode time")
    with (out/"vo-input.tsv").open("w", encoding="ascii") as target:
        encoder_free=0
        for f in frames:
            fid=f["source_frame_id"]
            gen=f["generated_ns"]
            if timing["release_rule"]=="use_recorded_release":
                release=f["release_ns"]
                start=-1
            else:
                start=max(encoder_free,gen)
                release=start+duration(timing["encode"],fid)
                encoder_free=release
            if release<gen or f["hard_deadline_ns"]<gen:
                raise ValueError(f"Invalid release or deadline for {fid}")
            units=f["units"]
            if len({u["unit_id"] for u in units})!=len(units):
                raise ValueError(f"Duplicate unit in frame {fid}")
            if media.get("payload_mode","encoded_bytes")=="encoded_bytes":
                pack=verified(f["pack"], base)
                previous=0
                for u in sorted(units,key=lambda u:u["offset_bytes"]):
                    off=u["offset_bytes"]; end=off+u["length_bytes"]
                    if off<previous or end>len(pack) or sha256(pack[off:end]).hexdigest()!=u["sha256"]:
                        raise ValueError(f"Invalid encoded unit {fid}/{u['unit_id']}")
                    previous=end
            bands=quota_bands(units)
            print(fid,gen,start,release,f["hard_deadline_ns"],duration(timing["decode"],fid),len(units),file=target)
            for i,u in enumerate(units):
                if (u["length_bytes"]+1199)//1200!=u["source_symbols"]:
                    raise ValueError(f"VoBREE 1200-byte symbol geometry mismatch: {fid}/{u['unit_id']}")
                print(u["unit_id"],u["length_bytes"],u["source_symbols"],u["score"],*(b[i] for b in bands),file=target)
    network_base=(ROOT/"configs/network/base.ini").as_posix()
    lines=[f"include {network_base}","", "[General]",*network_ini(scenario,base=base),
           "*.sender.numApps = 1","*.receiver.numApps = 1",
           '*.sender.app[0].typename = "VoBreeApp"','*.receiver.app[0].typename = "VoBreeApp"',
           f'*.receiver.app[0].rebaseDelayFloor = {str(rebase).lower()}',
           f'*.receiver.app[0].corroborateDrain = {str(corroborate).lower()}',
           f'*.receiver.app[0].waitMode = "{wait_mode}"',f'*.receiver.app[0].receiveGraceNs = {grace}',
           f'*.receiver.app[0].minCollectionNs = {min_collection}',
           f'*.receiver.app[0].waitCostPerMs = {cost_per_ms}',
           "*.sender.app[0].isSender = true",f'**.app[0].mediaSeed = {scenario["seeds"]["media"]}',
           f'**.app[0].highDscp = {scenario["network"]["high_dscp"] if scenario["comparison"]!="A_fifo" else 0}',
           f'**.app[0].scoreFloor = {endpoint["mark_score_at_least"]}',
           f'**.app[0].openingCeiling = {endpoint["opening_ceiling_mbps"]}',
           f'**.app[0].endNs = {win["end_ns"]+win["follow_up_ns"]}']
    (out/"vo.ini").write_text("\n".join(lines)+"\n",encoding="utf8")
    return frames


def normalize_events(out, frames, run_id):
    # Differentiate UDP offers from actual source-interface transmission starts.
    # Hardware/queue discard before transmission leaves only the raw app-clock offer.
    ppp={}
    with (out/"ppp-frames.csv").open(encoding="utf8",newline="") as trace:
        for record in csv.DictReader(trace):
            name=record["packet_id"]
            if record["node"] not in ("sender","receiver") or record["event"] not in ("tx","rx"):
                continue
            if not name.startswith(("ordinary_media-","high_media-","feedback-")):
                continue
            key=(record["node"],record["event"],int(name.rsplit("-",1)[1]))
            if key in ppp:
                raise ValueError(f"Multiple PPP transmissions for one unfragmented VoBREE attempt: {key}")
            ppp[key]=int(record["time_ns"]),int(record["wire_bytes"])
    rows=[]
    for node in ("sender","receiver"):
        with (out/f"vo-{node}.tsv").open(encoding="utf8") as src:
            for row in csv.reader(src, delimiter="\t",quoting=csv.QUOTE_NONE):
                ns,order,idx,direction,kind,details=row
                fields=json.loads(details)
                if kind in ("packet_sent","packet_received"):
                    action="tx" if kind=="packet_sent" else "rx"
                    observation=ppp.get((node,action,fields["packet_id"]))
                    if observation is None and action=="tx":
                        continue
                    if observation is None:
                        raise ValueError(f"Missing PPP receive observation for {fields['packet_id']}")
                    ns,wire=observation
                    if wire!=fields["ip_bytes"]+7:
                        raise ValueError(f"PPP length mismatch for {fields['packet_id']}: {wire}")
                    fields["wire_bytes"]=wire
                event=dict(schema_version="1.0",provenance="simulation",run_id=run_id,sim_time_ns=int(ns),
                           business="vobree_uplink",direction=direction,event_type=kind,details=fields)
                if int(idx)>=0:
                    event.update(tx_frame_id=int(idx),source_frame_id=frames[int(idx)]["source_frame_id"])
                rows.append((int(ns),int(order),event))
    with (out/"events.ndjson").open("w",encoding="utf8") as target:
        for seq,(_,_,event) in enumerate(sorted(rows,key=lambda r:r[:2])):
            event["seq"]=seq
            target.write(json.dumps(event,separators=(",",":"))+"\n")


def main():
    from models.network.run import launch_spec
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--scenario",type=Path,required=True)
    p.add_argument("--run-id",required=True)
    p.add_argument("--out",type=Path,required=True)
    a=p.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,127}",a.run_id):
        p.error("Invalid run ID")
    out=a.out.resolve()
    out.mkdir(exist_ok=True,parents=True)
    scenario=json.loads(a.scenario.read_text(encoding="utf-8-sig"))
    from runner.freeze import worker_base
    frames=compile_input(scenario,out,base=worker_base(a.scenario))
    command,env=launch_spec(out/"vo.ini",out,run_id=a.run_id,window=scenario["window"])
    if env.get("SIM_WORKBENCH_COMPACT") != "1":
        (out/"vobree-command.json").write_text(json.dumps(command),encoding="utf8")
    subprocess.run(command,cwd=out,env=env,check=True)
    normalize_events(out,frames,a.run_id)

if __name__=="__main__":
    main()
