#!/usr/bin/env python3
"""Interactive local 3D viewer for models stored in Total Overdose .main blocks.

It reads the game archives directly (blocks.naz by default), decodes the
selected model's meshes and textures, and renders them with a small software
rasterizer in a pygame window.

Controls:
    left drag    rotate
    right drag   pan
    wheel        zoom
    N / P        next / previous model
    T            toggle textures
    R            reset camera
    S            save a screenshot
    Q / Esc      quit

Extracted assets are copyrighted game data and stay in memory / outside the
repository.
"""

import argparse
import os
import sys
import tempfile
import time

import numpy as np
import pygame
from pygame.locals import (
    DOUBLEBUF, KEYDOWN, K_ESCAPE, K_n, K_p, K_q, K_r, K_s, K_t,
    MOUSEBUTTONDOWN, MOUSEBUTTONUP, MOUSEMOTION, MOUSEWHEEL,
    QUIT, RESIZABLE, VIDEORESIZE,
)

from main_model import ASSET_TYPES, MainBlock, decode_texture
from naz_extract import NazArchive


DEFAULT_NAZ = os.path.join(
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
    "..", "Program Files", "Eidos", "Total Overdose", "blocks.naz")


def find_entry(archive, needle):
    needle = needle.lower().replace("\\", "/")
    for entry in archive.entries():
        name = entry["name"].lower().replace("\\", "/")
        if needle in name:
            return entry
    return None


def read_naz_entry(archive, entry):
    with archive.path.open("rb") as handle:
        handle.seek(entry["data_offset"])
        payload = handle.read(entry["compressed"])
    if len(payload) != entry["compressed"]:
        raise ValueError("truncated payload for %s" % entry["name"])
    return payload


def open_main(args):
    if args.main:
        return MainBlock(args.main)

    naz_path = args.naz or DEFAULT_NAZ
    if not os.path.isfile(naz_path):
        raise SystemExit(
            "no .main given and no game archive found at %s\n"
            "pass --main FILE.main or --naz path/to/blocks.naz" % naz_path)
    archive = NazArchive(naz_path)
    entry = find_entry(archive, args.main_entry)
    if entry is None:
        raise SystemExit("entry not found in %s: %s" % (naz_path, args.main_entry))
    payload = read_naz_entry(archive, entry)
    tmp = tempfile.NamedTemporaryFile(prefix="tod-viewer-", suffix=".main",
                                     delete=False)
    tmp.write(payload)
    tmp.close()
    print("extracted %s from %s (%d bytes)"
          % (entry["name"], naz_path, len(payload)))
    return MainBlock(tmp.name)


class Scene:
    def __init__(self, name, model, textures, tex_names):
        positions, normals, uvs, faces, face_tex = [], [], [], [], []
        for group in model["groups"]:
            base = len(positions)
            positions.extend(group["positions"])
            normals.extend(group["normals"])
            uvs.extend(group["uvs"])
            for tri in group["faces"]:
                faces.append(tuple(base + i for i in tri))
                face_tex.append(group["tex_set"])
        self.name = name
        self.V = np.array(positions, dtype=np.float64)
        self.N = np.array(normals, dtype=np.float64)
        self.UV = np.array(uvs, dtype=np.float64)
        self.F = np.array(faces, dtype=np.int64)
        self.FT = np.array(face_tex, dtype=np.int64)
        self.textures = textures
        self.tex_names = tex_names
        if len(self.V):
            lo, hi = self.V.min(0), self.V.max(0)
            self.center = (lo + hi) / 2.0
            self.radius = max(float((hi - lo).max()) / 2.0, 1e-6)
        else:
            self.center = np.zeros(3)
            self.radius = 1.0
        self.groups = len(model["groups"])


def load_scene(block, name):
    model = block.read_model(name)
    textures = {}
    tex_names = {}
    for idx, tex_name in enumerate(model["tex_refs"]):
        tex = block.read_texture(tex_name)
        if tex is None:
            continue
        img = decode_texture(tex).astype(np.float64) / 255.0
        if img.shape[2] == 4:
            img = img[:, :, :3]
        textures[idx] = img
        tex_names[idx] = tex_name
    if not model["groups"]:
        raise ValueError("no decodable geometry")
    return Scene(name, model, textures, tex_names)


class Camera:
    def __init__(self):
        self.reset()

    def reset(self):
        self.yaw = 0.0
        self.pitch = 0.0
        self.zoom = 1.0
        self.pan = [0.0, 0.0]

    def rotation(self):
        cy, sy = np.cos(self.yaw), np.sin(self.yaw)
        cx, sx = np.cos(self.pitch), np.sin(self.pitch)
        ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]])
        rx = np.array([[1, 0, 0], [0, cx, -sx], [0, sx, cx]])
        return rx @ ry


def rasterize(scene, camera, width, height, textured=True, scale_hint=1.0):
    R = camera.rotation()
    P = (scene.V - scene.center) @ R.T
    N = scene.N @ R.T
    # normalize the model, then apply the camera zoom
    scale = (min(width, height) * 0.42 * camera.zoom / scene.radius) * scale_hint
    cx = width / 2 + camera.pan[0]
    cy = height / 2 + camera.pan[1]
    sx = P[:, 0] * scale + cx
    sy = height / 2 - P[:, 1] * scale + camera.pan[1]
    sz = P[:, 2]

    img = np.empty((height, width, 3), dtype=np.float64)
    img[:] = (0.08, 0.09, 0.11)
    zbuf = np.full((height, width), -1e30)
    light = np.array([0.35, 0.55, 0.75])
    light /= np.linalg.norm(light)

    flat_colors = np.array([
        [0.85, 0.45, 0.35], [0.35, 0.65, 0.85], [0.50, 0.80, 0.45],
        [0.85, 0.75, 0.35], [0.70, 0.45, 0.85], [0.40, 0.80, 0.75],
    ])

    # local aliases for the hot loop
    F, FT, UV = scene.F, scene.FT, scene.UV
    textures = scene.textures
    for fi in range(len(F)):
        tri = F[fi]
        p2 = np.array([[sx[tri[0]], sy[tri[0]], sz[tri[0]]],
                       [sx[tri[1]], sy[tri[1]], sz[tri[1]]],
                       [sx[tri[2]], sy[tri[2]], sz[tri[2]]]], dtype=np.float64)
        minx = max(int(np.floor(p2[:, 0].min())), 0)
        maxx = min(int(np.ceil(p2[:, 0].max())), width - 1)
        miny = max(int(np.floor(p2[:, 1].min())), 0)
        maxy = min(int(np.ceil(p2[:, 1].max())), height - 1)
        if minx > maxx or miny > maxy:
            continue

        x0, y0 = p2[0, 0], p2[0, 1]
        x1, y1 = p2[1, 0], p2[1, 1]
        x2, y2 = p2[2, 0], p2[2, 1]
        den = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2)
        if abs(den) < 1e-12:
            continue

        gx, gy = np.meshgrid(np.arange(minx, maxx + 1),
                            np.arange(miny, maxy + 1))
        w0 = ((y1 - y2) * (gx - x2) + (x2 - x1) * (gy - y2)) / den
        w1 = ((y2 - y0) * (gx - x2) + (x0 - x2) * (gy - y2)) / den
        w2 = 1.0 - w0 - w1
        mask = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
        if not mask.any():
            continue
        depth = w0 * p2[0, 2] + w1 * p2[1, 2] + w2 * p2[2, 2]
        sub_z = zbuf[miny:maxy + 1, minx:maxx + 1]
        upd = mask & (depth > sub_z)
        if not upd.any():
            continue

        n = N[tri[1]] if np.linalg.norm(N[tri[1]]) > 1e-9 else np.cross(
            scene.V[tri[1]] - scene.V[tri[0]],
            scene.V[tri[2]] - scene.V[tri[0]])
        ln = np.linalg.norm(n)
        shade = 1.0
        if ln > 1e-12:
            shade = 0.35 + 0.65 * abs(float(np.dot(n / ln, light)))

        tex = textures.get(int(FT[fi])) if textured else None
        if tex is not None:
            th, tw = tex.shape[:2]
            uu = (w0 * UV[tri[0], 0] + w1 * UV[tri[1], 0] +
                  w2 * UV[tri[2], 0]) % 1.0
            vv = (w0 * UV[tri[0], 1] + w1 * UV[tri[1], 1] +
                  w2 * UV[tri[2], 1]) % 1.0
            tx = np.clip(uu * (tw - 1), 0, tw - 1).astype(np.int64)
            ty = np.clip(vv * (th - 1), 0, th - 1).astype(np.int64)
            col = tex[ty, tx] * shade
        else:
            col = np.empty((maxy - miny + 1, maxx - minx + 1, 3))
            col[:] = flat_colors[int(FT[fi]) % len(flat_colors)] * shade

        sub_z[upd] = depth[upd]
        img[miny:maxy + 1, minx:maxx + 1][upd] = col[upd]

    return np.clip(img * 255, 0, 255).astype(np.uint8)


def to_surface(rgb):
    return pygame.surfarray.make_surface(rgb.swapaxes(0, 1))


class Viewer:
    def __init__(self, block, model_name, width, height, textured=True):
        self.block = block
        self.models = [a[2] for a in block.assets if a[1] == 3]
        self.index = 0
        if model_name:
            needle = model_name.lower()
            for i, name in enumerate(self.models):
                if name.lower() == needle or needle in name.lower():
                    self.index = i
                    break
        self.camera = Camera()
        self.textured = textured
        self.scene = None
        self.message = ""
        self.message_until = 0.0
        self.load_current()

        pygame.init()
        pygame.font.init()
        self.font = pygame.font.SysFont(None, 18)
        self.small = pygame.font.SysFont(None, 15)
        self.width, self.height = width, height
        self.screen = pygame.display.set_mode((width, height), RESIZABLE)
        pygame.display.set_caption("Total Overdose model viewer")
        self.dragging = None
        self.last_mouse = None
        self.last_render = 0.0
        self.dirty = True

    def notify(self, text):
        self.message = text
        self.message_until = time.time() + 4.0

    def load_current(self):
        attempts = 0
        while attempts < len(self.models):
            name = self.models[self.index]
            try:
                self.scene = load_scene(self.block, name)
                self.camera.reset()
                self.dirty = True
                print("loaded %s: %d groups, %d tris"
                      % (name, self.scene.groups, len(self.scene.F)))
                return
            except Exception as exc:
                self.notify("cannot load %s: %s" % (name.split("/")[-1], exc))
                self.index = (self.index + 1) % len(self.models)
                attempts += 1
        raise SystemExit("no loadable model in this .main")

    def cycle(self, step):
        self.index = (self.index + step) % len(self.models)
        self.load_current()

    def run(self, screenshot=None, frames=None, auto_rotate=False):
        clock = pygame.time.Clock()
        rendered = 0
        running = True
        while running:
            if auto_rotate:
                self.camera.yaw += 0.02
                self.dirty = True
            for event in pygame.event.get():
                if event.type == QUIT:
                    running = False
                elif event.type == VIDEORESIZE:
                    self.width, self.height = event.w, event.h
                    self.screen = pygame.display.set_mode(
                        (self.width, self.height), RESIZABLE)
                    self.dirty = True
                elif event.type == KEYDOWN:
                    if event.key in (K_q, K_ESCAPE):
                        running = False
                    elif event.key == K_n:
                        self.cycle(1)
                    elif event.key == K_p:
                        self.cycle(-1)
                    elif event.key == K_t:
                        self.textured = not self.textured
                        self.dirty = True
                    elif event.key == K_r:
                        self.camera.reset()
                        self.dirty = True
                    elif event.key == K_s:
                        path = screenshot or "/tmp/tod-viewer-%d.png" % int(time.time())
                        pygame.image.save(self.screen, path)
                        self.notify("saved %s" % path)
                elif event.type == MOUSEBUTTONDOWN:
                    if event.button in (1, 3):
                        self.dragging = event.button
                        self.last_mouse = event.pos
                    elif event.button in (4, 5):
                        factor = 1.15 if event.button == 4 else 1 / 1.15
                        self.camera.zoom *= factor
                        self.dirty = True
                elif event.type == MOUSEBUTTONUP:
                    if event.button == self.dragging:
                        self.dragging = None
                        self.last_mouse = None
                        self.dirty = True
                elif event.type == MOUSEMOTION and self.dragging:
                    dx = event.pos[0] - self.last_mouse[0]
                    dy = event.pos[1] - self.last_mouse[1]
                    self.last_mouse = event.pos
                    if self.dragging == 1:
                        self.camera.yaw += dx * 0.008
                        self.camera.pitch = np.clip(
                            self.camera.pitch + dy * 0.008, -1.5, 1.5)
                    else:
                        self.camera.pan[0] += dx
                        self.camera.pan[1] += dy
                    self.dirty = True
                elif event.type == MOUSEWHEEL:
                    self.camera.zoom *= 1.15 ** event.y
                    self.dirty = True

            if self.dirty:
                t0 = time.time()
                rgb = rasterize(self.scene, self.camera, self.width, self.height,
                                textured=self.textured)
                self.screen.blit(to_surface(rgb), (0, 0))
                self.draw_hud(time.time() - t0)
                pygame.display.flip()
                self.dirty = False
                self.last_render = time.time()
                rendered += 1
                if screenshot and rendered >= (frames or 1):
                    pygame.image.save(self.screen, screenshot)
                    print("wrote %s" % screenshot)
                    running = False
                elif frames and rendered >= frames:
                    running = False

            clock.tick(60)

        pygame.quit()

    def draw_hud(self, render_seconds):
        tex = self.scene.tex_names.get(
            int(self.scene.FT[0]) if len(self.scene.FT) else 0, "?")
        lines = [
            "%s" % self.scene.name,
            "%d groups   %d tris   %d verts   render %.2fs"
            % (self.scene.groups, len(self.scene.F), len(self.scene.V), render_seconds),
            "textures: %s   [T]" % ("on" if self.textured else "off"),
            "drag rotate | right-drag pan | wheel zoom",
            "N/P model  T texture  R reset  S screenshot  Q quit",
        ]
        if self.message and time.time() < self.message_until:
            lines.append(self.message)
        y = 8
        for i, line in enumerate(lines):
            font = self.font if i == 0 else self.small
            color = (235, 235, 235) if i == 0 else (180, 185, 190)
            surf = font.render(line, True, color)
            bg = pygame.Surface((surf.get_width() + 8, surf.get_height() + 4),
                                pygame.SRCALPHA)
            bg.fill((0, 0, 0, 140))
            self.screen.blit(bg, (8, y))
            self.screen.blit(surf, (12, y + 2))
            y += surf.get_height() + 6


def main(argv=None):
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--main", help="extracted .main file")
    parser.add_argument("--naz", help=".naz archive (defaults to the game's blocks.naz)")
    parser.add_argument("--main-entry", default="shared/overdose.main",
                        help="entry substring to extract from the .naz")
    parser.add_argument("--model", default="ram.model",
                        help="model path or substring (default: ram.model)")
    parser.add_argument("--width", type=int, default=960)
    parser.add_argument("--height", type=int, default=720)
    parser.add_argument("--screenshot", help="render one frame, save it and exit")
    parser.add_argument("--frames", type=int, default=None,
                        help="stop after N rendered frames (for testing)")
    parser.add_argument("--auto-rotate", action="store_true",
                        help="rotate continuously (for demos/screenshots)")
    parser.add_argument("--no-texture", action="store_true",
                        help="start with flat shading instead of textures")
    args = parser.parse_args(argv)

    block = open_main(args)
    print("loaded %d top-level assets" % len(block.assets))
    viewer = Viewer(block, args.model, args.width, args.height,
                    textured=not args.no_texture)
    viewer.run(screenshot=args.screenshot, frames=args.frames,
               auto_rotate=args.auto_rotate)
    return 0


if __name__ == "__main__":
    sys.exit(main())
