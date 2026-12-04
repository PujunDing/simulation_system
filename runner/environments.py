"""Select the verified Section 4.3 network independently of the selected media and endpoint."""
from copy import deepcopy
from pathlib import Path

from runner.store import read_json

CATALOG = Path(__file__).resolve().parents[1] / "configs/vobree/environments/catalog.json"


def apply_paper_environment(base, identifier, offset_ms=0):
    """Return a new scenario. The offset moves the service clock only; endpoints start cold."""
    entries = read_json(CATALOG)["entries"]
    entry = next((item for item in entries if item["id"] == identifier), None)
    if entry is None:
        raise ValueError(f"未知论文工况 {identifier}")
    if type(offset_ms) is not int or not 0 <= offset_ms < 150_000:
        raise ValueError("论文轨迹起点必须为 0 至 149999 的整数毫秒")
    source = read_json(CATALOG.parent / entry["scenario"])
    net = source["network"]
    trace = net["impairments"]["trace"]
    if entry["trace_sha256"] != trace["sha256"] or source["seeds"]["network"] != entry["seed"]:
        raise ValueError(f"工况 {identifier} 的目录、服务表或种子不一致")

    selected = deepcopy(base)
    selected["paper_environment"] = identifier
    selected["path_offset_ms"] = offset_ms
    selected["seeds"]["network"] = entry["seed"]
    output = selected["network"]
    for key in ("buffer_bytes", "admission", "background", "impairments"):
        output[key] = net[key]
    forward = "uplink" if selected["business"] == "vobree_uplink" else "downlink"
    reverse = "downlink" if forward == "uplink" else "uplink"
    output.update(bottleneck_direction=forward)
    output[forward], output[reverse] = net["uplink"], net["downlink"]
    return selected
