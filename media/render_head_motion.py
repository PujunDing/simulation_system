"""Render a repeatable six-axis stereo head-motion clip from an original 3D scene.

Requires NumPy, Pillow and FFmpeg. The only output is written under the project's
build/head-motion directory by default. Pixel coordinates use half-width SBS.
"""
import argparse
import csv
from concurrent.futures import ThreadPoolExecutor
from itertools import pairwise
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
FPS = 30
FRAMES = 120
IPD_M = 0.064
EYE_WIDTH, HEIGHT = 1920, 2160
VERTICAL_FOV = 62


def pose(time):
    """Return xyz metres, then yaw/pitch/roll degrees from one shared head pose."""
    keyframes = [
        (0.00, (-.16, 1.65, 1.38, -12, -3, 0)),
        (0.60, (-.15, 1.65, 1.41, -10, -3, 0)),
        (1.29, ( .11, 1.72, 1.52,  70,  9, 5)),
        (1.67, ( .13, 1.70, 1.54,  67,  7, 4)),
        (2.45, (-.22, 1.60, 1.38, -66,-12,-5)),
        (2.78, (-.22, 1.60, 1.36, -64,-11,-3)),
        (3.45, ( .02, 1.66, 1.46,   9, -4, 0)),
        (4.00, ( .03, 1.65, 1.46,  12, -4, 0)),
    ]
    for (start, first), (stop, last) in pairwise(keyframes):
        if time <= stop:
            motion = (time - start) / (stop - start)
            weight = motion**3 * (10 + motion * (-15 + 6*motion))
            return tuple(a + (b-a)*weight for a, b in zip(first, last))
    return keyframes[-1][1]


def surface_texture(rng, color, kind, size=1024):
    """Bake a material texture in world coordinates, shared by both eyes and all frames."""
    yy, xx = np.ogrid[:size, :size]
    noise = rng.normal(0, 1.8, (size, size)).astype(np.float32)
    lighting = 5*np.cos(3.7*xx/size) + 7*np.sin(3.2*yy/size)
    if kind == "floor":
        grout = ((yy + 73*(xx//128)) % 237 < 2) | (xx % 128 < 2)
        grain = np.sin(xx*.43 + np.sin(yy*.022)*1.2) * 6 + np.sin(xx*.19 + yy*.003)*4
        shading = rng.normal(0, 5, size//128+1)[xx//128]
        lighting = lighting + grain + shading - 24*grout
    elif kind == "brick":
        row = yy//64
        col = ((xx + 79*(row % 2))//157) % 8
        mortar = (yy%64 < 3) | ((xx + 79*(row % 2))%157 < 3)
        shade = rng.normal(0, 10, (size//64 + 1, 8))[row, col]
        lighting = lighting + np.where(mortar, -34, shade)
    elif kind == "ceiling":
        lighting = lighting - 14*((xx % 171 < 2) | (yy % 256 < 2))
    elif kind == "oak":
        lighting = lighting + 9*np.sin(yy*.23 + 1.8*np.sin(xx*.017)) + 5*np.cos(yy*.11)
    elif kind == "slate":
        lighting = lighting + 3*np.sin(yy*.26) - 14*(yy%179 < 2)
    image = np.clip(np.asarray(color)[None, None, :] + (lighting + noise)[..., None], 0, 255)
    return Image.fromarray(image.astype(np.uint8), "RGB")


def wall_art(seed, palette):
    """Paint an original abstract relief in the display's own texture coordinates."""
    rng = np.random.default_rng(seed)
    art = surface_texture(rng, palette[0], "plaster")
    draw = ImageDraw.Draw(art)
    for _ in range(90):
        x, y = rng.integers(20, 1004, 2)
        width, height = rng.integers(20, 240, 2)
        color = palette[rng.integers(1, len(palette))]
        if rng.random() < .3:
            draw.ellipse((x-width, y-height, x+width, y+height), outline=color, width=int(rng.integers(1, 9)))
        else:
            draw.polygon(((x-width, y), (x, y+height), (x+width, y-height)), fill=color)
    for y in range(0, 1024, 4):
        draw.line((0, y, 1024, y), fill=palette[0])
    draw.rectangle((1, 1, 1022, 1022), outline="#302e2d", width=19)
    return art


class Face:
    def __init__(self, origin, horizontal, vertical, texture):
        self.origin = np.asarray(origin, dtype=np.float64)
        self.horizontal = np.asarray(horizontal, dtype=np.float64)
        self.vertical = np.asarray(vertical, dtype=np.float64)
        u, v, p = self.horizontal, self.vertical, self.origin
        self.normal = np.cross(u, v)
        self.center = p + (u+v)*.5
        self.vertices = (p, p+u, p+u+v, p+v)
        self.uv = np.vstack((u / np.dot(u,u), v / np.dot(v,v)))
        self.texture = texture


def room():
    rng = np.random.default_rng(81409)
    ivory = surface_texture(rng, (204, 199, 185), "plaster")
    brick = surface_texture(rng, (152, 107, 98), "brick")
    rear = surface_texture(rng, (148, 160, 157), "plaster")
    floor = surface_texture(rng, (150, 113, 77), "floor")
    ceiling = surface_texture(rng, (160, 166, 173), "ceiling")
    oak = surface_texture(rng, (145, 104, 65), "oak")
    slate = surface_texture(rng, (64, 79, 83), "slate")
    white = surface_texture(rng, (209, 215, 208), "plaster")
    steel = surface_texture(rng, (38, 45, 48), "slate")
    lights = surface_texture(rng, (240, 228, 199), "plaster")
    boundary = [
        Face((-5, 3.6, 9), (10, 0, 0), (0, -3.6, 0), rear),
        Face((-5, 3.6, -3), (0, 0, 12), (0, -3.6, 0), brick),
        Face((5, 3.6, 9), (0, 0, -12), (0, -3.6, 0), ivory),
        Face((5, 3.6, -3), (-10, 0, 0), (0, -3.6, 0), rear),
        Face((-5, 0, 9), (10, 0, 0), (0, 0, -12), floor),
        Face((-5, 3.6, -3), (10, 0, 0), (0, 0, 12), ceiling),
    ]
    details = []
    furniture = []

    def box(x, y, z, dx, dy, dz, material, top=None):
        faces = [
            Face((x, y+dy, z), (dx, 0, 0), (0, -dy, 0), material),
            Face((x+dx, y+dy, z+dz), (-dx, 0, 0), (0, -dy, 0), material),
            Face((x, y+dy, z+dz), (0, 0, -dz), (0, -dy, 0), material),
            Face((x+dx, y+dy, z), (0, 0, dz), (0, -dy, 0), material),
            Face((x, y+dy, z+dz), (dx, 0, 0), (0, 0, -dz), top or material),
            Face((x, y, z), (dx, 0, 0), (0, 0, dz), material),
        ]
        furniture.extend(faces)

    palettes = [
        ((213, 183, 156), "#a4524d", "#d6a96c", "#62566b", "#2d3f4b", "#d7d1bb"),
        ((185, 200, 183), "#335452", "#cf9d72", "#70978d", "#445674", "#e3d4b4"),
        ((213, 201, 187), "#743836", "#b2644b", "#e0a074", "#474450", "#c6a28d"),
        ((190, 198, 202), "#af9b87", "#71585b", "#5b7885", "#dfd5bd", "#384652"),
    ]
    for i, z in enumerate((.3, 2.5, 4.7, 6.9)):
        artwork = wall_art(11+i, palettes[i])
        details.append(Face((-4.992, 2.65, z), (0, 0, 1.49), (0, -1.49, 0), artwork))
        artwork = wall_art(26+i, palettes[(i+1)%4])
        details.append(Face((4.992, 2.85, z+1.5), (0, 0, -1.5), (0, -1.62, 0), artwork))
        # Wall labels and ceiling light panels are fixed geometry with their own depth.
        details.append(Face((-4.989, 1.17, z+1.57), (0, 0, .19), (0, -.15, 0), white))
        details.append(Face((4.989, 1.26, z-.24), (0, 0, .17), (0, -.14, 0), slate))
        for x in (-3.4, -.45, 2.6):
            details.append(Face((x, 3.594, z), (.86, 0, 0), (0, 0, .18), lights))
    for i, x in enumerate((-4.4, -2.65, -.9, .8, 2.55)):
        details.append(Face((x, 2.92, 8.992), (1.42, 0, 0), (0, -1.62, 0), wall_art(40+i, palettes[i%4])))
    for x, z in ((-2.5, 3.2), (1.55, 4.25), (-1, 6.6)):
        box(x, .36, z, 1.34, .14, .50, oak)
        box(x+.09, 0, z+.04, .15, .36, .42, steel)
        box(x+1.1, 0, z+.04, .15, .36, .42, steel)
    for x, z, k in ((-1.74, 2.16, 0), (1.83, 2.92, 1), (.33, 5.37, 2)):
        box(x, 0, z, .52, 1.04, .48, slate, white)
        offset = .04 * k
        box(x+.10, 1.04, z+.06, .29, .34, .29, oak, white)
        box(x+.14-offset, 1.38, z+.10, .20, .23, .20, white, lights)
        box(x+.19, 1.61, z+.13, .09, .10, .10, slate, white)
    return boundary, details, furniture


def clipped_polygon(points, near=.06):
    result = []
    for first, last in zip(points, points[1:] + points[:1]):
        if first[2] >= near:
            result.append(first)
        if (first[2] >= near) != (last[2] >= near):
            result.append(first+(last-first)*(near-first[2])/(last[2]-first[2]))
    return result


def render_eye(scene, center, axes, size):
    right, up, forward = axes
    width, height = size
    focal_y = .5*height / np.tan(np.deg2rad(VERTICAL_FOV/2))
    focal_x = .5*focal_y
    canvas = Image.new("RGB", size, "#a2a19b")
    boundary, details, furniture = scene
    visible = (face for face in furniture if np.dot(face.normal, center-face.origin) > 0)
    faces = [*boundary, *details, *sorted(visible, key=lambda face: -np.dot(face.center-center, forward))]
    for face in faces:
        camera_points = [(axes @ (vertex-center)) for vertex in face.vertices]
        clip = clipped_polygon(camera_points)
        if len(clip) < 3:
            continue
        projected = [(width/2+focal_x*x/z, height/2-focal_y*y/z) for x, y, z in clip]
        x0 = max(0, int(np.floor(min(x for x, y in projected))))
        y0 = max(0, int(np.floor(min(y for x, y in projected))))
        x1 = min(width, int(np.ceil(max(x for x, y in projected))))
        y1 = min(height, int(np.ceil(max(y for x, y in projected))))
        if x0 >= x1 or y0 >= y1:
            continue
        # Map an output ray to the texture by intersecting its world plane. The
        # same world point maps to the same texel in both eyes and every frame.
        origin_ray = forward + right*((x0-width/2)/focal_x) + up*((height/2-y0)/focal_y)
        rays = np.stack((right / focal_x, -up / focal_y, origin_ray), axis=1)
        denominator = face.normal @ rays
        scale = denominator[-1]
        if abs(scale) < 1e-10:
            scale = 1e-10
        distance = np.dot(face.normal, face.origin-center)
        offset = face.uv @ (center-face.origin)
        numerator = (offset[:,None]*denominator + distance*(face.uv @ rays)) / scale
        numerator *= np.asarray(face.texture.size)[:,None]
        warp = (*numerator[0], *numerator[1], *(denominator[:2] / scale))
        patch = face.texture.transform((x1-x0, y1-y0), Image.Transform.PERSPECTIVE, warp, Image.Resampling.BILINEAR)
        mask = Image.new("L", patch.size)
        ImageDraw.Draw(mask).polygon([(x-x0, y-y0) for x,y in projected], fill=255)
        canvas.paste(patch, (x0,y0), mask)
    return canvas


def camera(yaw, pitch, roll):
    yaw, pitch, roll = np.deg2rad((yaw, pitch, roll))
    forward = np.array([np.sin(yaw)*np.cos(pitch), np.sin(pitch), np.cos(yaw)*np.cos(pitch)])
    horizontal = np.array([np.cos(yaw), 0, -np.sin(yaw)])
    vertical = np.cross(forward, horizontal)
    right = np.cos(roll)*horizontal + np.sin(roll)*vertical
    up = np.cross(forward, right)
    return np.stack((right, up, forward))


def render_frame(scene, head, pool, size):
    center = np.asarray(head[:3])
    axes = camera(*head[3:])
    baseline = .5*IPD_M*axes[0]
    eyes = [pool.submit(render_eye, scene, center+shift*baseline, axes, size) for shift in (-1, 1)]
    output = Image.new("RGB", (size[0]*2, size[1]))
    for eye, value in enumerate(eyes):
        output.paste(value.result(), (eye*size[0], 0))
    return output


def render(ffmpeg, output, frames):
    output.mkdir(exist_ok=True, parents=True)
    source = output/"head-motion-source.mp4"
    pending = output/"head-motion-source.part.mp4"
    poses = [pose(i/FPS) for i in range(frames)]
    scene = room()
    ffmpeg_args = [ffmpeg, "-nostdin", "-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo",
                   "-pixel_format", "rgb24", "-video_size", f"{EYE_WIDTH*2}x{HEIGHT}", "-framerate", str(FPS),
                   "-i", "pipe:", "-an", "-vf", "setsar=1", "-c:v", "libx264",
                   "-preset", "ultrafast", "-qp", "0", "-g", "15", "-threads", "5",
                   "-pix_fmt", "yuv420p", "-video_track_timescale", "90000", str(pending)]
    with subprocess.Popen(ffmpeg_args, stdin=subprocess.PIPE, cwd=output) as process:
        with ThreadPoolExecutor(max_workers=2) as eyes:
            for i, head in enumerate(poses):
                process.stdin.write(render_frame(scene, head, eyes, (EYE_WIDTH, HEIGHT)).tobytes())
                if i in (0, 39, 74, frames-1):
                    print(f"Rendered frame {i+1}/{frames}", flush=True)
        process.stdin.close()
        if process.wait():
            raise RuntimeError("FFmpeg could not write the SBS master")
    pending.replace(source)
    with (output/"head-poses.csv").open("w", newline="", encoding="ascii") as csv_file:
        writer = csv.writer(csv_file)
        writer.writerow(("frame", "time_s", "x_m", "y_m", "z_m", "yaw_deg", "pitch_deg", "roll_deg",
                         "interocular_distance_m", "vertical_fov_deg"))
        for i, head in enumerate(poses):
            writer.writerow((i, format(i/FPS, ".9f"), *(format(v, ".9f") for v in head), IPD_M, VERTICAL_FOV))
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--out", type=Path, default=ROOT/"build/head-motion")
    parser.add_argument("--preview", action="store_true", help="Generate low-resolution pose stills only")
    args = parser.parse_args()
    output = args.out.resolve()
    if args.preview:
        output.mkdir(exist_ok=True, parents=True)
        scene = room()
        with ThreadPoolExecutor(max_workers=2) as eyes:
            for i in (0, 25, 39, 60, 74, 110):
                render_frame(scene, pose(i/FPS), eyes, (480, 540)).save(output/f"pose-{i:03}.jpg", quality=92)
    else:
        print(render(args.ffmpeg, output, FRAMES))


if __name__ == "__main__":
    main()
