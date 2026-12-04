"""Snapshot the actual worker inputs inside a run. Original source manifests keep their original hashes."""
from copy import deepcopy
from pathlib import Path
import re
import shutil

ROOT = Path(__file__).resolve().parents[1]
WORKER_NAME = "worker-scenario.json"


def worker_base(scenario_path):
    """Ordinary scenario references use the project root. Frozen inputs use the containing archive."""
    path = Path(scenario_path).resolve()
    return path.parent if path.name == WORKER_NAME else ROOT


def file_refs(value):
    """Yield references, including pack files and maps, without treating per-unit digests as files."""
    if isinstance(value, dict):
        if "path" in value and "sha256" in value:
            yield value
        else:
            for child in value.values():
                yield from file_refs(child)
    elif isinstance(value, list):
        for child in value:
            yield from file_refs(child)


def local_file(ref, root):
    from runner.store import checked_path
    if Path(ref["path"]).is_absolute():
        raise ValueError(f"Frozen input must use an archive-relative path: {ref['path']}")
    return checked_path(ref, root)


def freeze_worker_inputs(original_scenario, run_dir, media, artifacts, *, source_base=ROOT):
    """Return a portable scenario; read primary source bytes from their verified run-local snapshots."""
    from runner.store import checked_path, file_ref, read_json, write_json

    run_dir = Path(run_dir).resolve()
    inputs = run_dir/"inputs"
    blobs = inputs/"blobs"
    blobs.mkdir(parents=True, exist_ok=True)
    scenario = deepcopy(original_scenario)
    major = {}
    for key in ("endpoint_config","media_manifest"):
        major[key] = local_file(artifacts[key], run_dir)
        if artifacts[key]["sha256"] != original_scenario[key]["sha256"]:
            raise ValueError(f"Original and frozen primary references disagree for {key}")
    if read_json(major["media_manifest"]) != media:
        raise ValueError("Parsed media and original frozen manifest disagree")

    def stage(ref):
        # Reuse already frozen region metadata and trace snapshots when present.
        if ref == media.get("region_map") and "region_map" in artifacts:
            candidate = artifacts["region_map"]
            if candidate["sha256"] != ref["sha256"]:
                raise ValueError("Region map hash differs from the input manifest")
            local_file(candidate,run_dir)
            return dict(candidate)
        source = checked_path(ref, Path(source_base), external=True)
        suffix = source.suffix.lower()
        if not re.fullmatch(r"\.[a-z0-9]{1,12}", suffix):
            suffix = ".bin"
        target = blobs / (ref["sha256"] + suffix)
        if not target.exists():
            shutil.copyfile(source, target)
        frozen = file_ref(target, run_dir)
        if frozen["sha256"] != ref["sha256"]:
            raise ValueError(f"Changed binary while freezing {source}")
        return frozen

    def relocate(document, name):
        copied = deepcopy(document)
        for ref in file_refs(copied):
            ref.update(stage(ref))
        dest = inputs/name
        write_json(dest, copied)
        return file_ref(dest,run_dir)

    scenario["media_manifest"] = relocate(media,"media.json")
    if scenario["business"] == "vobree_uplink":
        scenario["endpoint_config"] = relocate(read_json(major["endpoint_config"]),"endpoint.json")
    else:
        scenario["endpoint_config"] = dict(artifacts["endpoint_config"])

    for key in ("background","impairments"):
        config = scenario["network"][key]
        if config["mode"] == "trace":
            ref = config["trace"]
            dest = run_dir/(key+Path(ref["path"]).suffix)
            frozen = file_ref(dest,run_dir)
            if frozen["sha256"] != ref["sha256"]:
                raise ValueError(f"Frozen {key} trace hash differs from the input scenario")
            config["trace"] = frozen

    dest = run_dir/WORKER_NAME
    write_json(dest, scenario)
    verify_worker_inputs(dest)
    artifacts["worker_scenario"] = file_ref(dest,run_dir)
    return dest


def verify_worker_inputs(worker_path):
    """Verify the scenario's transitive input closure, including media, FEC and trace data."""
    from runner.store import read_json, validate_schema

    worker_path = Path(worker_path).resolve()
    scenario = read_json(worker_path)
    validate_schema("scenario",scenario)
    root = worker_path.parent
    for ref in file_refs(scenario):
        local_file(ref,root)
    cloud = scenario["business"] == "vobree_uplink"
    media = read_json(local_file(scenario["media_manifest"],root))
    validate_schema("point-cloud" if cloud else "stereo-video",media)
    nested = [media]
    if cloud:
        nested.append(read_json(local_file(scenario["endpoint_config"],root)))
    for document in nested:
        for ref in file_refs(document):
            local_file(ref,root)
