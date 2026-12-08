#!/usr/bin/env python3
"""Inspect, export and preview models stored in a Total Overdose .main block.

The .main container is the engine's generic asset block: a shared header, an
asset-info buffer, a per-asset data-size table and the concatenated asset data.
Models keep their mesh data inside the info buffer as self-relative pointers.

Examples:
    python3 tools/main_model.py list /tmp/naz-out/.../overdose.main --filter ram
    python3 tools/main_model.py export /tmp/naz-out/.../overdose.main \\
        /data/characters/ram/ram.model --output /tmp/ram-export
    python3 tools/main_model.py preview /tmp/naz-out/.../overdose.main \\
        /data/characters/ram/ram.model --output /tmp/ram-preview.png

Extracted assets are copyrighted game data: keep them out of the repo.
"""

import argparse
import os
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw

ASSET_TYPES = {
    0: "TEXTURE", 1: "FONT", 2: "TEXT", 3: "MODEL", 4: "FRAGMENT",
    5: "MOVIE", 6: "CUTSCENE", 7: "SOUND", 8: "STREAMEDSOUNDINFO",
    9: "ANIMATION", 10: "MESHCOLOR",
}

TEXTURE_FORMATS = {
    0: "R8G8B8", 1: "A8R8G8B8", 2: "R5G6B5", 3: "A1R5G5B5",
    4: "A4R4G4B4", 5: "P8", 7: "DXT1", 8: "DXT2", 9: "DXT3",
    10: "DXT4", 11: "DXT5",
}


def align4(v):
    return (v + 3) & ~3


class MainBlock:
    def __init__(self, path):
        with open(path, "rb") as f:
            self.data = f.read()
        d = self.data
        (self.engine_timestamp, self.property_checksum,
         self.command_checksum, self.resource_count,
         self.info_size, self.max_asset_size) = struct.unpack_from("<6I", d, 0)
        self.info_start = 0x18
        self.info_end = self.info_start + self.info_size
        self.sizes_offset = self.info_end
        self.sizes = struct.unpack_from(
            "<%dI" % self.resource_count, d, self.sizes_offset)
        self.data_offset = self.sizes_offset + 4 * self.resource_count
        self.data_offsets = []
        off = self.data_offset
        for size in self.sizes:
            self.data_offsets.append(off)
            off += size
        self.assets = self._scan_assets()

    # ---- low-level readers -------------------------------------------------
    def u32(self, p, off=0):
        return struct.unpack_from("<I", self.data, p + off)[0]

    def i32(self, p, off=0):
        return struct.unpack_from("<i", self.data, p + off)[0]

    def u16(self, p, off=0):
        return struct.unpack_from("<H", self.data, p + off)[0]

    def f32(self, p, off=0):
        return struct.unpack_from("<f", self.data, p + off)[0]

    def rel(self, p, off):
        """Resolve a self-relative pointer stored at p+off."""
        return p + off + self.i32(p, off)

    def in_info(self, p, size=1):
        return self.info_start <= p and p + size <= self.info_end

    def name_at(self, p):
        n = self.rel(p, 4)
        if not self.in_info(n):
            return None
        end = self.data.find(b"\0", n)
        if end < 0:
            return None
        return self.data[n:end].decode("latin-1")

    # ---- asset table -------------------------------------------------------
    def _scan_assets(self):
        """Return top-level assets as (header, type, name, name_addr).

        A raw scan also finds the texture-reference records embedded inside
        model entries. They are filtered out by walking each model's
        TextureReferencesList and marking those record addresses.
        """
        raw = []
        for p in range(self.info_start, self.info_end - 12, 4):
            t = self.u32(p)
            if t > 11:
                continue
            name = self.name_at(p)
            if name is None or not name.startswith("/data"):
                continue
            raw.append((p, t, name, self.rel(p, 4)))

        embedded = set()
        for p, t, _name, _n in raw:
            if t != 3:
                continue
            tr = self.rel(p, 0x20)
            count = self.u32(p, 0x24)
            if not (0 < count < 10000 and self.in_info(tr, count * 8)):
                continue
            for k in range(count):
                embedded.add(tr + k * 8)

        return [a for a in raw if a[0] not in embedded]

    def find_asset(self, name):
        matches = [a for a in self.assets if a[2] == name]
        if not matches:
            # case-insensitive fallback
            low = name.lower()
            matches = [a for a in self.assets if a[2].lower() == low]
        if not matches:
            return None
        return matches[0]

    def asset_data(self, index):
        return self.data[self.data_offsets[index]:
                         self.data_offsets[index] + self.sizes[index]]

    # ---- model -------------------------------------------------------------
    def read_model(self, name):
        asset = self.find_asset(name)
        if asset is None:
            raise SystemExit("model not found in .main: %s" % name)
        header, _t, _name, _n = asset
        if self.u32(header) != 3:
            raise SystemExit("asset is not a MODEL: %s" % name)

        tex_refs = []
        tr = self.rel(header, 0x20)
        tr_count = self.u32(header, 0x24)
        for k in range(tr_count):
            e = tr + k * 8
            n = e + 4 + self.i32(e, 4)
            end = self.data.find(b"\0", n)
            tex_refs.append(self.data[n:end].decode("latin-1"))

        mesh_list = self.rel(header, 0x30)
        mesh_count = self.u32(header, 0x34)

        groups = []
        for mi in range(mesh_count):
            mesh = mesh_list + mi * 0x7C
            pos = [0.0, 0.0, 0.0]
            cur = mi
            for _ in range(64):
                if not (0 <= cur < mesh_count):
                    break
                mp = mesh_list + cur * 0x7C
                pos[0] += self.f32(mp, 0)
                pos[1] += self.f32(mp, 4)
                pos[2] += self.f32(mp, 8)
                cur = self.i32(mp, 0x58)

            sm_count = self.u32(mesh, 0x28)
            sm_list = self.rel(mesh, 0x24)
            if sm_count == 0 or not self.in_info(sm_list, sm_count * 0x3C):
                continue

            for si in range(sm_count):
                sm = sm_list + si * 0x3C
                if self.u32(sm) == 0:
                    continue
                mb = self.rel(sm, 0)
                if not self.in_info(mb, 0x14):
                    continue
                vb = self.rel(mb, 0x0C)
                ib = self.rel(mb, 0x10)
                if not (self.in_info(vb, 0x18) and self.in_info(ib, 0x10)):
                    continue

                tex_set = 0
                tex_list = self.rel(sm, 0x08)
                tex_count = self.u32(sm, 0x0C)
                if tex_count and self.in_info(tex_list, 4):
                    tex_set = self.u32(tex_list)

                vcount = self.u32(vb, 0)
                stride = self.u16(vb, 0x14)
                vbuf = self.rel(vb, 0x10)
                if not (vcount and stride >= 12 and
                        self.in_info(vbuf, vcount * stride)):
                    continue

                icount = self.u32(ib, 0)
                prim = self.u32(ib, 0x08)
                ibuf = self.rel(ib, 0x0C)
                if not (icount and self.in_info(ibuf, icount * 2)):
                    continue

                positions, normals, uvs = [], [], []
                for v in range(vcount):
                    base = vbuf + v * stride
                    x, y, z = struct.unpack_from("<3f", self.data, base)
                    positions.append((x + pos[0], y + pos[1], z + pos[2]))
                    if stride >= 24:
                        normals.append(struct.unpack_from("<3f", self.data, base + 12))
                    else:
                        normals.append((0.0, 0.0, 0.0))
                    if stride >= 32:
                        uvs.append(struct.unpack_from("<2f", self.data, base + 24))
                    else:
                        uvs.append((0.0, 0.0))

                indices = list(struct.unpack_from("<%dH" % icount, self.data, ibuf))
                faces = []
                if prim == 5:      # triangle strip
                    for k in range(len(indices) - 2):
                        a, b, c = indices[k], indices[k + 1], indices[k + 2]
                        if a == b or b == c or a == c:
                            continue
                        faces.append((b, a, c) if (k & 1) else (a, b, c))
                elif prim == 4:    # triangle list
                    for k in range(0, len(indices) - 2, 3):
                        a, b, c = indices[k], indices[k + 1], indices[k + 2]
                        if a == b or b == c or a == c:
                            continue
                        faces.append((a, b, c))
                else:
                    continue

                groups.append({
                    "tex_set": tex_set,
                    "positions": positions,
                    "normals": normals,
                    "uvs": uvs,
                    "faces": faces,
                })

        return {"name": name, "tex_refs": tex_refs, "groups": groups}

    # ---- texture -----------------------------------------------------------
    def read_texture(self, name):
        asset = self.find_asset(name)
        if asset is None:
            return None
        index, header, _n = self.asset_index(asset), asset[0], asset[2]
        if self.u32(header) != 0:
            return None
        gx = self.rel(header, 0x28)
        if not self.in_info(gx, 0x2C):
            return None
        width, height = self.u32(gx, 0x0C), self.u32(gx, 0x10)
        sw, sh = self.u32(gx, 0x14), self.u32(gx, 0x18)
        fmt = self.u32(gx, 0x1C)
        raw = self.asset_data(index)
        return {
            "name": name,
            "width": width,
            "height": height,
            "surface": (sw, sh),
            "format": fmt,
            "format_name": TEXTURE_FORMATS.get(fmt, "UNKNOWN"),
            "data": raw,
        }

    def asset_index(self, asset):
        for i, a in enumerate(self.assets):
            if a is asset or (a[0] == asset[0] and a[2] == asset[2]):
                return i
        raise KeyError(asset)


# ---- DXT / texture decoding ------------------------------------------------
def _rgb565(c):
    r = ((c >> 11) & 0x1F) * 255 // 31
    g = ((c >> 5) & 0x3F) * 255 // 63
    b = (c & 0x1F) * 255 // 31
    return np.array([r, g, b], dtype=np.uint8)


def decode_dxt1(buf, width, height):
    bw, bh = (width + 3) // 4, (height + 3) // 4
    img = np.zeros((bh * 4, bw * 4, 3), dtype=np.uint8)
    p = 0
    for by in range(bh):
        for bx in range(bw):
            c0, c1 = struct.unpack_from("<HH", buf, p)
            idx = struct.unpack_from("<I", buf, p + 4)[0]
            p += 8
            a, b = _rgb565(c0).astype(np.int16), _rgb565(c1).astype(np.int16)
            if c0 > c1:
                cols = [a, b, (2 * a + b) // 3, (a + 2 * b) // 3]
            else:
                cols = [a, b, (a + b) // 2, np.zeros(3, dtype=np.int16)]
            for k in range(16):
                code = (idx >> (2 * k)) & 3
                img[by * 4 + (k // 4), bx * 4 + (k % 4)] = np.clip(cols[code], 0, 255)
    return img[:height, :width]


def decode_texture(tex):
    """Return an RGBA/RGB numpy image for the top mip level."""
    fmt = tex["format"]
    w, h = tex["surface"]
    raw = tex["data"]
    if fmt == 7:  # DXT1
        img = decode_dxt1(raw, w, h)
        return np.dstack([img, np.full((h, w), 255, dtype=np.uint8)])
    if fmt == 1:  # A8R8G8B8
        arr = np.frombuffer(raw, dtype=np.uint8, count=w * h * 4).reshape(h, w, 4)
        return arr[:, :, [2, 1, 0, 3]]
    raise SystemExit("unsupported texture format %s (%d) for %s"
                     % (tex["format_name"], fmt, tex["name"]))


# ---- OBJ export ------------------------------------------------------------
def export_obj(block, model, outdir):
    os.makedirs(outdir, exist_ok=True)
    base = os.path.splitext(os.path.basename(model["name"]))[0]
    obj_path = os.path.join(outdir, base + ".obj")
    mtl_path = os.path.join(outdir, base + ".mtl")

    # Resolve texture sets, keeping only ones that exist.
    materials = {}
    for idx, tex_name in enumerate(model["tex_refs"]):
        tex = block.read_texture(tex_name)
        if tex is None:
            print("warning: texture asset not found: %s" % tex_name)
            continue
        img = decode_texture(tex)
        png_name = os.path.splitext(os.path.basename(tex_name))[0] + ".png"
        Image.fromarray(img).save(os.path.join(outdir, png_name))
        materials[idx] = (png_name, tex_name)

    with open(mtl_path, "w") as mtl:
        for idx, (png_name, tex_name) in sorted(materials.items()):
            mat = "tex_%d" % idx
            mtl.write("newmtl %s\n" % mat)
            mtl.write("Ka 1 1 1\nKd 1 1 1\nKs 0 0 0\n")
            mtl.write("d 1\nillum 1\n")
            mtl.write("map_Kd %s\n\n" % png_name)

    v_base = vt_base = vn_base = 1
    with open(obj_path, "w") as obj:
        obj.write("# %s\n" % model["name"])
        obj.write("mtllib %s\n" % os.path.basename(mtl_path))
        for group in model["groups"]:
            for x, y, z in group["positions"]:
                obj.write("v %.6f %.6f %.6f\n" % (x, y, z))
            for u, v in group["uvs"]:
                obj.write("vt %.6f %.6f\n" % (u, 1.0 - v))
            for x, y, z in group["normals"]:
                obj.write("vn %.6f %.6f %.6f\n" % (x, y, z))
            obj.write("usemtl tex_%d\n" % group["tex_set"])
            obj.write("g tex_%d\n" % group["tex_set"])
            for a, b, c in group["faces"]:
                obj.write("f %d/%d/%d %d/%d/%d %d/%d/%d\n" % (
                    a + v_base, a + vt_base, a + vn_base,
                    b + v_base, b + vt_base, b + vn_base,
                    c + v_base, c + vt_base, c + vn_base))
            v_base += len(group["positions"])
            vt_base += len(group["uvs"])
            vn_base += len(group["normals"])

    print("wrote %s" % obj_path)
    print("wrote %s" % mtl_path)
    for idx, (png_name, _tex_name) in sorted(materials.items()):
        print("wrote %s" % os.path.join(outdir, png_name))


# ---- preview ---------------------------------------------------------------
def render_preview(block, model, outpath, size=(640, 820), textured=True,
                   views=(("front", 0.0), ("three-quarter", 35.0), ("side", 90.0))):
    textures = {}
    if textured:
        for idx, tex_name in enumerate(model["tex_refs"]):
            tex = block.read_texture(tex_name)
            if tex is None:
                continue
            img = decode_texture(tex).astype(np.float64) / 255.0
            if img.shape[2] == 4:
                img = img[:, :, :3]
            textures[idx] = img

    V, UV, N, faces, face_tex = [], [], [], [], []
    for group in model["groups"]:
        base = len(V)
        V.extend(group["positions"])
        UV.extend(group["uvs"])
        N.extend(group["normals"])
        for tri in group["faces"]:
            faces.append(tuple(base + i for i in tri))
            face_tex.append(group["tex_set"])
    if not V:
        raise SystemExit("model has no decodable geometry")
    V = np.array(V, dtype=np.float64)
    UV = np.array(UV, dtype=np.float64)
    N = np.array(N, dtype=np.float64)
    F = np.array(faces, dtype=np.int64)
    FT = np.array(face_tex, dtype=np.int64)

    def rot_y(a):
        c, s = np.cos(a), np.sin(a)
        return np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])

    def rot_x(a):
        c, s = np.cos(a), np.sin(a)
        return np.array([[1, 0, 0], [0, c, -s], [0, s, c]])

    W, H = size
    panels = []
    for label, deg in views:
        ang = np.deg2rad(deg)
        P = V @ rot_y(ang).T @ rot_x(np.deg2rad(-5)).T
        Nn = N @ rot_y(ang).T @ rot_x(np.deg2rad(-5)).T
        x, y, z = P[:, 0], P[:, 1], P[:, 2]
        cx, cy = (x.min() + x.max()) / 2, (y.min() + y.max()) / 2
        span = max(x.max() - x.min(), y.max() - y.min()) * 1.12
        scale = min(W, H) / span
        sx = (x - cx) * scale + W / 2
        sy = H / 2 - (y - cy) * scale
        sz = z

        zbuf = np.full((H, W), -1e30)
        img = np.full((H, W, 3), (0.09, 0.10, 0.12))
        light = np.array([0.35, 0.55, 0.75])
        light /= np.linalg.norm(light)

        for fi, tri in enumerate(F):
            p2 = np.array([[sx[t], sy[t], sz[t]] for t in tri])
            n = Nn[tri[1]] if np.linalg.norm(Nn[tri[1]]) > 1e-9 else np.cross(
                V[tri[1]] - V[tri[0]], V[tri[2]] - V[tri[0]])
            ln = np.linalg.norm(n)
            if ln < 1e-12:
                continue
            n = n / ln
            shade = 0.35 + 0.65 * abs(float(np.dot(n, light)))
            tex = textures.get(int(FT[fi])) if textured else None
            if tex is not None:
                th, tw = tex.shape[:2]

            minx = max(int(np.floor(p2[:, 0].min())), 0)
            maxx = min(int(np.ceil(p2[:, 0].max())), W - 1)
            miny = max(int(np.floor(p2[:, 1].min())), 0)
            maxy = min(int(np.ceil(p2[:, 1].max())), H - 1)
            if minx > maxx or miny > maxy:
                continue
            gx, gy = np.meshgrid(np.arange(minx, maxx + 1),
                                np.arange(miny, maxy + 1))
            x0, y0 = p2[0, 0], p2[0, 1]
            x1, y1 = p2[1, 0], p2[1, 1]
            x2, y2 = p2[2, 0], p2[2, 1]
            den = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2)
            if abs(den) < 1e-12:
                continue
            w0 = ((y1 - y2) * (gx - x2) + (x2 - x1) * (gy - y2)) / den
            w1 = ((y2 - y0) * (gx - x2) + (x0 - x2) * (gy - y2)) / den
            w2 = 1 - w0 - w1
            mask = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
            if not mask.any():
                continue
            depth = w0 * p2[0, 2] + w1 * p2[1, 2] + w2 * p2[2, 2]
            sub_z = zbuf[miny:maxy + 1, minx:maxx + 1]
            upd = mask & (depth > sub_z)
            if not upd.any():
                continue

            if tex is not None:
                uu = (w0 * UV[tri[0], 0] + w1 * UV[tri[1], 0] +
                      w2 * UV[tri[2], 0]) % 1.0
                vv = (w0 * UV[tri[0], 1] + w1 * UV[tri[1], 1] +
                      w2 * UV[tri[2], 1]) % 1.0
                tx = np.clip(uu * (tw - 1), 0, tw - 1).astype(np.int64)
                ty = np.clip(vv * (th - 1), 0, th - 1).astype(np.int64)
                col = tex[ty, tx] * shade
            else:
                col = np.array([[0.8, 0.55, 0.35]]) * shade
            sub_z[upd] = depth[upd]
            img[miny:maxy + 1, minx:maxx + 1][upd] = col[upd]

        panel = Image.fromarray(np.clip(img * 255, 0, 255).astype(np.uint8))
        ImageDraw.Draw(panel).text((10, 10), label, fill=(220, 220, 220))
        panels.append(panel)

    combo = Image.new("RGB", (W * len(panels), H))
    for k, panel in enumerate(panels):
        combo.paste(panel, (k * W, 0))
    combo.save(outpath)
    print("wrote %s (%dx%d, %d views)" % (outpath, combo.width, combo.height, len(panels)))


# ---- CLI -------------------------------------------------------------------
def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)

    p_list = sub.add_parser("list", help="list assets (optionally filter by name)")
    p_list.add_argument("main")
    p_list.add_argument("--filter", default=None,
                        help="case-insensitive substring match on asset path")
    p_list.add_argument("--type", default=None, help="asset type name, e.g. MODEL")

    p_export = sub.add_parser("export", help="export a model to OBJ + MTL + PNG textures")
    p_export.add_argument("main")
    p_export.add_argument("model", help="asset path, e.g. /data/characters/ram/ram.model")
    p_export.add_argument("--output", "-o", required=True, help="output directory")

    p_prev = sub.add_parser("preview", help="render a textured PNG preview")
    p_prev.add_argument("main")
    p_prev.add_argument("model")
    p_prev.add_argument("--output", "-o", required=True)
    p_prev.add_argument("--width", type=int, default=640)
    p_prev.add_argument("--height", type=int, default=820)
    p_prev.add_argument("--no-texture", action="store_true")

    args = parser.parse_args(argv)

    if not os.path.isfile(args.main):
        raise SystemExit("no such .main file: %s" % args.main)
    block = MainBlock(args.main)
    print("loaded %s: %d top-level assets" % (args.main, len(block.assets)))

    if args.command == "list":
        for i, (header, t, name, _n) in enumerate(block.assets):
            if args.type and ASSET_TYPES.get(t, "?").lower() != args.type.lower():
                continue
            if args.filter and args.filter.lower() not in name.lower():
                continue
            print("%5d  %-16s  %s" % (i, ASSET_TYPES.get(t, "?"), name))
        return 0

    model = block.read_model(args.model)
    print("model %s: %d submeshes, %d texture references"
          % (model["name"], len(model["groups"]), len(model["tex_refs"])))
    for idx, ref in enumerate(model["tex_refs"]):
        print("  texture set %d: %s" % (idx, ref))

    if args.command == "export":
        export_obj(block, model, args.output)
    else:
        render_preview(block, model, args.output,
                       size=(args.width, args.height),
                       textured=not args.no_texture)
    return 0


if __name__ == "__main__":
    sys.exit(main())
