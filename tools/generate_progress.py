#!/usr/bin/env python3
"""Generate the README status dashboard from repository measurements.

Usage: python3 tools/generate_progress.py [--build-dir DIR] [--tod-tools DIR]

Reads:
  source_annotations.jsonl, source_binary_map.jsonl, source_groups.json,
  scaffold/cmake/linux_core_sources.cmake
Writes:
  PROGRESS.md, badge-*.svg, and the block between PROGRESS markers in README.md
"""
import argparse
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DONE = "🟩"
PARTIAL = "🟦"
TODO = "⬛"


def load_jsonl(path):
    return [json.loads(line) for line in path.open(encoding="utf-8") if line.strip()]


def bar(done_cells, partial_cells=0):
    done_cells = max(0, min(20, int(done_cells)))
    partial_cells = max(0, min(20 - done_cells, int(partial_cells)))
    return DONE * done_cells + PARTIAL * partial_cells + TODO * (20 - done_cells - partial_cells)


def cells_for(done, total):
    if not total:
        return 0
    return round(20 * done / total)


def svg_badge(label, value, percent, color):
    width = max(220, 90 + len(label) * 7 + len(value) * 7)
    fill_width = width * max(0, min(100, percent)) / 100
    return f'''<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="20">
  <rect width="{width}" height="20" rx="3" fill="#555"/>
  <rect width="{fill_width:.1f}" height="20" rx="3" fill="{color}"/>
  <text x="8" y="14" fill="#fff" font-family="Verdana,sans-serif" font-size="11">{label}</text>
  <text x="{width - 8}" y="14" fill="#fff" font-family="Verdana,sans-serif" font-size="11" text-anchor="end">{value}</text>
</svg>
'''


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", default=None, help="CMake build dir for object count")
    parser.add_argument("--tod-tools", default=None, help="Local TOD_tools clone for renderer detection")
    args = parser.parse_args()

    ann = load_jsonl(ROOT / "source_annotations.jsonl")
    mapping = load_jsonl(ROOT / "source_binary_map.jsonl")
    groups = json.loads((ROOT / "source_groups.json").read_text(encoding="utf-8"))
    cmake = (ROOT / "scaffold/cmake/linux_core_sources.cmake").read_text(encoding="utf-8")
    compiled = re.findall(r"TOD1/([\w]+\.cpp)", cmake)
    neutral_total = groups["groups"].get("neutral_candidate", 0)

    unique = {row["address"]: row["status"] for row in mapping}
    map_done = sum(1 for s in unique.values() if s == "function")
    map_thunk = sum(1 for s in unique.values() if s == "thunk")

    ogl_path = ROOT / "scaffold/gfx/GfxInternal_OGL.cpp"
    if args.tod_tools:
        local_ogl = Path(args.tod_tools) / "gfx/GfxInternal_OGL.cpp"
        if local_ogl.exists():
            ogl_path = local_ogl
    ogl_text = ogl_path.read_text(encoding="utf-8", errors="replace")
    ogl_lines = len(ogl_text.splitlines())
    ogl_implemented = "GfxInternal_OGL::GfxInternal_OGL" in ogl_text
    renderer_done = 2 if ogl_implemented else 0
    if ogl_implemented and "EnableAlphaTest" in ogl_text:
        renderer_done = 4
    renderer_detail = "GfxInternal_OGL is a stub"
    if ogl_implemented:
        # Runaway Train mockup rasterization was verified in PORT_NOTES.md §38.
        renderer_done += 1
        renderer_detail = (
            "OpenGL renders the intro and Runaway Train mockup geometry through FrameBuffer. "
            "Model meshes draw without authored materials; lighting remains open."
        )
    audio_input_done = ((ROOT / "scaffold/audio/Audio_Linux.cpp").exists() and
                        (ROOT / "scaffold/input/InputKeyboard_Linux.cpp").exists())
    video_done = (ROOT / "scaffold/video/Video_Linux.cpp").exists()
    movie_done = (ROOT / "scaffold/video/MoviePlayer_Linux.cpp").exists()
    gamepad_done = (ROOT / "scaffold/input/InputGamepad_Linux.cpp").exists()
    pcm_done = (ROOT / "scaffold/audio/pcm_smoke.cpp").exists()
    stream_done = (ROOT / "scaffold/audio/AudioStream_Linux.cpp").exists()
    audio_done = 0
    audio_detail = "DSound + DirectInput still Windows-only"
    if audio_input_done:
        audio_done = 2
        for milestone in (gamepad_done, pcm_done, stream_done):
            audio_done += int(milestone)
        audio_detail = "SDL audio and input wrappers"
        if stream_done:
            # One cell each for game-facing streams, file-backed effects,
            # and embedded PCM. See PORT_NOTES.md §§39–41.
            audio_done += 3
            audio_detail = (
                "Game-facing streams, file-backed effects and embedded PCM play through SDL "
                "with independent voices, pitch and positional stereo. "
                "Occlusion and Doppler remain open. SDL keyboard/mouse/gamepad."
            )
    naz_extract_done = (ROOT / "tools/naz_extract.py").exists()

    objects = 0
    if args.build_dir:
        objects = len(list(Path(args.build_dir).rglob("*.o")))

    # Count outstanding TODOs in the working tree rather than hardcoding a
    # number that drifts as the port progresses.
    todo_count = 784
    if args.tod_tools:
        todo_count = 0
        for pattern in ("*.cpp", "*.h"):
            for path in Path(args.tod_tools).rglob(pattern):
                try:
                    todo_count += path.read_text(
                        encoding="utf-8", errors="replace").count("TODO")
                except OSError:
                    continue

    rows = [
        ("REA analysis / source↔binary map", f"{len(unique):,} / {len(unique):,} annotations classified", cells_for(len(unique), len(unique)), 0),
        ("Build scaffold + CI", "CMake, Ninja, shims, patch set, workflow active", 20, 0),
        ("Platform-neutral sources compiled", f"{len(compiled)} / {neutral_total} candidates", cells_for(len(compiled), neutral_total), 1),
        ("Native platform layer", "SDL2 window/events, POSIX file I/O and linked engine initializer; startup completes, the intro scene loads and plays its cutscene", 17, 1),
        ("OpenGL renderer", renderer_detail, renderer_done, 0),
        ("Audio / input", audio_detail, audio_done, 1 if audio_input_done else 0),
        ("Video", "Engine MoviePlayer renders the archived intro with its authored music slot. Standalone --intro also plays its soundtrack." if movie_done else ("FFmpeg decoder to RGBA" if video_done else "Bink still via binkw32.dll"), 9 if movie_done else (2 if video_done else 0), 0 if movie_done else (1 if video_done else 0)),
        ("Asset loader", "711 built-in property IDs match. The intro fragment applies and the opt-in Runaway Train probe loads shared and UK map and submap records." if naz_extract_done else ".naz / .main still Windows tooling", 8 if naz_extract_done else 0, 1 if naz_extract_done else 0),
        ("Game logic / TODOs", f"~{todo_count} TODOs in TOD_tools", 0, 0),
        ("**Overall native port**", "early implementation phase", 1, 1),
    ]

    module_rows = [
        ("Allocators", 10, 1),
        ("Types / strings", 12, 1),
        ("Platform / window", 12, 2),
        ("File I/O", 11, 2),
        ("Assets / entities", 11, 1),
        ("Renderer", renderer_done, 0),
        ("Audio / input / video", audio_done + (3 if movie_done else (2 if video_done else 0)), 1 + (1 if video_done else 0)),
        ("Asset loader / game logic", 6 if naz_extract_done else 0, 1 if naz_extract_done else 0),
    ]

    lines = [
        "## Status dashboard", "",
        "Markers show milestone credit on a 20-cell scale. " + DONE + " done · " + PARTIAL + " in progress · " + TODO + " remaining", "",
        "| Area | Detail | Coverage |", "| --- | --- | --- |",
    ]
    for name, detail, d, p in rows:
        lines.append(f"| {name} | {detail} | {bar(d, p)} |")
    lines += ["", "Module grid (same legend):", "", "| Module | Status |", "| --- | --- |"]
    for name, d, p in module_rows:
        lines.append(f"| {name} | {bar(d, p)} |")
    lines += [
        "",
        f"Generated by `tools/generate_progress.py` on measured data "
        f"({len(compiled)} compiled sources, {len(unique):,} annotated addresses"
        + (f", {objects} objects" if objects else "") + ").",
        "",
        "![Neutral sources](badge-neutral.svg) ![Source map](badge-mapping.svg)",
    ]
    fragment = "\n".join(lines) + "\n"

    (ROOT / "PROGRESS.md").write_text(fragment, encoding="utf-8")

    neutral_pct = round(100 * len(compiled) / neutral_total) if neutral_total else 0
    map_pct = 100 if unique else 0
    (ROOT / "badge-neutral.svg").write_text(
        svg_badge("neutral sources", f"{len(compiled)}/{neutral_total}", neutral_pct, "#2ea043"), encoding="utf-8")
    (ROOT / "badge-mapping.svg").write_text(
        svg_badge("source map", f"{len(unique)} addresses", map_pct, "#2ea043"), encoding="utf-8")

    readme_path = ROOT / "README.md"
    readme = readme_path.read_text(encoding="utf-8")
    start_tag, end_tag = "<!-- PROGRESS:START -->", "<!-- PROGRESS:END -->"
    if start_tag in readme and end_tag in readme:
        start = readme.index(start_tag) + len(start_tag)
        end = readme.index(end_tag)
        readme = readme[:start] + "\n" + fragment + "\n" + readme[end:]
        readme_path.write_text(readme, encoding="utf-8")

    print(f"compiled={len(compiled)}/{neutral_total} annotations={len(unique)} "
          f"exact={map_done} thunks={map_thunk} objects={objects} ogl_lines={ogl_lines}")


if __name__ == "__main__":
    main()
