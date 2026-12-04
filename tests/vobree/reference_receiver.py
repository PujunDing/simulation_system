"""T08: replay an actual INET arrival tape through the original published receiver functions.

Run under the archived experiment Python environment (NumPy and pandas). All writes go to the new project.
"""
import argparse
import csv
import json
from pathlib import Path
import sys

ROOT=Path(__file__).resolve().parents[2]
STAGE=ROOT.parent/"VoBREE/Stage1_冗余预算与动态截断/聚合GCC与逐帧截止实验"
sys.dont_write_bytecode=True
sys.path.insert(0,str(STAGE/"完整度核查/首包计时/联合测量"))
import joint_clock as jc
import numpy as np


def check(directory, scenario_path):
    rx=jc.rx
    scenario=json.loads(scenario_path.read_text(encoding="utf8"))
    media=json.loads((ROOT/scenario["media_manifest"]["path"]).read_text(encoding="utf8"))
    events=[json.loads(line) for line in (directory/"events.ndjson").read_text(encoding="utf8").splitlines()]
    reports=list(csv.DictReader((directory/"vo-receiver-control.csv").open()))
    report_time=np.array([int(r["time_ns"])/1e6 for r in reports])
    report_loss=np.array([float(r["loss"]) for r in reports])
    frames=[]
    closes={e["tx_frame_id"]:e for e in events if e["event_type"]=="frame_closed"}
    recovered={e["tx_frame_id"]:e["details"]["source_bytes"] for e in events if e["event_type"]=="frame_delivered"}
    for i,f in enumerate(media["frames"]):
        if i not in closes:continue
        received=[e for e in events if e.get("tx_frame_id")==i and e["event_type"]=="packet_received" and e["direction"]=="uplink"]
        units=f["units"]
        groups=[dict(group=j,k=u["source_symbols"],bytes=u["length_bytes"]) for j,u in enumerate(units)]
        ix={u["unit_id"]:j for j,u in enumerate(units)}
        gen=f["release_ns"]/1e6
        tape=np.array([(i,ix.get(e["details"].get("unit_id"),-1),("source","repair","metadata").index(e["details"]["role"]),e["sim_time_ns"]/1e6) for e in received],dtype=rx.ARRIVAL)
        fr=rx.parse_frame(dict(frame=i,gen_ms=gen,hard_ms=f["hard_deadline_ns"]/1e6-gen,source_bytes=sum(u["length_bytes"] for u in units)),groups,tape)
        if not len(tape):
            assert i not in recovered
            continue
        first=np.min(tape["at"])
        frames.append(jc.clock.shift_frame(fr,first,max(0.,f["hard_deadline_ns"]/1e6-first)))
    frames.sort(key=lambda f:f.gen)
    hard=np.array([f.hard for f in frames])
    starts=np.array([f.gen for f in frames])
    ends=starts+hard
    grid=np.arange(int(np.ceil(hard.max()/5))+2)*5.
    features=np.array([f.observed(grid) for f in frames])
    loss=jc.recent_report(report_time,report_loss,starts[:,None]+grid)[1]
    checkpoints=np.array([f.historical_checkpoint() for f in frames])
    evidence=[]
    for i,f in enumerate(frames):
        history=np.flatnonzero(ends[:i]<=starts[i])
        history=history[np.argsort(ends[history],kind="stable")][-jc.WINDOW:]
        wait=jc.soft_cutoff(checkpoints,history,f.hard,loss[:,0],i,True,5.)
        while wait<f.hard and wait<f.full_at:
            if not jc.gain_test(i,history,wait,features,hard,loss,True)[0]:break
            wait=min(wait+5.,f.hard)
        wait=min(wait,f.full_at)
        expected=int(rx.mass(f.ready,wait))
        expected_close=round((f.gen+wait)*1e6)
        observed_close=closes[f.fid]["sim_time_ns"]
        assert abs(expected_close-observed_close)<=1, (f.fid,expected_close,observed_close)
        assert expected==recovered.get(f.fid,0),(f.fid,expected,recovered.get(f.fid,0))
        evidence.append(dict(tx_frame_id=f.fid,old_close_ns=expected_close,new_close_ns=observed_close,old_usable_bytes=expected,new_usable_bytes=recovered.get(f.fid,0)))
    print(json.dumps(evidence,indent=2))


if __name__=="__main__":
    p=argparse.ArgumentParser();p.add_argument("directory",type=Path)
    p.add_argument("--scenario",type=Path,default=ROOT/"configs/vobree/scenario.json")
    args=p.parse_args()
    check(args.directory,args.scenario)
