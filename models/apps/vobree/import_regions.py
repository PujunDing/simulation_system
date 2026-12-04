"""Recompute the frozen per-block point counts and preview rasters from actual Octree packs.

Run in the original Octree Python environment (NumPy, Pillow, native codec DLL).
Reading the archived renderer and codec keeps the camera and independent block formats aligned.
"""
import hashlib
import json
import os
from pathlib import Path
import struct
import sys

ROOT=Path(__file__).resolve().parents[3]
CONFIG=ROOT/"configs/vobree"
PAPER=ROOT.parent/"VoBREE"
sys.dont_write_bytecode=True
os.environ["MPLCONFIGDIR"]=str(ROOT/"build/vobree-mpl")
sys.path[:0]=[str(PAPER/"VoBREE_动机实验迁移包_20261114/project"),str(PAPER/"Stage2_实验一_源包评分与载荷分布")]
import numpy as np
from PIL import Image
from experiment import octree_codec
from plot_total_score_frequency import trial_cameras,score_view,HEAD_HEIGHT_FRACTION


def digest(data):
    return hashlib.sha256(data).hexdigest()


def locked_json_bytes(text, expected):
    # Recover the archived byte representation on either Windows or Unix.
    for newline in ("\n","\r\n"):
        data=text.replace("\n",newline).encode("utf8")
        if digest(data)==expected:
            return data
    raise ValueError("Reconstructed region counts or point samples differ from the frozen evidence")


def frame_points(frame):
    path=(ROOT/frame["pack"]["path"]).resolve()
    path.relative_to((ROOT/"media/longdress-pack").resolve())
    pack=path.read_bytes()
    assert digest(pack)==frame["pack"]["sha256"]
    xyz,rgb,gids=[],[],[]
    header=struct.Struct("<4sBBBBI")
    for pos,u in enumerate(frame["units"]):
        start=u["offset_bytes"]
        data=pack[start:start+u["length_bytes"]]
        assert digest(data)==u["sha256"]
        magic,cx,cy,cz,scale,length=header.unpack_from(data)
        assert magic==b"O1B1" and length==len(data)-header.size and [cx,cy,cz]==u["cell_xyz"]
        x,c,_=octree_codec.decode(data[header.size:])
        xyz.append((x//scale).astype(np.int32)+np.array([cx,cy,cz])*64)
        rgb.append(c);gids.append(np.full(len(x),pos))
    return np.concatenate(xyz),np.concatenate(rgb),np.concatenate(gids)


def main():
    media_path=CONFIG/"media.json"
    manifest=json.loads(media_path.read_text(encoding="utf8"))
    previews=CONFIG/"previews"
    previews.mkdir(exist_ok=True)
    frames=[]
    samples=[]
    renders=[]
    for f in manifest["frames"]:
        fid=f["source_frame_id"]
        xyz,rgb,gids=frame_points(f)
        assert len(xyz)==572000
        # Deterministic per-group striding through native-decoded Octree order.
        # Every non-empty unit remains represented, including the smallest groups.
        points=[]
        for i,u in enumerate(f["units"]):
            indices=np.flatnonzero(gids==i)[::64]
            for xyz_i,rgb_i in zip(xyz[indices],rgb[indices]):
                points.append([*map(int,xyz_i),*map(int,rgb_i),u["unit_id"]])
        samples.append(dict(source_frame_id=fid,points=points))
        head=np.array([(u["cell_xyz"][1]+.5)*64 for u in f["units"]])>=xyz[:,1].max()-HEAD_HEIGHT_FRACTION*np.ptp(xyz[:,1])
        counts=None
        for name,camera in zip(("front","side"),trial_cameras()):
            view=score_view(xyz,rgb,camera,gids,head)
            image=view["image"]
            mask=image["mask"]
            colors=image["rgb"].copy()
            colors[~mask]=255
            lut=np.array([u["unit_id"]+1 for u in f["units"]],dtype=np.uint16)
            owners=np.zeros(mask.shape,dtype=np.uint8)
            assert lut.max()<256
            owners[mask]=lut[gids[image["ids"][mask]]]
            # Identical crop for RGB and IDs. A 1-pixel border leaves a background sample.
            ys,xs=np.nonzero(mask)
            area=np.s_[max(0,ys.min()-1):ys.max()+2,max(0,xs.min()-1):xs.max()+2]
            renders.append((previews/f"{fid}-{name}.png",Image.fromarray(colors[area])))
            renders.append((previews/f"{fid}-{name}-units.png",Image.fromarray(owners[area])))
            if name=="front": counts=view["visible_counts"]
        units=[dict(unit_id=u["unit_id"],critical_points=int(n) if h else 0,ordinary_points=0 if h else int(n))
               for u,n,h in zip(f["units"],counts,head)]
        frames.append(dict(source_frame_id=fid,units=units))
    catalog=json.loads((ROOT/"media/preview-catalog.json").read_bytes())
    expected_samples=catalog[digest(media_path.read_bytes())]["preview_points"]["sha256"]
    sample_text=json.dumps(dict(schema_version="1.0",source="Every 64th point within each independently decoded Octree group, starting at its first point; xyz in Longdress voxel coordinates, RGB uint8.",frames=samples),separators=(",",":"))+"\n"
    region_text=json.dumps(dict(schema_version="1.0",view="front_0deg",frames=frames),ensure_ascii=False,indent=2)+"\n"
    region_data=locked_json_bytes(region_text,manifest["region_map"]["sha256"])
    sample_data=locked_json_bytes(sample_text,expected_samples)
    for path,data in ((CONFIG/"regions.json",region_data),(CONFIG/"preview-points.json",sample_data)):
        if not path.is_file() or path.read_bytes()!=data:
            path.write_bytes(data)
    for path,image in renders:
        image.save(path)


if __name__=="__main__":
    main()
