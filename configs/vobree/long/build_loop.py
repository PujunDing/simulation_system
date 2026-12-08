"""Build a sustained VoBREE input from already measured, encoded Longdress frames."""

import argparse
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))
from runner.store import checked_path, file_ref, read_json, seal, write_json
from runner.environments import apply_paper_environment

BUILD = ROOT / "build"
BASE = ROOT / "configs/vobree/continuous/scenario-mid280.json"
CATALOG = ROOT / "media/preview-catalog.json"
LOCAL_CATALOG = BUILD / "preview-catalog.json"
TIMESTAMPS = ("generated_ns", "release_ns", "hard_deadline_ns")
DEMO_CYCLES = 100


def dense_preview(source_frames):
    """Sample actual decoded points at 1/16 within each independently decoded group."""
    from models.apps.vobree.import_regions import frame_points, np

    samples = []
    for frame in source_frames:
        xyz, rgb, groups = frame_points(frame)
        starts = np.r_[0, np.flatnonzero(groups[1:] != groups[:-1]) + 1, len(groups)]
        selection = np.concatenate([np.arange(left, right, 16) for left, right in zip(starts, starts[1:])])
        ids = np.array([unit["unit_id"] for unit in frame["units"]])
        points = np.column_stack((xyz[selection], rgb[selection], ids[groups[selection]])).tolist()
        samples.append({"source_frame_id": frame["source_frame_id"], "points": points})
    return samples


def build(out, cycles, register_preview, paper_policy=False, delivery_budget_ms=None, adaptive_budget=False,
          demo=False):
    scenario = read_json(BASE)
    media = read_json(checked_path(scenario["media_manifest"], ROOT))
    catalog = read_json(CATALOG)
    region_map = read_json(checked_path(media["region_map"], ROOT))
    preview_ref = catalog[scenario["media_manifest"]["sha256"]]["preview_points"]
    preview = read_json(checked_path(preview_ref, ROOT))
    source_frames = media["frames"]
    base_units = {row["source_frame_id"]: row["units"] for row in region_map["frames"]}
    period = scenario["window"]["end_ns"]
    if scenario["window"]["start_ns"] != 0 or not source_frames or period <= source_frames[-1]["generated_ns"]:
        raise ValueError("Expected a nonempty origin-relative source cycle")
    if delivery_budget_ms is not None and scenario["codec_timing"]["release_rule"] != "use_recorded_release":
        raise ValueError("A release-relative delivery budget requires recorded release times")
    for source in source_frames:
        checked_path(source["pack"], ROOT)

    frames, masks, original_ids = [], [], []
    for cycle in range(cycles):
        offset = cycle * period
        for source in source_frames:
            frame_id = len(frames)
            content_id = source["source_frame_id"]
            timestamps = {field: source[field] + offset for field in TIMESTAMPS}
            if delivery_budget_ms is not None:
                timestamps["hard_deadline_ns"] = timestamps["release_ns"] + delivery_budget_ms * 1_000_000
            frames.append({**source, **timestamps, "source_frame_id": frame_id})
            masks.append({"source_frame_id": frame_id, "units": base_units[content_id]})
            original_ids.append(content_id)

    out.mkdir(parents=True, exist_ok=True)
    regions_path = out / "regions.json"
    preview_path = out / "preview-points.json"
    media_path = out / "media.json"
    write_json(regions_path, {**region_map, "frames": masks})
    write_json(preview_path, {
        "schema_version": preview["schema_version"],
        "source": "Every 16th decoded point per Longdress Octree group." if demo else preview["source"],
        "frames": dense_preview(source_frames) if demo else preview["frames"],
        "aliases": [[frame_id, content_id] for frame_id, content_id in enumerate(original_ids)],
    }, compact=True)
    write_json(out / "content-map.json", {
        "origin": scenario["media_manifest"], "cycle_ns": period, "cycles": cycles,
        "sequence_provenance": "synthetic_loop_of_measured_encoded_frames",
        "source_to_content": original_ids,
    })
    seal(media_path, {
        **media, "asset_id": f"vobree-longdress-loop-{len(frames)}",
        "frames": frames, "region_map": file_ref(regions_path, ROOT),
    }, "point-cloud")
    scenario.update(
        scenario_id="vobree-longdress-loop",
        media_manifest=file_ref(media_path, ROOT),
    )
    scenario["window"]["end_ns"] = cycles * period
    if not paper_policy:
        endpoint_name = "endpoint-budget.json" if adaptive_budget else "endpoint.json"
        scenario["endpoint_config"] = file_ref(Path(__file__).with_name(endpoint_name), ROOT)
        scenario["receiver_wait"] = {"mode": "adaptive_low", "extra_ns": 0}
    if delivery_budget_ms is not None:
        scenario["scenario_id"] += f"-budget{delivery_budget_ms}"
        scenario["receiver_wait"] = {"mode": "hold_to_deadline", "extra_ns": 0}
        if adaptive_budget:
            scenario["scenario_id"] += "-adaptive"
            scenario["receiver_wait"] = {"mode": "adaptive_low", "extra_ns": 0,
                                         "min_collection_ns": 120_000_000}
    for stage in ("encode", "decode"):
        timing = scenario["codec_timing"][stage]
        if timing["mode"] == "by_source_frame":
            original = {row["source_frame_id"]: row for row in timing["frames"]}
            timing["frames"] = [{**original[content_id], "source_frame_id": frame_id}
                                for frame_id, content_id in enumerate(original_ids)]
    if demo:
        scenario["scenario_id"] = "vobree-longdress-cyclic-demo"
        scenario = apply_paper_environment(scenario, "step400", 45000)
    destination = out / ("scenario-step400.json" if demo else "scenario-mid280.json")
    seal(destination, scenario, "scenario")
    if register_preview:
        ref = file_ref(preview_path, ROOT)
        registered = read_json(LOCAL_CATALOG) if LOCAL_CATALOG.is_file() else {}
        catalog = {key: value for key, value in registered.items()
                   if value.get("preview_points", {}).get("path") != ref["path"]}
        catalog[scenario["media_manifest"]["sha256"]] = {"preview_points": ref}
        write_json(LOCAL_CATALOG, catalog)
    print(f"{len(frames)} frames, {cycles * period / 1e9:.3f} s\n{destination}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cycles", type=int, help="Repeat the measured 12-frame sequence 1–125 times")
    parser.add_argument("--out", type=Path, default=BUILD / "long-vobree", help="Output under the project's build directory")
    parser.add_argument("--register-preview", action="store_true",
                        help="Register the point preview so new run archives can carry it")
    parser.add_argument("--paper-policy", action="store_true",
                        help="Replay the original endpoint and waiting policy")
    parser.add_argument("--delivery-budget-ms", type=int, choices=(120, 135, 150),
                        help="Set the shared release-to-delivery limit in ms for each frame")
    parser.add_argument("--adaptive-budget", action="store_true",
                        help="Keep a 120 ms initial collection window within the shared 150 ms limit")
    parser.add_argument("--demo", action="store_true",
                        help="Build the dense 80-second cyclic demo with the step400 trace and adaptive 150 ms budget")
    args = parser.parse_args()
    destination = args.out.resolve()
    if args.demo and (args.paper_policy or args.delivery_budget_ms is not None or args.adaptive_budget):
        parser.error("--demo already selects an adaptive 120–150 ms budget")
    if args.demo:
        args.delivery_budget_ms = 150
        args.adaptive_budget = True
        if destination == BUILD / "long-vobree":
            destination = BUILD / "long-vobree-demo"
    cycles = args.cycles if args.cycles is not None else DEMO_CYCLES if args.demo else 30
    if not 1 <= cycles <= 125:
        parser.error("--cycles must be between 1 and 125")
    if destination == BUILD or not destination.is_relative_to(BUILD):
        parser.error("--out must identify a subdirectory of the project's build directory")
    if args.adaptive_budget and args.delivery_budget_ms != 150:
        parser.error("--adaptive-budget requires --delivery-budget-ms 150")
    if args.paper_policy and args.delivery_budget_ms is not None:
        parser.error("--paper-policy requires the original per-frame deadlines")
    if args.delivery_budget_ms is not None and destination == BUILD / "long-vobree":
        suffix = "-adaptive" if args.adaptive_budget else ""
        destination = BUILD / f"long-vobree-budget{args.delivery_budget_ms}{suffix}"
    build(destination, cycles, args.register_preview, args.paper_policy, args.delivery_budget_ms,
          args.adaptive_budget, args.demo)


if __name__ == "__main__":
    main()
