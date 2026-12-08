"""Local, content-addressed result files. Archive references always stay inside their run."""
import hashlib
import json
import os
import uuid
from functools import lru_cache
from pathlib import Path

from jsonschema import Draft202012Validator

ROOT = Path(__file__).resolve().parents[1]


def read_json(path):
    with Path(path).open(encoding="utf-8-sig") as stream:
        return json.load(stream)


@lru_cache(maxsize=None)
def validator(kind):
    return Draft202012Validator(read_json(ROOT/"contracts"/"v1"/f"{kind}.schema.json"))


def validate_schema(kind, record):
    error = next(validator(kind).iter_errors(record), None)
    if error is not None:
        raise ValueError(f"{kind}{error.json_path[1:]}: {error.message}")


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for part in iter(lambda: stream.read(1 << 20), b""):
            digest.update(part)
    return digest.hexdigest()


def file_ref(path, base):
    return {"path": path.resolve().relative_to(base.resolve()).as_posix(), "sha256": sha256(path)}


def checked_path(ref, base, *, external=False):
    path = (base / ref["path"]).resolve()
    if not external and not path.is_relative_to(base.resolve()):
        raise ValueError(f"引用越出归档目录 {ref['path']}")
    if sha256(path) != ref["sha256"]:
        raise ValueError(f"内容散列不一致 {path}")
    return path


def write_json(path, record, *, compact=False):
    tmp = path.with_name(path.name + "." + uuid.uuid4().hex + ".tmp")
    try:
        tmp.write_text(json.dumps(record, ensure_ascii=False, indent=None if compact else 2,
                                  separators=(",", ":") if compact else None,
                                  allow_nan=False) + "\n", encoding="utf-8")
        os.replace(tmp, path)
    finally:
        tmp.unlink(missing_ok=True)


def seal(path, record, kind):
    validate_schema(kind, record)
    write_json(path, record)


def write_rows(path, records, kind):
    with path.open("w", encoding="utf-8", newline="\n") as stream:
        for record in records:
            validate_schema(kind, record)
            stream.write(json.dumps(record, ensure_ascii=False, allow_nan=False, separators=(",", ":")) + "\n")
