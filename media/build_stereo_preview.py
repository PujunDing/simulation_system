"""Offline stereo preview of the archived Longdress points; these illustrations never size a packet."""
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from runner.store import file_ref, read_json, sha256, write_json


def render(points, eye_x):
    size = (384, 432)
    scale = 2
    w, h = (n*scale for n in size)
    focal = 450*scale

    def project(x,y,z):
        depth = 3.0-z
        return (w/2 + focal*((x-eye_x)/depth+eye_x/3.0),
                h*.46 - focal*(y-1.)/depth)

    image = Image.new("RGB",(w,h),(228,230,226))
    brush = ImageDraw.Draw(image)

    def polygon(vertices, color):
        brush.polygon([project(*p) for p in vertices],fill=color)

    polygon([(-6,0,-2),(6,0,-2),(6,0,2.7),(-6,0,2.7)],(191,185,175))
    for x in np.arange(-5,5,.65):
        brush.line([project(x,0,-2),project(x,0,2.55)],fill=(169,165,158),width=scale)
    for z in np.arange(-1.8,2.6,.65):
        brush.line([project(-5,0,z),project(5,0,z)],fill=(173,169,161),width=scale)
    polygon([(-1.6,.75,-1.9),(-.65,.75,-1.9),(-.65,1.55,-1.9),(-1.6,1.55,-1.9)],(136,127,113))
    polygon([(-1.55,.8,-1.89),(-.7,.8,-1.89),(-.7,1.5,-1.89),(-1.55,1.5,-1.89)],(157,180,176))
    polygon([(.66,0,-.7),(1.06,0,-.7),(1.06,.53,-.7),(.66,.53,-.7)],(169,157,140))
    polygon([(.66,.53,-.7),(1.06,.53,-.7),(1.06,.53,-1.05),(.66,.53,-1.05)],(200,188,169))
    polygon([(.66,0,-.7),(.66,.53,-.7),(.66,.53,-1.05),(.66,0,-1.05)],(149,140,129))
    # The same world and two parallel pinhole cameras. Off-axis shift fixes the convergence plane.
    for x,y,z,r,g,b,_ in points[np.argsort(points[:,2])]:
        px,py=project((x-275)*.0017,(y-7)*.0017,(z-165)*.0017)
        rad=1.75*scale
        brush.ellipse((px-rad,py-rad,px+rad,py+rad), fill=(int(r),int(g),int(b)))
    return image.resize(size,Image.Resampling.LANCZOS)


def main():
    dest=ROOT/"media/stereo-preview"
    dest.mkdir(exist_ok=True)
    cloud=ROOT/"configs/vobree/preview-points.json"
    cloud_frames=read_json(cloud)["frames"]
    catalog_path=ROOT/"media/preview-catalog.json"
    catalog=read_json(catalog_path) if catalog_path.is_file() else {}
    catalog[sha256(ROOT/"configs/vobree/media.json")]={"preview_points":file_ref(cloud,ROOT)}
    renders=[]
    for i,frame in enumerate(cloud_frames):
        entry={"source_frame_id":i, "illustration_cloud_frame_id":frame["source_frame_id"]}
        points=np.array(frame["points"])
        for eye,x in (("left",-.032),("right",.032)):
            path=dest/f"{i}-{eye}.png"
            render(points,x).save(path)
            entry[eye]=file_ref(path,dest)
        renders.append(entry)
    for codec in ("h264","h265"):
        path=ROOT/f"configs/webrtc/au-{codec}.json"
        manifest=read_json(path)
        if [f["source_frame_id"] for f in manifest["frames"]] != [e["source_frame_id"] for e in renders]:
            raise ValueError("未定义展示素材与 AU 的对应关系")
        index=dest/f"{codec}.json"
        write_json(index,dict(provenance="illustrative_stereo_render",asset_id=manifest["asset_id"],
                             interocular_distance_m=.064,source_sample_sha256=sha256(cloud),frames=renders))
        catalog[sha256(path)]={"stereo_preview":file_ref(index,ROOT)}
    write_json(ROOT/"media/preview-catalog.json",catalog)


if __name__=="__main__":
    main()
