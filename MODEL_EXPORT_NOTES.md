# Model export and texture assignment notes

How a character/prop model was pulled out of Total Overdose's `.main`
asset block, decoded to OBJ, and matched with its textures. These notes were
derived from `ram.model` (`/data/characters/ram/ram.model`) and the
`shared/overdose.main` block, but the layout is the engine's generic
`AssetBlockReader` format, so the same steps apply to other models.

Keep extracted assets outside the repo. They are copyrighted game data.

## 1. Extract the `.naz` archive

The archives live in the game install directory. `blocks.naz` holds the
`.main`, `.map`, `.submap`, `.mission` and related files.

```bash
python3 tools/naz_extract.py "../Program Files/Eidos/Total Overdose/blocks.naz" --list
python3 tools/naz_extract.py "../Program Files/Eidos/Total Overdose/blocks.naz" --extract 498 --output /tmp/naz-out
```

Entry 498 is `data_pc/overdose_the_game/overdose/shared/overdose.main`.
The `.naz` layer is already handled by `tools/naz_extract.py`; everything
below works on the extracted `.main`.

## 2. `.main` container layout

At offset 0 there are six little-endian `uint32` values:

| Offset | Field |
| --- | --- |
| 0x00 | Engine timestamp |
| 0x04 | Property checksum |
| 0x08 | Command checksum |
| 0x0C | Resource count |
| 0x10 | Asset-info buffer size |
| 0x14 | Maximum asset size |

Then:

- `0x18` .. `0x18 + infoSize` : asset-info buffer (headers, names, descriptors,
  and for models also the mesh/vertex/index structures).
- next `resourceCount * 4` bytes : asset data sizes, one per top-level asset.
- after that : the asset data buffers, concatenated in the same order.

For `shared/overdose.main`: resource count 1308, info size `0x2FD560`.

## 3. Rebuild the top-level asset list

Headers are 4-byte aligned and start with a type:

```
0 TEXTURE   1 FONT   2 TEXT   3 MODEL   4 FRAGMENT   5 MOVIE
6 CUTSCENE  7 SOUND  8 STREAMEDSOUNDINFO  9 ANIMATION  10 MESHCOLOR
```

At `+0x04` is a self-relative offset to the asset name:

```python
name_addr = header_addr + 4 + int32(header_addr + 4)
```

A valid header's name starts with `/data`.

A naive scan finds more headers than the resource count because a model's
texture-reference list contains embedded records that also look like texture
headers. To filter them:

1. Collect every candidate header.
2. For each MODEL header, read `TextureReferencesList` at `+0x20`:
   pointer is self-relative, count is at `+0x24`.
3. Each reference is 8 bytes `{int32 assetPtr; int32 nameOffset}`. Mark the
   address of each entry as an embedded header.
4. Drop marked addresses from the candidate list.

The remaining count must equal the resource count (1308 for
`shared/overdose.main`). Top-level asset `i` then corresponds to data buffer
`i` in the size table.

## 4. Locate a model and its textures

Find the model name string and walk backwards to its header. The name is
stored after the fixed header fields:

```python
i = data.find(b"/data/characters/ram/ram.model")
p = i - 0x60          # header start for this model
```

Model header fields:

| Offset | Field |
| --- | --- |
| 0x00 | Type (3 = MODEL) |
| 0x04 | Name offset (self-relative from +0x04) |
| 0x08 | Global id |
| 0x0C | field_C |
| 0x10 | Engine timestamp (`uint64`) |
| 0x18 | Flags |
| 0x1C | field_1C |
| 0x20 | TextureReferencesList: ptr, count, capacity, runtime field (4 x u32) |
| 0x30 | MeshList: ptr, count, capacity, runtime field |
| 0x40 | PhysAttachmentsList pointer |
| 0x44 | Bounding radius (`vec4`) |
| 0x54 | field_54 pointer |
| 0x58 | field_58 pointer |
| 0x5C | field_5C |

The model's name string follows at `+0x60` in this record.

Each texture reference resolves to a texture path:

```python
entry       = tex_ref_list + k * 8
name_offset = int32(entry + 4)
name_addr   = entry + 4 + name_offset
```

For `ram.model` the order is:

```
0 ram_pants_armband_shoes.bmp
1 ram_shoes.bmp
2 ram_shirt.bmp
3 ram_face_arms_teeth.bmp
```

That index is the texture-set index used by the skinned meshes.

## 5. Decode the mesh

Each pivot in `MeshList` is `0x7C` bytes:

| Offset | Field |
| --- | --- |
| 0x00 | Pivot position (3 floats) |
| 0x24 | SkinnedMeshesList pointer (self-relative) |
| 0x28 | SkinnedMeshes count |
| 0x34 | Name pointer |
| 0x48 | Second name pointer |
| 0x58 | Parent pivot index (-1 = root) |

Pivot transforms are applied translation-only: walk the parent chain and sum
the positions. Rotations are ignored in this simple exporter.

Each skinned mesh is `0x3C` bytes:

| Offset | Field |
| --- | --- |
| 0x00 | MeshBuffer pointer (self-relative) |
| 0x08 | Aux list 1 (texture-set refs) |
| 0x18 | Aux list 2 |
| 0x28 | Aux list 3 |

The first element of aux list 1 is the texture-set index for that submesh
(validated on `ram.model`: 0, 1, 2, 3).

`MeshBuffer`:

- `+0x0C` : VertexBuffer pointer
- `+0x10` : IndexBuffer pointer

`VertexBuffer`:

- `+0x00` : vertex count
- `+0x08` : FVF
- `+0x0C` : length in bytes
- `+0x10` : vertex data pointer (self-relative)
- `+0x14` : stride (`uint16`)

`IndexBuffer`:

- `+0x00` : index count
- `+0x08` : primitive type (5 = triangle strip)
- `+0x0C` : index data pointer (self-relative)
- indices are `uint16`

For `ram.model` all four submeshes use FVF `0x112`
(`XYZ | NORMAL | TEX1`) and stride 32:

| Vertex offset | Field |
| --- | --- |
| 0 | Position (3 floats) |
| 12 | Normal (3 floats) |
| 24 | UV (2 floats) |

All offsets are self-relative within the info buffer. Because the buffer is
contiguous, file offsets can be used directly: `target = field_addr + int32(field_addr)`.

## 6. Decode the textures

Texture assets are also top-level assets. Their header fields:

- `+0x1C` : bits per pixel
- `+0x20` : `TextureInfo` pointer (self-relative)
- `+0x28` : `GfxTexture` pointer (self-relative)

`GfxTexture`:

- `+0x0C` : resolution (width, height)
- `+0x14` : surface size (width, height)
- `+0x1C` : format
- `+0x28` : mipmap levels

Format `7` is DXT1. The asset's data buffer holds the full DXT1 mip chain, not
just the top level. Expected sizes:

- 128 x 256 DXT1, full chain: 21864 bytes
- 128 x 64 DXT1, full chain: 5480 bytes

For `ram.model` the four top-level texture assets were indices 937-940:
face, pants, shirt, shoes. Decode only the top mip level for the exporter.

Minimal DXT1 block decode:

```python
def rgb565(c):
    r = ((c >> 11) & 0x1F) * 255 // 31
    g = ((c >> 5) & 0x3F) * 255 // 63
    b = (c & 0x1F) * 255 // 31
    return r, g, b

# per 4x4 block: uint16 c0, uint16 c1, uint32 indices
# if c0 > c1: colors = c0, c1, 2/3*c0+1/3*c1, 1/3*c0+2/3*c1
# else:      colors = c0, c1, 1/2*(c0+c1), transparent
# each pixel uses 2 bits from indices
```

## 7. Export to OBJ

`tools/main_model.py` automates the whole pipeline (asset-table rebuild,
model decode, texture decode, OBJ/MTL export and preview):

```bash
# list assets, optionally filtered
python3 tools/main_model.py list /tmp/naz-out/.../shared/overdose.main --filter ram

# export model + textures
python3 tools/main_model.py export /tmp/naz-out/.../shared/overdose.main \
    /data/characters/ram/ram.model --output /tmp/ram-export

# render a three-view textured preview
python3 tools/main_model.py preview /tmp/naz-out/.../shared/overdose.main \
    /data/characters/ram/ram.model --output /tmp/ram-preview.png
```

The exporter writes `ram.obj`, `ram.mtl` and the decoded texture PNGs. OBJ
UVs are written with `v` flipped (`1 - v`) for the usual bottom-left OBJ/Blender
convention; the preview samples the texture with the raw D3D UVs.

`tools/main_model_viewer.py` is the interactive version (pygame + numpy +
Pillow). It reads the game's `blocks.naz` directly by default, extracts the
`shared/overdose.main` entry to a temporary file, and opens a 3D window:

```bash
python3 tools/main_model_viewer.py --model ram.model
# or point it at another archive / already-extracted block
python3 tools/main_model_viewer.py --naz ".../blocks.naz" --main-entry shared/overdose.main --model PickUp.model
python3 tools/main_model_viewer.py --main /tmp/naz-out/.../overdose.main --model ram.model
```

Controls: left drag rotates, right drag pans, wheel zooms, `N`/`P` cycle
models, `T` toggles textures, `R` resets the camera, `S` saves a screenshot,
`Q`/`Esc` quits. For headless testing:

```bash
SDL_VIDEODRIVER=dummy python3 tools/main_model_viewer.py \
    --model ram.model --screenshot /tmp/view.png --frames 1
```

The manual steps below are what the tool implements, kept for reference.


For each submesh:

1. Read vertices, applying the summed pivot translation.
2. Read UVs from vertex offset 24.
3. Convert triangle strips to triangles, alternating winding every other
   triangle.
4. Emit `v`, `vt` and `f` lines. Keep the texture-set index per face (a
   comment or separate material group) so the textures can be assigned
   later.

Keep the texture-set index per group, for example:

```
usemtl ram_face_arms_teeth
```

with a matching `.mtl` that points at the decoded texture.

## 8. Applying the textures

In Blender or 3ds Max:

1. Import the OBJ. UVs are already present.
2. Create one material per texture set and load the decoded texture
   (PNG or DDS).
3. Assign each material to the corresponding face group.

For GTA:

- mesh: OBJ -> Blender/3ds Max -> DFF (e.g. Kam's GTA scripts)
- texture: DDS/PNG -> TXD (Magic.TXD or TXD Workshop)

## 9. Caveats

- This exporter uses joint translations only. Rotated pivots will be wrong,
  and skinning is rigid (each submesh follows its pivot) rather than smooth.
- Texture-set assignment comes from aux list 1. It was validated for
  `ram.model` but should be checked on other models.
- UVs are wrapped with `u % 1`, `v % 1` when sampling.
- The engine's built-in property checksum still differs from `0xE99606BA`;
  this is non-fatal for loading.
- Do not redistribute extracted game assets.
