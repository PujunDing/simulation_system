"""Encode the original Longdress archive at the VoBREE measured Octree work point."""

import argparse
import csv
from concurrent.futures import ProcessPoolExecutor, as_completed
import hashlib
import importlib.util
import os
from pathlib import Path
import re
import sys
from time import perf_counter_ns
from uuid import uuid4
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[3]
BUILD = ROOT / "build"
TARGET = 572_000
PREVIEW_STEP = 16
PLY_NAME = re.compile(r"longdress/Ply/longdress_vox10_(\d+)\.ply")
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT))
from runner.store import checked_path, file_ref, read_json, sha256, write_json


def reference_path():
    provenance = read_json(ROOT / "configs/vobree/origin.json")
    index = checked_path(provenance["block_index"], ROOT, external=True)
    return index.with_name("measure_high_load.py")


def load_reference(path):
    spec = importlib.util.spec_from_file_location("longdress_octree_reference", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    if module.TARGET != TARGET:
        raise ValueError("The original encoder uses a different point count")
    return module


def members(zip_path):
    result = {}
    with ZipFile(zip_path) as archive:
        for entry in archive.infolist():
            match = PLY_NAME.fullmatch(entry.filename)
            if match is None:
                continue
            frame = int(match[1])
            if frame in result:
                raise ValueError(f"Duplicate Longdress PLY frame {frame}")
            result[frame] = (entry.filename, f"{entry.CRC:08X}")
    ordered = sorted(result)
    if not ordered or ordered != list(range(ordered[0], ordered[-1] + 1)):
        raise ValueError("The archive must contain a contiguous Longdress PLY sequence")
    return result


def signature(reference):
    inputs = (Path(__file__), Path(reference.__file__), Path(reference.octree_codec.__file__),
              reference.octree_codec.NATIVE / "octree9.dll",
              reference.PROJECT / "scripts/resample_longdress.py", reference.SCORE / "plot_total_score_frequency.py")
    digests = "\n".join(sha256(path) for path in inputs)
    return hashlib.sha256(digests.encode("ascii")).hexdigest()


def cached_frame(out, frame, entry, encoder_signature):
    stamp = out / "frames" / f"{frame}.json"
    if not stamp.is_file():
        return None
    try:
        result = read_json(stamp)
        if (result["source_frame_id"], result["zip_member"], result["zip_crc32"], result["encoder_signature"]) != (
                frame, *entry, encoder_signature):
            return None
        checked_path(result["pack"], ROOT)
        checked_path(result["points_ref"], out)
        return result["source_bytes"]
    except (OSError, ValueError, KeyError):
        return None


def write_pack(path, data):
    temporary = path.with_name(f"{path.name}.{uuid4().hex}.tmp")
    try:
        temporary.write_bytes(data)
        os.replace(temporary, path)
    finally:
        temporary.unlink(missing_ok=True)


def initialize_worker(zip_path, original_encoder, out, encoder_signature, references):
    global archive, recipe, output, input_signature, known
    os.environ["MPLCONFIGDIR"] = str(BUILD / "vobree-mpl")
    archive = ZipFile(zip_path)
    recipe = load_reference(original_encoder)
    output = out
    input_signature = encoder_signature
    known = references


def frame_scores(groups):
    np = recipe.np
    x = np.concatenate([group[1] for group in groups])
    colors = np.concatenate([group[2] for group in groups])
    counts = np.array([len(group[1]) for group in groups])
    group_ids = np.repeat(np.arange(len(groups)), counts)
    group_y = np.array([(group[0] // 16) % 16 for group in groups])
    head = (group_y + .5) * 64 >= x[:, 1].max() - recipe.HEAD_HEIGHT_FRACTION * np.ptp(x[:, 1])
    views = [recipe.score_view(x, colors, camera, group_ids, head) for camera in recipe.trial_cameras()]
    scores = recipe.fuse_views(recipe.individual_scores(views, counts, head))
    regions = [dict(unit_id=i, critical_points=int(n) if head[i] else 0,
                    ordinary_points=0 if head[i] else int(n))
               for i, n in enumerate(views[0]["visible_counts"])]
    return scores, regions


def encode_frame(frame, entry):
    np = recipe.np
    xyz, rgb, original_count, crc = recipe.read_frame(archive, frame)
    if len(xyz) != TARGET or f"{crc:08X}" != entry[1]:
        raise ValueError(f"Unexpected Longdress source points or CRC in frame {frame}")
    encode_ms, _, groups, blocks = recipe.encode_once(xyz, rgb, None)
    pack = b"".join(blocks)
    pack_digest = hashlib.sha256(pack).hexdigest()
    if frame in known and known[frame][0] == entry[1] and known[frame][1] != pack_digest:
        raise ValueError(f"Frame {frame} differs from the original measured Octree pack")

    started = perf_counter_ns()
    decoded = [recipe.decode_group(block) for block in blocks]
    decode_ms = recipe.elapsed(started)
    scores, regions = frame_scores(groups)
    points, units = [], []
    decoded_count = offset = 0
    for i, ((key, x, c), (dx, dc), blob) in enumerate(zip(groups, decoded, blocks)):
        original_order, decoded_order = recipe.sort_xyz(x), recipe.sort_xyz(dx)
        if not (np.array_equal(x[original_order], dx[decoded_order]) and
                np.array_equal(c[original_order], dc[decoded_order])):
            raise ValueError(f"Independent Octree decode changed frame {frame}, group {i}")
        preview = dx[::PREVIEW_STEP]
        points.extend(np.column_stack((preview, dc[::PREVIEW_STEP], np.full(len(preview), i))).tolist())
        units.append(dict(unit_id=i, offset_bytes=offset, length_bytes=len(blob),
                          source_symbols=(len(blob) + 1199) // 1200,
                          sha256=hashlib.sha256(blob).hexdigest(), score=float(f"{scores[i]:.12g}"),
                          cell_xyz=[key // 256, key // 16 % 16, key % 16]))
        decoded_count += len(dx)
        offset += len(blob)
    if decoded_count != TARGET or offset != len(pack):
        raise ValueError(f"Decoded point count or pack byte ranges changed for frame {frame}")

    pack_path = output / "streams" / f"{frame}.pack"
    preview_path = output / "point-previews" / f"{frame}.json"
    write_pack(pack_path, pack)
    write_json(preview_path, points, compact=True)
    write_json(output / "frames" / f"{frame}.json", dict(
        source_frame_id=frame, pack=file_ref(pack_path, ROOT), units=units, regions=regions,
        points_ref=file_ref(preview_path, output), zip_member=entry[0], zip_crc32=entry[1],
        encoder_signature=input_signature, original_points=original_count, input_points=TARGET,
        decoded_points=decoded_count, source_bytes=len(pack), preview_points=len(points),
        encode_ms=encode_ms, decode_ms=decode_ms), compact=True)
    return len(pack)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--zip", type=Path, default=ROOT / "longdress.zip")
    parser.add_argument("--reference-script", type=Path,
                        help="Path to the local VoBREE measure_high_load.py and its sibling frames.csv")
    parser.add_argument("--out", type=Path, default=BUILD / "longdress-dataset")
    parser.add_argument("--first", type=int)
    parser.add_argument("--last", type=int)
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    out = args.out.resolve()
    if not out.is_relative_to(BUILD) or out == BUILD or not 1 <= args.jobs <= 8:
        parser.error("Use an output below build/ and between one and eight workers")

    zip_path = args.zip.resolve(strict=True)
    entries = members(zip_path)
    first = args.first if args.first is not None else min(entries)
    last = args.last if args.last is not None else max(entries)
    if first not in entries or last not in entries or first > last:
        parser.error("Requested frame range falls outside the archive")
    for child in ("streams", "point-previews", "frames"):
        (out / child).mkdir(parents=True, exist_ok=True)
    os.environ["MPLCONFIGDIR"] = str(BUILD / "vobree-mpl")
    os.environ["OMP_NUM_THREADS"] = "1"
    os.environ["OPENBLAS_NUM_THREADS"] = "1"
    try:
        original = (args.reference_script or reference_path()).resolve(strict=True)
    except FileNotFoundError as error:
        parser.error(f"VoBREE reference encoder not found. Supply --reference-script: {error}")
    reference = load_reference(original)
    encoder_signature = signature(reference)
    with original.with_name("frames.csv").open(encoding="utf-8-sig", newline="") as stream:
        known = {int(row["content_frame"]): (row["raw_zip_member_crc32"], row["sha256"])
                 for row in csv.DictReader(stream)}

    selected = range(first, last + 1)
    sizes = {frame: size for frame in selected
             if (size := cached_frame(out, frame, entries[frame], encoder_signature)) is not None}
    pending = [frame for frame in selected if frame not in sizes]
    if pending:
        with ProcessPoolExecutor(max_workers=args.jobs, initializer=initialize_worker,
                                 initargs=(zip_path, original, out, encoder_signature, known)) as pool:
            futures = {pool.submit(encode_frame, frame, entries[frame]): frame for frame in pending}
            for future in as_completed(futures):
                frame = futures[future]
                sizes[frame] = future.result()
                print(f"{len(sizes)}/{len(selected)} frames encoded or verified; {frame}: {sizes[frame]} B", flush=True)
    write_json(out / "encoding-summary.json", dict(source_archive=zip_path.name, source_frames=sorted(entries),
        completed_frame_ids=sorted(sizes), encoder_signature=encoder_signature, preview_stride=PREVIEW_STEP,
        source_payload_bytes=sum(sizes.values()), point_count_per_frame=TARGET,
        original_pack_matches=sorted(f for f in sizes if f in known and known[f][0] == entries[f][1])))


if __name__ == "__main__":
    main()
