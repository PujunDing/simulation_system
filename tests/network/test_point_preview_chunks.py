"""Verify file-backed point previews can be frozen and audited with a run."""

import json
from pathlib import Path
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from runner import run
from runner.store import file_ref, read_json, write_json


@pytest.fixture
def chunk_preview(tmp_path, monkeypatch):
    monkeypatch.setattr(run, "ROOT", tmp_path)
    media_dir = tmp_path / "media"
    media_dir.mkdir()
    manifest = media_dir / "preview-points.json"
    chunk = media_dir / "point-previews" / "1051.json"
    chunk.parent.mkdir()
    write_json(chunk, [[10, 11, 12, 20, 21, 22, 5]])
    revision = "8" * 64
    preview = {"schema_version": "1.0", "source": "fixture",
               "frames": [{"source_frame_id": 1051, "points_ref": file_ref(chunk, media_dir)}],
               "aliases": [[42, 1051]]}
    write_json(manifest, preview)
    write_json(media_dir / "preview-catalog.json", {revision: {"preview_points": file_ref(manifest, tmp_path)}})
    output = tmp_path / "run"
    output.mkdir()
    return tmp_path, revision, output, chunk


def test_copies_and_audits_point_chunk(chunk_preview):
    base, revision, output, source = chunk_preview
    artifact = run.freeze_preview({"sha256": revision}, {}, output, base)["preview_points"]
    frozen_chunk = output / "point-previews" / source.name
    assert frozen_chunk.read_bytes() == source.read_bytes()
    assert read_json(output / artifact["path"])["aliases"] == [[42, 1051]]

    for name in ("stdout.txt", "stderr.txt", "scenario.json"):
        (output / name).touch()
    index = {"schema_version": "1.0", "provenance": "synthetic_fixture", "run_id": "chunks",
             "business": "vobree_uplink", "scenario_id": "chunks", "comparison": "A_fifo", "status": "failed",
             "engine": {"omnetpp_version": "test", "inet_version": "test", "model_revision": "test"},
             "command": ["fixture"], "exit_code": 1, "failure_reason": "fixture",
             "artifacts": {"scenario_snapshot": file_ref(output / "scenario.json", output),
                           "stdout": file_ref(output / "stdout.txt", output),
                           "stderr": file_ref(output / "stderr.txt", output),
                           "preview_points": artifact}}
    index_path = output / "result.json"
    write_json(index_path, index)
    assert run.inspect(index_path) == index
    frozen_chunk.write_text(json.dumps([[0, 0, 0, 0, 0, 0, 5]]), encoding="utf-8")
    with pytest.raises(ValueError, match="散列"):
        run.inspect(index_path)


def test_rejects_point_chunk_that_overwrites_run_metadata(chunk_preview):
    base, revision, output, source = chunk_preview
    manifest = source.parent.parent / "preview-points.json"
    preview = read_json(manifest)
    preview["frames"][0]["points_ref"]["path"] = "point-previews/../status.json"
    write_json(manifest, preview)
    write_json(manifest.parent / "preview-catalog.json", {revision: {"preview_points": file_ref(manifest, base)}})
    with pytest.raises(ValueError, match="点云预览分片路径"):
        run.freeze_preview({"sha256": revision}, {}, output, base)
    assert not (output / "status.json").exists()
