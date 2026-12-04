"""Encode and publish the rendered 4K SBS head-motion clip for the WebRTC workbench."""
import argparse
import csv
import subprocess
from pathlib import Path

from build_sunflower_trace import (
    FPS, assemble_sample, digest, encoder_options, probe, rebuild, save,
)

FRAME_COUNT = 120
SAMPLE = "head-motion"
DIRECTORY = "head-motion-sbs"
ASSET_PREFIX = "head-motion-sbs4k"


def encode(args, codec, target):
    # The renderer supplies a 4K SBS frame with correct eye order and pixel sampling.
    command = [args.ffmpeg, "-nostdin", "-loglevel", "error", "-y", "-threads", "3",
               "-i", str(args.source), "-map", "0:v:0", "-an", "-frames:v", str(FRAME_COUNT),
               *encoder_options(codec), str(target)]
    subprocess.run(command, check=True)


def build_files(args, stage, catalog):
    source = probe(args.ffprobe, args.source, "stream=width,height,r_frame_rate")["streams"][0]
    if (source["width"], source["height"], source["r_frame_rate"]) != (3840, 2160, f"{FPS}/1"):
        raise ValueError("Expected the renderer's 3840×2160 single-track stereo master at 30 fps")
    with args.poses.open(encoding="utf-8", newline="") as stream:
        if len(list(csv.DictReader(stream))) != FRAME_COUNT:
            raise ValueError(f"Expected {FRAME_COUNT} head poses at {FPS} fps")
    assemble_sample(args, stage, catalog, encode, directory=DIRECTORY, sample=SAMPLE,
                    asset_prefix=ASSET_PREFIX, frame_count=FRAME_COUNT)
    output = stage / "media" / DIRECTORY
    (output / "head-poses.csv").write_bytes(args.poses.read_bytes())
    save(output / "provenance.json", {
        "source": "Procedurally rendered 3D room with a synchronized 64 mm stereo rig",
        "master_sha256": digest(args.source),
        "poses_sha256": digest(output / "head-poses.csv"),
        "pixel_layout": "3840x2160 half-width side-by-side, left eye first",
        "fps": FPS,
        "frames": FRAME_COUNT,
        "encoder": subprocess.check_output([args.ffmpeg, "-version"], text=True).splitlines()[0],
    })


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Packed SBS master from render_head_motion.py")
    parser.add_argument("poses", type=Path, help="One recorded virtual camera pose per source frame")
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--ffprobe", default="ffprobe")
    rebuild(parser.parse_args(), build=build_files)


if __name__ == "__main__":
    main()
