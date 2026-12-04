"""T08. Drive the new sender with the original four releases and the actual aggregate reports it observed."""
import argparse
import csv
import itertools
import json
from pathlib import Path
import struct
import subprocess

ROOT=Path(__file__).resolve().parents[2]
ORIGINAL=ROOT.parent/"VoBREE/端到端总实验_共享上行/TCP时延排查/三方案端到端/六工况完整度/高负载重测_1.75MB/vobree/runs/mid280/62101"


def rows(path,limit=4):
    with path.open(encoding="utf8") as stream:
        return list(itertools.islice(csv.DictReader(stream),limit))


def main(native,old,out):
    out.mkdir(exist_ok=True,parents=True)
    cadence=rows(old/"cadence.csv")
    budget=rows(old/"budget.csv")
    applied=out/"historical-feedback.tsv"
    previous=0
    with applied.open("w",encoding="ascii") as tape:
        for c,b in zip(cadence,budget):
            report=int(c["gcc_report_id"])
            if report>previous:
                print(round(float(c["gcc_report_arrived_ms"])*1e6),round(float(c["gcc_report_measured_ms"])*1e6),
                      report,c["applied_ceiling_mbps"],b["reported_loss"],b["consecutive"],file=tape)
                previous=report
    exe=out/"sender-reference.exe"
    subprocess.run(["g++","-O2","-std=c++17","-I",str(ROOT/"models/apps/vobree"),"-I",str(ROOT/"include"),
                    str(Path(__file__).with_suffix(".cpp")),"-o",str(exe)],check=True)
    sent=out/"paced.csv"
    subprocess.run([str(exe),str(native/"vo-input.tsv"),str(applied),str(native/"fec_lookup.csv"),str(sent)],check=True)
    attempts=rows(sent,10000)
    ledger=rows(old/"sender_ledger.csv")
    start=rows(old/"first_source_tx.csv")
    comparable=[0]*4
    by_id={int(p["packet"]):p for p in attempts}
    # Reordering is bounded in this tape. Read all arrivals through the hard cutoff
    # plus 1 s, well beyond these frames' last issued packet and monitored tail.
    with (old/"arrivals.bin").open("rb") as arrival, (old/"arrival_packet_trace.bin").open("rb") as seq:
        while raw:=arrival.read(18):
            f,g,kind,t=struct.unpack("<iihd",raw)
            pid,size=struct.unpack("<IH",seq.read(6))
            if t>1400:break
            if f<4:
                now=by_id[pid]
                assert tuple(map(int,(now["frame"],now["unit"],now["kind"],now["body"])))==(f,g,kind,size), (pid,now,f,g,kind,size)
                comparable[f]+=1
    evidence=[]
    for i in range(4):
        tx=[p for p in attempts if int(p["frame"])==i]
        counts=[sum(int(p["kind"])==k for p in tx) for k in range(3)]
        l=ledger[i]
        expected=[int(l["generated"])-int(l["unsent"]),int(l["fec_sent"]),int(l["metadata_sent"])]
        assert expected==counts
        assert comparable[i]==sum(int(l[k]) for k in ("arrived","fec_arrived","metadata_arrived"))
        first=min(int(p["at_ns"]) for p in tx if p["kind"]=="0")
        time_error=first-round(float(start[i]["first_send_ms"])*1e6)
        assert abs(time_error)<=1, (i,first,time_error)
        evidence.append(dict(tx_frame_id=i,source_sent=counts[0],repair_sent=counts[1],metadata_sent=counts[2],
                             matched_original_arrival_ids=comparable[i],first_source_departure_error_ns=time_error))
    (out/"sender-equivalence.json").write_text(json.dumps(evidence,indent=2)+"\n",encoding="utf8")
    print(json.dumps(evidence,indent=2))


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("native",type=Path,help="Native output for the seed-62101 four-frame demo")
    parser.add_argument("--original",type=Path,default=ORIGINAL)
    parser.add_argument("--out",type=Path,default=ROOT/"build/vobree-sender-reference")
    args=parser.parse_args()
    main(args.native,args.original,args.out)
