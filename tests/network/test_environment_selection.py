"""Both media profiles consume the same verified paper trace on their media-bearing core link."""
import json
import sys
from copy import deepcopy
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from models.network.scenario import network_ini
from runner.store import validate_schema


def load(path):
    return json.loads((ROOT/path).read_bytes())


@pytest.mark.parametrize(("source", "media_direction", "media_host"), [
    ("configs/webrtc/scenario-gcc.json", "downlink", "receiver"),
    ("configs/vobree/continuous/scenario-mid280.json", "uplink", "sender"),
])
def test_every_profile_preserves_media_and_uses_direction(source, media_direction, media_host):
    from runner.environments import apply_paper_environment

    base = load(source)
    original = deepcopy(base)
    reverse = "uplink" if media_direction == "downlink" else "downlink"
    for entry in load("configs/vobree/environments/catalog.json")["entries"]:
        scenario = apply_paper_environment(base, entry["id"])
        validate_schema("scenario", scenario)
        for key in ("media_manifest", "endpoint_config", "window", "codec_timing", "comparison"):
            assert scenario[key] == original[key]
        assert scenario["paper_environment"] == entry["id"]
        assert scenario["path_offset_ms"] == 0
        assert scenario["seeds"]["media"] == base["seeds"]["media"]
        assert scenario["seeds"]["network"] == entry["seed"]
        net = scenario["network"]
        assert net["bottleneck_direction"] == media_direction
        assert net[media_direction]["core"]["capacity_mbps"] == entry["nominal_capacity_mbps"][0]
        assert net[reverse]["core"]["capacity_mbps"] == 40
        assert net[media_direction]["core"]["propagation_ns"] + net[reverse]["core"]["propagation_ns"] == entry["nominal_rtt_ms"] * 1_000_000
        assert net["impairments"]["trace"]["sha256"] == entry["trace_sha256"]
        assert net["background"]["mode"] == "none"
        ini = network_ini(scenario)
        assert f'*.pathForwardDirection = "{media_direction}"' in ini
        assert f"*.{media_host}.ppp[0].queue.dataCapacity = 8000000b" in ini
    assert base == original


def test_unknown_environment_fails_before_launch():
    from runner.environments import apply_paper_environment
    with pytest.raises(ValueError, match="工况"):
        apply_paper_environment(load("configs/webrtc/scenario-gcc.json"), "../invalid")


@pytest.mark.parametrize("offset", [-1, 150_000, 150_001, 1.5])
def test_invalid_service_clock(offset):
    from runner.environments import apply_paper_environment
    with pytest.raises(ValueError, match="轨迹起点"):
        apply_paper_environment(load("configs/webrtc/scenario-gcc.json"), "step400", offset)


def test_complete_follow_up_must_fit_reference_clock():
    from runner.environments import apply_paper_environment
    from runner.run import adjusted_scenario, cover_receiver_follow_up
    raw = load("configs/vobree/environments/scenario-mid280.json")
    raw["window"]["follow_up_ns"] = 0
    raw["window"]["end_ns"] = 205_000_000
    scenario = apply_paper_environment(adjusted_scenario(raw,None,"hold_to_deadline",50), "step400",149750)
    network_ini(scenario)
    cover_receiver_follow_up(scenario,load(raw["media_manifest"]["path"]))
    assert scenario["window"]["end_ns"] + scenario["window"]["follow_up_ns"] > 250_000_000
    with pytest.raises(ValueError,match="随访"):
        network_ini(scenario)


def test_summary_labels_resolve_actual_trace_and_background():
    from analysis.metrics import network_condition
    from runner.environments import apply_paper_environment
    original = load("configs/vobree/environments/scenario-mid280.json")
    selected = apply_paper_environment(original, "high400", 150)
    assert selected["scenario_id"]==original["scenario_id"]
    assert network_condition(selected)=={
        "paper_environment":"high400", "path_offset_ms":150,
        "media_direction":"uplink", "background_mode":"none",
    }
    original["network"]["background"]={"mode":"constant","offered_mbps":12.5,"packet_bytes":1000}
    assert network_condition(original)=={
        "paper_environment":"mid280", "path_offset_ms":0,
        "media_direction":"uplink", "background_mode":"constant", "background_mbps":12.5,
    }
    cfg = load("configs/webrtc/scenario-gcc.json")
    assert network_condition(cfg)["paper_environment"] is None
    assert network_condition(cfg)["media_direction"]=="downlink"
    saved = load("contracts/examples/summary.json")
    validate_schema("summary", saved)
    saved["network_condition"]=network_condition(original)
    validate_schema("summary", saved)
    del saved["network_condition"]["background_mbps"]
    with pytest.raises(ValueError):
        validate_schema("summary", saved)
