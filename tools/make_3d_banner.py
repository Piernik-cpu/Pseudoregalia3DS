#!/usr/bin/env python3
"""100% clean-room animated 3D Home Menu banner, original SMDH icon, and jingle.

Zero reads from `extracted/` or any copyrighted Steam asset. Generates:
  - build/banner.glb         (procedural glTF 2.0 scene, rigid TRS animations only)
  - build/banner.cgfx        (compiled via pinned skyfloogle/pycgfx, < 256 KB)
  - build/banner_preview.png (software render from HOME Menu camera angle)
  - build/banner.wav         (synthesized 2.8s mono 22050 Hz PCM16 arpeggio chime)
  - build/icon.png           (original 48x48 royal-purple/gold crystal & key icon)
  - build/icon.bin           (SMDH packaged via bannertool)
  - build/banner.bin         (BNR packaged via bannertool)
"""

from __future__ import annotations

import math
import shutil
import struct
import subprocess
import sys
import wave
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

REPO_ROOT = Path(__file__).resolve().parent.parent
BUILD_DIR = REPO_ROOT / "build"
PYCGFX_DIR = BUILD_DIR / "third_party/pycgfx"

SERIF_FONT_CANDIDATES = [
    "/usr/share/fonts/google-crosextra-caladea-fonts/Caladea-Bold.ttf",
    "/usr/share/fonts/liberation-serif/LiberationSerif-Bold.ttf",
    "/usr/share/fonts/liberation/LiberationSerif-Bold.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSerif-Bold.ttf",
    "/usr/share/fonts/truetype/liberation2/LiberationSerif-Bold.ttf",
    "/usr/share/fonts/dejavu-serif-fonts/DejaVuSerif-Bold.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSerif-Bold.ttf",
    "/usr/share/fonts/truetype/freefont/FreeSerifBold.ttf",
    "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
]


def load_serif_font(px_size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    for p in SERIF_FONT_CANDIDATES:
        if Path(p).is_file():
            return ImageFont.truetype(p, px_size)
    return ImageFont.load_default()


# ---------------------------------------------------------------------------
# Procedural mesh helpers (all CCW triangles, flat or smooth vertex normals)
# ---------------------------------------------------------------------------

class MeshData:
    def __init__(self, name: str):
        self.name = name
        self.positions: list[tuple[float, float, float]] = []
        self.normals: list[tuple[float, float, float]] = []
        self.uvs: list[tuple[float, float]] = []
        self.indices: list[int] = []

    def add_tri(self, p0, p1, p2, uv0=(0.5, 0.5), uv1=(0.5, 0.5), uv2=(0.5, 0.5)):
        e1 = (p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2])
        e2 = (p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2])
        nx = e1[1] * e2[2] - e1[2] * e2[1]
        ny = e1[2] * e2[0] - e1[0] * e2[2]
        nz = e1[0] * e2[1] - e1[1] * e2[0]
        ln = math.sqrt(nx * nx + ny * ny + nz * nz)
        n = (nx / ln, ny / ln, nz / ln) if ln > 1e-8 else (0.0, 0.0, 1.0)
        base = len(self.positions)
        self.positions.extend([p0, p1, p2])
        self.normals.extend([n, n, n])
        self.uvs.extend([uv0, uv1, uv2])
        self.indices.extend([base, base + 1, base + 2])

    def add_quad(self, p0, p1, p2, p3, uv0=(0.0, 1.0), uv1=(1.0, 1.0), uv2=(1.0, 0.0), uv3=(0.0, 0.0)):
        self.add_tri(p0, p1, p2, uv0, uv1, uv2)
        self.add_tri(p0, p2, p3, uv0, uv2, uv3)


def make_faceted_crystal(name: str, radius: float, half_h: float, sides: int = 8) -> MeshData:
    m = MeshData(name)
    top = (0.0, half_h, 0.0)
    bot = (0.0, -half_h, 0.0)
    upper_r = radius * 0.72
    mid_r = radius
    upper_y = half_h * 0.42
    lower_y = -half_h * 0.42
    for i in range(sides):
        a0 = 2.0 * math.pi * i / sides
        a1 = 2.0 * math.pi * (i + 1) / sides
        u0 = i / sides
        u1 = (i + 1) / sides
        p0u = (math.cos(a0) * upper_r, upper_y, math.sin(a0) * upper_r)
        p1u = (math.cos(a1) * upper_r, upper_y, math.sin(a1) * upper_r)
        p0m = (math.cos(a0) * mid_r, 0.0, math.sin(a0) * mid_r)
        p1m = (math.cos(a1) * mid_r, 0.0, math.sin(a1) * mid_r)
        p0l = (math.cos(a0) * upper_r, lower_y, math.sin(a0) * upper_r)
        p1l = (math.cos(a1) * upper_r, lower_y, math.sin(a1) * upper_r)
        m.add_tri(top, p1u, p0u, (0.5, 0.05), (u1, 0.25), (u0, 0.25))
        m.add_quad(p0u, p1u, p1m, p0m, (u0, 0.25), (u1, 0.25), (u1, 0.5), (u0, 0.5))
        m.add_quad(p0m, p1m, p1l, p0l, (u0, 0.5), (u1, 0.5), (u1, 0.75), (u0, 0.75))
        m.add_tri(bot, p0l, p1l, (0.5, 0.95), (u0, 0.75), (u1, 0.75))
    return m


def make_gothic_arch(name: str, radius: float, tube_r: float, segs: int = 24, sides: int = 6) -> MeshData:
    """Symmetric ornate Gothic crescent arch framing the floating crystal."""
    m = MeshData(name)
    pts: list[tuple[float, float, float]] = []
    for i in range(segs + 1):
        t = i / segs
        # Symmetric horseshoe/pointed Gothic arch centered cleanly at X=0
        ang = -math.pi * 0.78 + t * (math.pi * 1.56)
        crest = math.pow(max(0.0, math.cos(ang * 0.5)), 4.0) * 1.35
        cx = math.sin(ang) * radius * 1.04
        cy = math.cos(ang) * radius * 1.02 + crest - 0.6
        pts.append((cx, cy, 0.0))

    rings: list[list[tuple[float, float, float]]] = []
    for i in range(len(pts)):
        p_prev = pts[max(0, i - 1)]
        p_next = pts[min(len(pts) - 1, i + 1)]
        tx, ty, tz = p_next[0] - p_prev[0], p_next[1] - p_prev[1], p_next[2] - p_prev[2]
        tl = math.sqrt(tx * tx + ty * ty + tz * tz) or 1.0
        tx, ty, tz = tx / tl, ty / tl, tz / tl
        # In-plane normal perpendicular to tangent
        nx, ny, nz = -ty, tx, 0.0
        bx, by, bz = 0.0, 0.0, 1.0
        taper = 0.55 + 0.55 * math.sin((i / segs) * math.pi)
        tr = tube_r * taper
        ring = []
        for s in range(sides):
            phi = 2.0 * math.pi * s / sides
            cp, sp = math.cos(phi), math.sin(phi)
            ring.append((
                pts[i][0] + (nx * cp + bx * sp) * tr,
                pts[i][1] + (ny * cp + by * sp) * tr,
                pts[i][2] + (nz * cp + bz * sp) * tr * 0.85,
            ))
        rings.append(ring)

    for i in range(segs):
        u0 = i / segs
        u1 = (i + 1) / segs
        for s in range(sides):
            sn = (s + 1) % sides
            v0 = s / sides
            v1 = (s + 1) / sides
            m.add_quad(
                rings[i][s], rings[i + 1][s], rings[i + 1][sn], rings[i][sn],
                (u0, v0), (u1, v0), (u1, v1), (u0, v1),
            )
    return m


def make_beveled_plaque(name: str, w: float, h: float, d: float) -> MeshData:
    """Thin 3D slab with front UV-mapped title face and clean back/side bevel."""
    m = MeshData(name)
    hw, hh, hd = w * 0.5, h * 0.5, d * 0.5
    # Front (+Z) face
    m.add_quad((-hw, -hh, hd), (hw, -hh, hd), (hw, hh, hd), (-hw, hh, hd),
               (0.0, 1.0), (1.0, 1.0), (1.0, 0.0), (0.0, 0.0))
    # Back (-Z) solid border sample
    m.add_quad((hw, -hh, -hd), (-hw, -hh, -hd), (-hw, hh, -hd), (hw, hh, -hd),
               (0.02, 0.02), (0.04, 0.02), (0.04, 0.04), (0.02, 0.04))
    # Edges sampled from gold rim pixel (0.01, 0.5)
    g = (0.01, 0.5)
    m.add_quad((-hw, hh, hd), (hw, hh, hd), (hw, hh, -hd), (-hw, hh, -hd), g, g, g, g)
    m.add_quad((-hw, -hh, -hd), (hw, -hh, -hd), (hw, -hh, hd), (-hw, -hh, hd), g, g, g, g)
    m.add_quad((hw, -hh, hd), (hw, -hh, -hd), (hw, hh, -hd), (hw, hh, hd), g, g, g, g)
    m.add_quad((-hw, -hh, -hd), (-hw, -hh, hd), (-hw, hh, hd), (-hw, hh, -hd), g, g, g, g)
    return m


def make_octahedron(name: str, r: float, h: float) -> MeshData:
    m = MeshData(name)
    top = (0.0, h, 0.0)
    bot = (0.0, -h, 0.0)
    ring = [(r, 0.0, 0.0), (0.0, 0.0, -r), (-r, 0.0, 0.0), (0.0, 0.0, r)]
    for i in range(4):
        p0 = ring[i]
        p1 = ring[(i + 1) % 4]
        m.add_tri(top, p0, p1, (0.5, 0.1), (0.2, 0.5), (0.8, 0.5))
        m.add_tri(bot, p1, p0, (0.5, 0.9), (0.8, 0.5), (0.2, 0.5))
    return m


# ---------------------------------------------------------------------------
# Clean-room textures (small power-of-2 PNGs packed into GLB)
# ---------------------------------------------------------------------------

def make_plaque_texture() -> Image.Image:
    w, h = 256, 128
    img = Image.new("RGBA", (w, h), (22, 14, 38, 255))
    d = ImageDraw.Draw(img)
    for y in range(h):
        t = y / (h - 1)
        r = int(28 + 26 * (1.0 - abs(t - 0.5) * 1.8))
        g = int(16 + 14 * (1.0 - abs(t - 0.5) * 1.8))
        b = int(48 + 38 * (1.0 - t * 0.5))
        d.line([(0, y), (w - 1, y)], fill=(r, g, b, 255))

    # Crisp ornate double gold filigree border
    gold = (224, 184, 92, 255)
    gold_hi = (252, 228, 152, 255)
    d.rectangle([0, 0, w - 1, h - 1], outline=gold, width=4)
    d.rectangle([7, 7, w - 8, h - 8], outline=(168, 124, 62, 255), width=2)
    for cx, cy in ((12, 12), (w - 13, 12), (12, h - 13), (w - 13, h - 13)):
        d.polygon([(cx, cy - 5), (cx + 5, cy), (cx, cy + 5), (cx - 5, cy)], fill=gold_hi)

    f_title = load_serif_font(34)
    f_sub = load_serif_font(18)

    t1 = "Pseudoregalia"
    bb1 = d.textbbox((0, 0), t1, font=f_title)
    x1 = (w - (bb1[2] - bb1[0])) // 2 - bb1[0]
    y1 = 28 - bb1[1]
    d.text((x1 + 2, y1 + 2), t1, font=f_title, fill=(8, 4, 16, 230))
    d.text((x1, y1), t1, font=f_title, fill=gold_hi)

    # Subtle divider rule with center diamond
    d.line([(46, 76), (w - 46, 76)], fill=gold, width=2)
    d.polygon([(w // 2, 71), (w // 2 + 6, 76), (w // 2, 81), (w // 2 - 6, 76)], fill=(96, 236, 204, 255))

    t2 = "3DS"
    bb2 = d.textbbox((0, 0), t2, font=f_sub)
    x2 = (w - (bb2[2] - bb2[0])) // 2 - bb2[0]
    y2 = 88 - bb2[1]
    d.text((x2 + 1, y2 + 1), t2, font=f_sub, fill=(8, 4, 16, 230))
    d.text((x2, y2), t2, font=f_sub, fill=(134, 244, 214, 255))
    return img


def make_crystal_texture() -> Image.Image:
    w, h = 64, 64
    img = Image.new("RGBA", (w, h), (64, 224, 192, 255))
    d = ImageDraw.Draw(img)
    for y in range(h):
        t = y / (h - 1)
        # Shimmering emerald-aqua to deep teal-indigo gradient
        r = int(170 * (1 - t) + 32 * t)
        g = int(252 * (1 - t) + 178 * t)
        b = int(228 * (1 - t) + 196 * t)
        d.line([(0, y), (w - 1, y)], fill=(r, g, b, 255))
    for i in range(0, w, 8):
        d.line([(i, 0), (i, h - 1)], fill=(215, 255, 242, 72), width=1)
    return img


def make_gold_texture() -> Image.Image:
    w, h = 64, 64
    img = Image.new("RGBA", (w, h), (226, 184, 88, 255))
    d = ImageDraw.Draw(img)
    for y in range(h):
        t = y / (h - 1)
        sh = 0.78 + 0.22 * math.cos(t * 2.0 * math.pi)
        r = min(255, int(250 * sh))
        g = min(255, int(206 * sh))
        b = min(255, int(102 * sh))
        d.line([(0, y), (w - 1, y)], fill=(r, g, b, 255))
    return img


def make_mote_texture(rgb_hi, rgb_lo) -> Image.Image:
    w, h = 32, 32
    img = Image.new("RGBA", (w, h), (*rgb_hi, 255))
    d = ImageDraw.Draw(img)
    for y in range(h):
        t = y / (h - 1)
        r = int(rgb_hi[0] * (1 - t) + rgb_lo[0] * t)
        g = int(rgb_hi[1] * (1 - t) + rgb_lo[1] * t)
        b = int(rgb_hi[2] * (1 - t) + rgb_lo[2] * t)
        d.line([(0, y), (w - 1, y)], fill=(r, g, b, 255))
    return img


def img_to_png_bytes(img: Image.Image) -> bytes:
    from io import BytesIO
    bio = BytesIO()
    img.save(bio, format="PNG")
    return bio.getvalue()


def euler_y_to_quat(ang: float) -> tuple[float, float, float, float]:
    h = ang * 0.5
    return (0.0, math.sin(h), 0.0, math.cos(h))


def euler_z_to_quat(ang: float) -> tuple[float, float, float, float]:
    h = ang * 0.5
    return (0.0, 0.0, math.sin(h), math.cos(h))


# ---------------------------------------------------------------------------
# GLB builder (strictly rigid mesh-node TRS animations, zero skin/joints!)
# ---------------------------------------------------------------------------

def build_banner_glb(out_glb: Path) -> tuple[list[tuple[MeshData, list[float], tuple[float, float, float], Image.Image]], int]:
    import gltflib

    plaque_img = make_plaque_texture()
    crystal_img = make_crystal_texture()
    gold_img = make_gold_texture()
    mote_gold_img = make_mote_texture((255, 240, 178), (218, 168, 66))
    mote_aqua_img = make_mote_texture((184, 255, 236), (48, 200, 176))

    # Positioned for pycgfx banner-camera.gltf: cam at (0, 1, 44.786), yfov=30deg, aspect=5/3
    # At z=0 visible frustum is ~40 wide x 24 high centered around y=1.
    crystal = make_faceted_crystal("Crystal", radius=3.9, half_h=6.4, sides=8)
    arch = make_gothic_arch("Arch", radius=8.6, tube_r=0.92, segs=22, sides=6)
    plaque = make_beveled_plaque("TitlePlaque", w=18.2, h=8.6, d=0.7)
    mote_defs = [
        ("Mote0", (-12.2, 5.4, -3.5), 0.95, 1.45, 0.0, mote_gold_img),
        ("Mote1", (12.2, 5.0, 2.2),   0.85, 1.30, 1.1, mote_aqua_img),
        ("Mote2", (-12.2, -3.2, 3.0), 0.78, 1.20, 2.2, mote_aqua_img),
        ("Mote3", (12.2, -2.8, -2.8), 0.92, 1.40, 3.4, mote_gold_img),
        ("Mote4", (0.0, 10.6, -4.5),  0.76, 1.15, 4.5, mote_gold_img),
    ]
    mote_meshes = [(make_octahedron(n, r, h), pos, img) for n, pos, r, h, _ph, img in mote_defs]

    # Track total triangles
    all_meshes = [
        (crystal, [0.0, 4.3, -1.6], (0.0, 0.0, 0.0), crystal_img),
        (arch,    [0.0, 3.0, -3.2], (0.0, 0.0, 0.0), gold_img),
        (plaque,  [0.0, -3.9, 3.8], (0.0, 0.0, 0.0), plaque_img),
    ]
    for mm, pos, img in mote_meshes:
        all_meshes.append((mm, list(pos), (0.0, 0.0, 0.0), img))
    total_tris = sum(len(m.indices) // 3 for m, _, _, _ in all_meshes)
    assert total_tris <= 1500, f"Banner geometry exceeds 1500 tris: {total_tris}"

    blob = bytearray()
    buffer_views = []
    accessors = []

    def add_bytes(data: bytes, target: int | None = None) -> int:
        while len(blob) % 4 != 0:
            blob.append(0)
        offset = len(blob)
        blob.extend(data)
        bv = gltflib.BufferView(buffer=0, byteOffset=offset, byteLength=len(data), target=target)
        idx = len(buffer_views)
        buffer_views.append(bv)
        return idx

    def add_vec_accessor(vals, vtype: str, comp_type: int = 5126, target: int | None = 34962) -> int:
        if vtype == "SCALAR":
            if comp_type == 5123:
                raw = struct.pack(f"<{len(vals)}H", *vals)
            else:
                raw = struct.pack(f"<{len(vals)}f", *vals)
            mn = [min(vals)]
            mx = [max(vals)]
        elif vtype == "VEC2":
            flat = [c for v in vals for c in v]
            raw = struct.pack(f"<{len(flat)}f", *flat)
            mn = [min(v[i] for v in vals) for i in range(2)]
            mx = [max(v[i] for v in vals) for i in range(2)]
        elif vtype == "VEC3":
            flat = [c for v in vals for c in v]
            raw = struct.pack(f"<{len(flat)}f", *flat)
            mn = [min(v[i] for v in vals) for i in range(3)]
            mx = [max(v[i] for v in vals) for i in range(3)]
        elif vtype == "VEC4":
            flat = [c for v in vals for c in v]
            raw = struct.pack(f"<{len(flat)}f", *flat)
            mn = [min(v[i] for v in vals) for i in range(4)]
            mx = [max(v[i] for v in vals) for i in range(4)]
        else:
            raise ValueError(vtype)
        bv_idx = add_bytes(raw, target=target)
        acc = gltflib.Accessor(
            bufferView=bv_idx,
            componentType=comp_type,
            count=len(vals),
            type=vtype,
            min=mn,
            max=mx,
        )
        idx = len(accessors)
        accessors.append(acc)
        return idx

    images = []
    textures = []
    materials = []
    meshes = []
    nodes = []
    samplers = [gltflib.Sampler(magFilter=9729, minFilter=9729, wrapS=33071, wrapT=33071)]

    img_cache: dict[int, int] = {}

    def register_material(name: str, pil_img: Image.Image, roughness: float) -> int:
        key = id(pil_img)
        if key not in img_cache:
            png = img_to_png_bytes(pil_img)
            bv = add_bytes(png)
            img_idx = len(images)
            images.append(gltflib.Image(bufferView=bv, mimeType="image/png", name=f"{name}_img"))
            tex_idx = len(textures)
            textures.append(gltflib.Texture(sampler=0, source=img_idx, name=f"{name}_tex"))
            img_cache[key] = tex_idx
        tex_idx = img_cache[key]
        mat_idx = len(materials)
        materials.append(
            gltflib.Material(
                name=name,
                alphaMode="OPAQUE",
                doubleSided=False,
                pbrMetallicRoughness=gltflib.PBRMetallicRoughness(
                    baseColorTexture=gltflib.TextureInfo(index=tex_idx, texCoord=0),
                    baseColorFactor=[1.0, 1.0, 1.0, 1.0],
                    metallicFactor=0.0,
                    roughnessFactor=roughness,
                ),
            )
        )
        return mat_idx

    mat_crystal = register_material("MatCrystal", crystal_img, 0.25)
    mat_gold = register_material("MatGold", gold_img, 0.30)
    mat_plaque = register_material("MatPlaque", plaque_img, 0.55)
    mat_mote_gold = register_material("MatMoteGold", mote_gold_img, 0.25)
    mat_mote_aqua = register_material("MatMoteAqua", mote_aqua_img, 0.25)
    mat_list = [mat_crystal, mat_gold, mat_plaque, mat_mote_gold, mat_mote_aqua, mat_mote_aqua, mat_mote_gold, mat_mote_gold]

    for idx, (mdata, pos, _rot, _img) in enumerate(all_meshes):
        pos_acc = add_vec_accessor(mdata.positions, "VEC3", 5126, 34962)
        nrm_acc = add_vec_accessor(mdata.normals, "VEC3", 5126, 34962)
        uv_acc = add_vec_accessor(mdata.uvs, "VEC2", 5126, 34962)
        idx_acc = add_vec_accessor(mdata.indices, "SCALAR", 5123, 34963)
        mesh_idx = len(meshes)
        meshes.append(
            gltflib.Mesh(
                name=mdata.name,
                primitives=[
                    gltflib.Primitive(
                        attributes=gltflib.Attributes(POSITION=pos_acc, NORMAL=nrm_acc, TEXCOORD_0=uv_acc),
                        indices=idx_acc,
                        material=mat_list[idx],
                        mode=4,
                    )
                ],
            )
        )
        nodes.append(
            gltflib.Node(
                name=f"{mdata.name}_Node",
                mesh=mesh_idx,
                translation=pos,
            )
        )

    # Seamless 6.0-second rigid TRS animations (zero skinning/joints/weights!)
    duration = 6.0
    nkeys = 13  # 0.0, 0.5, ..., 6.0
    times = [duration * i / (nkeys - 1) for i in range(nkeys)]
    t_acc = add_vec_accessor(times, "SCALAR", 5126, None)

    anim_samplers = []
    anim_channels = []

    def add_anim(node_idx: int, path: str, values: list):
        vtype = "VEC4" if path == "rotation" else "VEC3"
        out_acc = add_vec_accessor(values, vtype, 5126, None)
        s_idx = len(anim_samplers)
        anim_samplers.append(gltflib.AnimationSampler(input=t_acc, output=out_acc, interpolation="LINEAR"))
        anim_channels.append(
            gltflib.Channel(sampler=s_idx, target=gltflib.Target(node=node_idx, path=path))
        )

    # Crystal: gentle hover + smooth full 360-degree Y rotation
    add_anim(0, "translation", [[0.0, 4.3 + 0.50 * math.sin(2.0 * math.pi * t / duration), -1.6] for t in times])
    add_anim(0, "rotation", [list(euler_y_to_quat(2.0 * math.pi * t / duration)) for t in times])

    # Gothic arch: subtle breathing hover + slight Z sway
    add_anim(1, "translation", [[0.0, 3.0 + 0.28 * math.sin(2.0 * math.pi * t / duration + 0.6), -3.2] for t in times])
    add_anim(1, "rotation", [list(euler_z_to_quat(0.04 * math.sin(2.0 * math.pi * t / duration))) for t in times])

    # Title plaque: crisp shallow float forward in Z for stereo pop
    add_anim(2, "translation", [[0.0, -3.9 + 0.26 * math.sin(2.0 * math.pi * t / duration + 1.2), 3.8] for t in times])

    # Ambient dream motes: bob + spin at staggered phases
    for mi, (_n, base_pos, _r, _h, phase, _img) in enumerate(mote_defs):
        ni = 3 + mi
        add_anim(ni, "translation", [
            [
                base_pos[0] + 0.45 * math.cos(2.0 * math.pi * t / duration + phase),
                base_pos[1] + 0.85 * math.sin(2.0 * math.pi * t / duration + phase),
                base_pos[2],
            ]
            for t in times
        ])
        add_anim(ni, "rotation", [list(euler_y_to_quat(2.0 * math.pi * t / duration + phase)) for t in times])

    model = gltflib.GLTFModel(
        asset=gltflib.Asset(version="2.0", generator="Pseudoregalia3DS clean-room make_3d_banner.py"),
        scene=0,
        scenes=[gltflib.Scene(name="BannerScene", nodes=list(range(len(nodes))))],
        nodes=nodes,
        meshes=meshes,
        materials=materials,
        textures=textures,
        images=images,
        samplers=samplers,
        accessors=accessors,
        bufferViews=buffer_views,
        buffers=[gltflib.Buffer(byteLength=len(blob))],
        animations=[gltflib.Animation(name="BannerLoop", samplers=anim_samplers, channels=anim_channels)],
    )
    gltf = gltflib.GLTF(model=model, resources=[gltflib.GLBResource(data=bytes(blob))])
    out_glb.parent.mkdir(parents=True, exist_ok=True)
    gltf.export_glb(str(out_glb))
    return all_meshes, total_tris


# ---------------------------------------------------------------------------
# Software preview renderer (matching pycgfx banner-camera.gltf)
# ---------------------------------------------------------------------------

def render_preview(all_meshes, out_png: Path) -> None:
    W, H = 400, 240
    img = Image.new("RGBA", (W, H), (22, 16, 36, 255))
    d = ImageDraw.Draw(img)
    for y in range(H):
        t = y / (H - 1)
        d.line([(0, y), (W - 1, y)], fill=(int(24 + 28 * t), int(18 + 18 * t), int(46 + 44 * t), 255))

    # banner-camera.gltf: cam=(0, 1, 44.786), yfov=0.523599 rad (30 deg), aspect=5/3
    cam = np.array([0.0, 1.0, 44.786], dtype=np.float64)
    fy = (H * 0.5) / math.tan(0.523599 * 0.5)
    fx = fy
    light = np.array([0.38, 0.65, 0.66], dtype=np.float64)
    light /= np.linalg.norm(light)

    tris = []
    for mdata, pos, _rot, tex_img in all_meshes:
        off = np.array(pos, dtype=np.float64)
        tex_arr = np.array(tex_img.convert("RGB"), dtype=np.float64)
        th, tw, _ = tex_arr.shape
        for ti in range(0, len(mdata.indices), 3):
            i0, i1, i2 = mdata.indices[ti], mdata.indices[ti + 1], mdata.indices[ti + 2]
            p0 = np.array(mdata.positions[i0]) + off
            p1 = np.array(mdata.positions[i1]) + off
            p2 = np.array(mdata.positions[i2]) + off
            n = np.array(mdata.normals[i0], dtype=np.float64)
            # Backface cull facing camera
            c = (p0 + p1 + p2) / 3.0
            view_v = cam - c
            if float(np.dot(n, view_v)) <= 0.0:
                continue
            pts2d = []
            depths = []
            for p in (p0, p1, p2):
                rel = p - cam
                z = -rel[2]
                if z < 1.0:
                    break
                sx = W * 0.5 + (rel[0] / z) * fx
                sy = H * 0.5 - (rel[1] / z) * fy
                pts2d.append((sx, sy))
                depths.append(z)
            if len(pts2d) != 3:
                continue
            if mdata.name == "TitlePlaque" and abs(n[2]) > 0.9:
                # Special clean blit for plaque front face below
                tris.append((float(np.mean(depths)), "plaque", pts2d, tex_img, n))
            else:
                uv_m = (
                    (mdata.uvs[i0][0] + mdata.uvs[i1][0] + mdata.uvs[i2][0]) / 3.0,
                    (mdata.uvs[i0][1] + mdata.uvs[i1][1] + mdata.uvs[i2][1]) / 3.0,
                )
                tx = max(0, min(tw - 1, int(uv_m[0] * (tw - 1))))
                ty = max(0, min(th - 1, int(uv_m[1] * (th - 1))))
                ndotl = max(0.0, float(np.dot(n, light)))
                shade = 0.42 + 0.68 * ndotl
                col = tuple(max(0, min(255, int(tex_arr[ty, tx, k] * shade))) for k in range(3))
                tris.append((float(np.mean(depths)), "tri", pts2d, col, n))

    tris.sort(key=lambda x: -x[0])
    plaque_drawn = False
    for _z, kind, pts, payload, _n in tris:
        if kind == "tri":
            d.polygon(pts, fill=(*payload, 255))
        elif kind == "plaque" and not plaque_drawn:
            plaque_drawn = True
            # Compute screen bbox of plaque front face and paste crisp texture
            xs = [p[0] for p in pts]
            ys = [p[1] for p in pts]
            # Find full quad from TitlePlaque mesh
            pm, ppos, _, pimg = all_meshes[2]
            corners = [
                (-9.1 + ppos[0], 4.3 + ppos[1], 0.35 + ppos[2]),
                (9.1 + ppos[0], -4.3 + ppos[1], 0.35 + ppos[2]),
            ]
            x0 = int(round(W * 0.5 + (corners[0][0] / (cam[2] - corners[0][2])) * fx))
            y0 = int(round(H * 0.5 - ((corners[0][1] - cam[1]) / (cam[2] - corners[0][2])) * fy))
            x1 = int(round(W * 0.5 + (corners[1][0] / (cam[2] - corners[1][2])) * fx))
            y1 = int(round(H * 0.5 - ((corners[1][1] - cam[1]) / (cam[2] - corners[1][2])) * fy))
            resized = pimg.resize((max(1, x1 - x0), max(1, y1 - y0)), Image.Resampling.LANCZOS)
            img.alpha_composite(resized, (x0, y0))
            d = ImageDraw.Draw(img)

    img.convert("RGB").save(out_png)


# ---------------------------------------------------------------------------
# Original synthesized 2.8s Gothic-fantasy celesta/harp/bell arpeggio chime
# ---------------------------------------------------------------------------

def make_original_jingle_wav(out_wav: Path) -> None:
    sr = 22050
    dur = 2.8
    n = int(round(sr * dur))
    t = np.arange(n, dtype=np.float64) / sr
    mix = np.zeros(n, dtype=np.float64)

    # Original D-Dorian / dream-castle arpeggio (D4, F4, A4, C5, E5, A5, D5)
    notes = [
        (0.00, 293.66, 0.24, 1.55),  # D4
        (0.18, 349.23, 0.21, 1.45),  # F4
        (0.36, 440.00, 0.22, 1.40),  # A4
        (0.54, 523.25, 0.21, 1.35),  # C5
        (0.74, 659.25, 0.20, 1.30),  # E5
        (0.96, 880.00, 0.22, 1.30),  # A5 bell shimmer
        (1.22, 587.33, 0.24, 1.50),  # D5 resolve
        (1.22, 440.00, 0.14, 1.50),  # A4 fifth pad
        (1.22, 293.66, 0.16, 1.55),  # D4 root pad
    ]
    for onset, freq, amp, decay in notes:
        mask = t >= onset
        dt = t[mask] - onset
        env = (1.0 - np.exp(-dt * 120.0)) * np.exp(-dt / decay * 2.6)
        # Warm celesta/bell partials (fundamental + 2nd + subtle 3rd + gentle shimmer)
        sig = (
            0.70 * np.sin(2.0 * math.pi * freq * dt)
            + 0.22 * np.sin(2.0 * math.pi * (2.0 * freq) * dt) * np.exp(-dt * 2.2)
            + 0.08 * np.sin(2.0 * math.pi * (3.005 * freq) * dt) * np.exp(-dt * 3.8)
            + 0.04 * np.sin(2.0 * math.pi * (4.0 * freq) * dt) * np.exp(-dt * 5.0)
        )
        mix[mask] += amp * env * sig

    # Smooth low bass drone warmth for richness
    drone_env = np.minimum(1.0, t / 0.12) * np.exp(-t * 0.9)
    mix += 0.14 * drone_env * (np.sin(2.0 * math.pi * 146.83 * t) + 0.35 * np.sin(2.0 * math.pi * 220.0 * t))

    # Smooth fade-out over the last 0.5 s
    fade_n = int(round(0.5 * sr))
    fade = np.linspace(1.0, 0.0, fade_n) ** 1.5
    mix[-fade_n:] *= fade

    # Target strong clean RMS (~5500-7500) with zero clipping
    peak = float(np.max(np.abs(mix)))
    if peak <= 1e-9:
        raise RuntimeError("Synthesized jingle is silent")
    mix *= 0.86 / peak
    pcm = np.clip(np.round(mix * 32767.0), -32768, 32767).astype("<i2")

    out_wav.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(out_wav), "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(pcm.tobytes())

    arr = pcm.astype(np.float64)
    rms = float(np.sqrt(np.mean(arr * arr)))
    clip_pct = float(np.mean(np.abs(pcm) >= 32767)) * 100.0
    if not (2000.0 <= rms <= 12000.0) or clip_pct > 0.0:
        raise RuntimeError(f"banner.wav failed gate: rms={rms:.1f} (req 2000..12000), clip={clip_pct:.3f}%")
    print(f"banner.wav: {len(pcm)} samples ({len(pcm)/sr:.2f}s), rms={rms:.1f}, clip={clip_pct:.3f}%")


# ---------------------------------------------------------------------------
# Original 48x48 SMDH icon (deep purple + gold frame + emerald crystal & key)
# ---------------------------------------------------------------------------

def make_original_icon(out_png: Path) -> None:
    ss = 4
    S = 48 * ss
    # Royal purple vertical gradient (use RGB canvas + alpha_composite to avoid Pillow RGBA halo bug!)
    img = Image.new("RGBA", (S, S), (22, 14, 38, 255))
    d = ImageDraw.Draw(img)
    for y in range(S):
        t = y / (S - 1)
        d.line([(0, y), (S - 1, y)], fill=(int(26 + 30 * (1 - t)), int(16 + 16 * (1 - t)), int(52 + 42 * t), 255))

    cx, cy = S // 2, S // 2
    glow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow)
    for r in range(74, 12, -4):
        a = int(14 * (1.0 - r / 74.0))
        gd.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(64, 232, 198, a))
    img = Image.alpha_composite(img, glow)

    layer = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ld = ImageDraw.Draw(layer)
    # Beveled gold frame
    ld.rectangle([2, 2, S - 3, S - 3], outline=(232, 192, 92, 255), width=8)
    ld.rectangle([10, 10, S - 11, S - 11], outline=(144, 104, 48, 255), width=3)
    ld.rectangle([2, 2, S - 3, S - 3], outline=(255, 234, 164, 255), width=2)

    # Ornate golden key silhouette behind crystal
    gold = (242, 198, 92, 255)
    gold_hi = (255, 236, 168, 255)
    ld.rectangle([cx - 6, 62, cx + 6, S - 30], fill=gold)
    ld.rectangle([cx + 4, S - 54, cx + 28, S - 44], fill=gold)
    ld.rectangle([cx + 4, S - 38, cx + 22, S - 30], fill=gold)
    ld.ellipse([cx - 26, 24, cx + 26, 76], outline=gold, width=9)
    ld.ellipse([cx - 26, 24, cx + 26, 76], outline=gold_hi, width=3)

    # Faceted emerald-aqua crystal centerpiece
    ld.polygon([(cx, 48), (cx - 34, cy + 4), (cx, S - 48)], fill=(102, 246, 214, 255))
    ld.polygon([(cx, 48), (cx + 34, cy + 4), (cx, S - 48)], fill=(38, 194, 174, 255))
    ld.polygon([(cx, 48), (cx - 14, cy + 4), (cx, S - 48)], fill=(192, 255, 242, 255))
    ld.polygon([(cx, 48), (cx + 34, cy + 4), (cx, S - 48), (cx - 34, cy + 4)], outline=(245, 255, 250, 230), width=3)

    img = Image.alpha_composite(img, layer)
    final = img.resize((48, 48), Image.Resampling.LANCZOS).convert("RGB")
    out_png.parent.mkdir(parents=True, exist_ok=True)
    final.save(out_png)


def _bannertool_cmd(*args: str) -> list[str]:
    local = REPO_ROOT / "tools/bin/bannertool"
    if local.is_file():
        return [str(local), *args]
    if shutil.which("bannertool"):
        return ["bannertool", *args]
    return [str(REPO_ROOT / "tools/run-dkp.sh"), "bannertool", *args]


def main() -> int:
    if not (PYCGFX_DIR / "main.py").is_file():
        raise RuntimeError(f"pycgfx not found at {PYCGFX_DIR}; run 'make banner-deps'")

    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    glb_path = BUILD_DIR / "banner.glb"
    cgfx_path = BUILD_DIR / "banner.cgfx"
    preview_path = BUILD_DIR / "banner_preview.png"
    wav_path = BUILD_DIR / "banner.wav"
    icon_png = BUILD_DIR / "icon.png"
    icon_bin = BUILD_DIR / "icon.bin"
    banner_bin = BUILD_DIR / "banner.bin"

    all_meshes, total_tris = build_banner_glb(glb_path)
    render_preview(all_meshes, preview_path)
    print(f"banner.glb: {glb_path.stat().st_size:,} B | tris={total_tris} (rigid TRS only, 0 skins/joints)")

    # Compile GLB -> CGFX using pinned pycgfx
    res = subprocess.run(
        [sys.executable, str(PYCGFX_DIR / "main.py"), str(glb_path), str(cgfx_path)],
        capture_output=True,
        text=True,
        check=False,
    )
    if res.returncode != 0:
        raise RuntimeError(f"pycgfx failed:\n{res.stdout}\n{res.stderr}")
    if res.stdout.strip():
        print(f"pycgfx: {res.stdout.strip()}")
    if res.stderr.strip():
        print(f"pycgfx stderr: {res.stderr.strip()}")

    cgfx_raw = cgfx_path.read_bytes()
    if cgfx_raw[:4] != b"CGFX":
        raise RuntimeError(f"Invalid CGFX magic: {cgfx_raw[:4]!r}")
    if b"COMMON" not in cgfx_raw:
        raise RuntimeError("Generated banner.cgfx is missing required 'COMMON' CMDL entry")
    if len(cgfx_raw) >= 512 * 1024:
        raise RuntimeError(f"banner.cgfx exceeds 512 KB hard limit ({len(cgfx_raw)} B)")
    print(f"banner.cgfx: {len(cgfx_raw):,} B ({len(cgfx_raw)/1024:.1f} KB, COMMON present, < 512 KB)")

    make_original_jingle_wav(wav_path)
    make_original_icon(icon_png)

    if "--no-bannertool" in sys.argv:
        return 0

    subprocess.run(
        _bannertool_cmd(
            "makebanner",
            "-ci", str(cgfx_path),
            "-a", str(wav_path),
            "-o", str(banner_bin),
        ),
        check=True,
    )
    subprocess.run(
        _bannertool_cmd(
            "makesmdh",
            "-s", "Pseudoregalia",
            "-l", "Pseudoregalia 3DS (Alpha)",
            "-p", "Clean-Room Fan Port",
            "-i", str(icon_png),
            "-o", str(icon_bin),
            "-f", "visible,allow3d,recordusage,savedata",
        ),
        check=True,
    )
    if icon_bin.stat().st_size != 14016:
        raise RuntimeError(f"Unexpected SMDH size: {icon_bin.stat().st_size} != 14016")
    print(
        f"Packaged: banner.bin={banner_bin.stat().st_size:,} B ({banner_bin.stat().st_size/1024:.1f} KB), "
        f"icon.bin={icon_bin.stat().st_size:,} B"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
