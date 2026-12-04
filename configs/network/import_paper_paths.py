"""Rebuild seed 62101, the four-frame media fixture's seed, from the actual Section 4.3 CSV inputs."""
import csv
from decimal import Decimal
import gzip
import hashlib
import io
import itertools
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BASE = ROOT.parent/"VoBREE/端到端总实验_共享上行/TCP时延排查/三方案端到端/六工况完整度"
ARCHIVE = BASE/"随机链路复测/网络轨迹"
HIGH = BASE/"高负载重测_1.75MB"
SEED = 62101
HEADER = "time_ns,capacity_mbps,forward_base_ns,reverse_base_ns,loss_probability,burst,reorder_probability,reorder_max_ns".split(",")
OUT = ROOT/"configs/vobree/environments"


def rows(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def ns(ms):
    return int(round(Decimal(ms)*1_000_000))


def write(path, obj):
    path.write_bytes((json.dumps(obj,ensure_ascii=False,indent=2)+"\n").encode())


def generate():
    OUT.mkdir(parents=True,exist_ok=True)
    traces=OUT/"traces"
    traces.mkdir(exist_ok=True)
    report = [r for r in rows(ARCHIVE/"轨迹核验.csv") if int(r["seed"]) == SEED]
    entries=[]
    for case in rows(ARCHIVE/"工况.csv"):
        id=case["case"]
        meta=next(r for r in report if r["case"]==id)
        folder=ARCHIVE/"inputs"/id/str(SEED)
        source_files={k:folder/name for k,name in (("service_sha256","service_path.csv"),("erasure_sha256","impairment.csv"),("reorder_sha256","packet_reorder.csv"))}
        signatures=json.loads((HIGH/"vobree/runs"/id/str(SEED)/"metrics.json").read_bytes())["inputs"]
        frame_log=HIGH/"vobree/runs"/id/str(SEED)/"frame_delivery.csv.gz"
        with gzip.open(frame_log,"rt",encoding="utf-8-sig",newline="") as source:
            first_four=[dict(source_frame_id=int(r["content_frame"]),usable_bytes=int(r["usable_bytes"]),
                             close_ns=ns(r["close_ms"])) for r in itertools.islice(csv.DictReader(source),4)]
        for key,path in source_files.items():
            if sha(path)!=meta[key] or meta[key]!=signatures[path.name]:
                raise ValueError(f"Section 4.3 input does not match the actual run receipt: {path}")
        service=rows(source_files["service_sha256"])
        damage=rows(source_files["erasure_sha256"])
        reorder,=rows(source_files["reorder_sha256"])
        if len(service)!=3001 or len(damage)!=3001:
            raise ValueError(f"Incomplete 150 s path: {id}")
        output=io.StringIO()
        writer=csv.writer(output,lineterminator="\n")
        writer.writerow(HEADER)
        for i,(rate,loss) in enumerate(zip(service,damage)):
            if ns(rate["time_ms"])!=i*50_000_000 or ns(loss["time_ms"])!=i*50_000_000:
                raise ValueError(f"Misaligned service and impairment clocks: {id}, row {i}")
            writer.writerow([i*50_000_000,rate["capacity_mbps"],ns(rate["forward_base_ms"]),
                             ns(rate["reverse_base_ms"]),loss["loss_probability"],loss["burst"],
                             reorder["probability"],ns(reorder["max_delay_ms"])])
        trace=traces/(id+".csv")
        trace.write_bytes(output.getvalue().encode())
        scenario=json.loads((ROOT/"configs/vobree/scenario.json").read_bytes())
        scenario.update(scenario_id="vobree-paper-"+id,comparison="A_fifo")
        net=scenario["network"]
        net.pop("wrr_weights", None)
        caps=[int(c) for c in case["capacity_profile_mbps"].split("→")]
        nominal_rtt=int(case["rtt_ms"])
        for direction in ("uplink","downlink"):
            for seg in ("ingress","egress"):
                net[direction][seg].update(capacity_mbps=1000,propagation_ns=0)
            net[direction]["core"].update(capacity_mbps=caps[0] if direction=="uplink" else 40,
                                          propagation_ns=nominal_rtt*500_000)
        net.update(buffer_bytes=1_000_000,background={"mode":"none"},
                   impairments={"mode":"trace","trace":{"path":trace.relative_to(ROOT).as_posix(),"sha256":sha(trace)}})
        scenario["seeds"].update(network=SEED)
        name=f"scenario-{id}.json"
        write(OUT/name,scenario)
        burst=int(case["burst"])
        strong=float(reorder["probability"])>.01
        label=case["capacity_profile_mbps"]+" Mbps · RTT "+case["rtt_ms"]+" ms · "+("成串丢包" if burst else "独立丢包")+(" / 强乱序" if strong else " / 弱乱序")
        entries.append(dict(id=id,label=label,scenario=name,nominal_capacity_mbps=caps,nominal_rtt_ms=nominal_rtt,
                            loss_model=case["loss_model"],loss_probability=float(case["loss_probability"]),
                            reorder_probability=float(reorder["probability"]),reorder_max_ms=float(reorder["max_delay_ms"]),
                            step_ms=[int(float(meta[key])) for key in ("step_down_ms","step_up_ms") if float(meta[key])>=0],
                            seed=SEED,trace_sha256=sha(trace),original_sha256={p.name:sha(p) for p in source_files.values()},
                            frame_log_sha256=sha(frame_log),original_first_four=first_four))
    catalog={"default":"mid280","entries":entries}
    write(OUT/"catalog.json",catalog)


if __name__=="__main__":
    generate()
