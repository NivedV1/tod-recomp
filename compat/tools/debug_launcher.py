#!/usr/bin/env python3
"""Simple GUI launcher for the Total Overdose compatibility layer.

Lets you pick the tod_compat binary, game executable, renderer, resolution,
fullscreen mode, Ghost Rider mode, mission and TOD_COMPAT_* environment
variables, shows the exact command that will be run, and launches the game with
a live log window.

Usage:
    python3 compat/tools/debug_launcher.py
    python3 compat/tools/debug_launcher.py --print-command
    python3 compat/tools/debug_launcher.py --selftest
"""
import json
import os
import re
import shlex
import signal
import subprocess
import sys
import time
from dataclasses import dataclass, field
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
WORKSPACE_ROOT = REPO_ROOT.parent

DEFAULT_COMPAT_BINARY = str(WORKSPACE_ROOT / "build-option-b" / "tod_compat")
DEFAULT_GAME_EXE = str(WORKSPACE_ROOT / "TOD-GOG.exe")
DEFAULT_WORKING_DIR = str(
    WORKSPACE_ROOT / "Program Files" / "Eidos" / "Total Overdose"
)
DEFAULT_CONFIG_PATH = Path.home() / ".config" / "tod_debug_launcher.json"

FALLBACK_RESOLUTIONS = [
    "640x480",
    "800x600",
    "1024x768",
    "1280x1024",
    "1600x1200",
    "1280x720",
    "1366x768",
    "1440x900",
    "1600x900",
    "1920x1080",
    "1920x1200",
    "2560x1440",
]

FALLBACK_MISSIONS = [
    (0, "MM010_ErnestoCruz"),
    (1, "MM013_TommyCruz"),
    (2, "InterMission_AFTER_Tommy"),
    (3, "MM020_ContactMarco"),
    (4, "InterMission_AFTER_Marco"),
    (5, "MM030_SmashTheStash"),
    (6, "MM032_GetTheCar"),
    (7, "InterMission_AFTER_GetTheCar"),
    (8, "MM040_GetTheTrucks"),
    (9, "InterMission_AFTER_GetTheTrucks"),
    (10, "MM050_EscortTheTrucks"),
    (11, "MM055_Ambush"),
    (12, "MM058_Escape"),
    (13, "InterMission_AFTER_Escape"),
    (14, "MM061_ElMachoBarMeeting"),
    (16, "MM066_BrakeIntoSafe"),
    (17, "InterMission_AFTER_BreakIntoSafe"),
    (18, "MM070_ElvezCardealer"),
    (19, "InterMission_AFTER_Elvez"),
    (20, "MM075_Hacienda"),
    (21, "MM080_HighwayBridge"),
    (22, "InterMission_AFTER_Bridge"),
    (23, "MM090_GetMilitaryInfo"),
    (24, "MM092_EscapeJungle"),
    (25, "InterMission_AFTER_Jungle"),
    (26, "MM100_GetToTheDEAHQ"),
    (27, "MM110_DEAHQVault"),
    (28, "MM120_RunawayTrain"),
    (30, "ARCADE_CHALLENGE_02"),
    (33, "ARCADE_CHALLENGE_03"),
    (55, "ARCADE_CHALLENGE_04"),
    (35, "ARCADE_CHALLENGE_05"),
    (38, "ARCADE_CHALLENGE_06"),
    (59, "ARCADE_CHALLENGE_07"),
    (31, "ARCADE_CHALLENGE_08"),
    (37, "ARCADE_CHALLENGE_09"),
    (60, "ARCADE_CHALLENGE_10"),
    (44, "ARCADE_CHALLENGE_11"),
    (41, "ARCADE_CHALLENGE_12"),
    (39, "ARCADE_CHALLENGE_13"),
    (67, "ARCADE_CHALLENGE_14"),
    (36, "ARCADE_CHALLENGE_15"),
    (58, "ARCADE_CHALLENGE_16"),
    (49, "ARCADE_CHALLENGE_17"),
    (68, "ARCADE_CHALLENGE_18"),
    (63, "ARCADE_CHALLENGE_19"),
    (47, "ARCADE_CHALLENGE_20"),
    (46, "ARCADE_CHALLENGE_21"),
    (32, "ARCADE_CHALLENGE_22"),
    (45, "ARCADE_CHALLENGE_23"),
    (56, "ARCADE_CHALLENGE_24"),
    (65, "ARCADE_CHALLENGE_25"),
    (50, "ARCADE_CHALLENGE_26"),
    (54, "ARCADE_CHALLENGE_27"),
    (66, "ARCADE_CHALLENGE_28"),
    (34, "ARCADE_CHALLENGE_29"),
    (42, "ARCADE_CHALLENGE_30"),
    (62, "ARCADE_CHALLENGE_31"),
    (40, "ARCADE_CHALLENGE_32"),
    (48, "ARCADE_CHALLENGE_33"),
    (69, "ARCADE_CHALLENGE_34"),
    (64, "ARCADE_CHALLENGE_01"),
    (70, "Tutorial_01"),
]

RENDERERS = ["", "auto", "software", "opengl", "vulkan"]

BOOL_ENV_VARS = [
    "TOD_COMPAT_BINK_FAST",
    "TOD_COMPAT_SHOW_FPS",
    "TOD_COMPAT_NO_GPU_DRAW",
    "TOD_COMPAT_SKIP_RASTER",
    "TOD_COMPAT_DISABLE_DISPLAY",
    "TOD_COMPAT_DEBUG_OUTPUT",
    "TOD_COMPAT_D3D9_TRACE",
    "TOD_COMPAT_GAME_TRACE",
    "TOD_COMPAT_INPUT_TRACE",
    "TOD_COMPAT_SCREENSHOT_FIRST",
]

VALUE_ENV_VARS = [
    "TOD_COMPAT_SCREENSHOT_DIR",
    "TOD_COMPAT_SCREENSHOT_EVERY",
    "SDL_VIDEODRIVER",
    "SDL_AUDIODRIVER",
]

# Environment variables the launcher owns. Inherited copies are removed before
# applying the GUI choices so unchecking a box really disables the option.
MANAGED_ENV_VARS = set(BOOL_ENV_VARS) | set(VALUE_ENV_VARS) | {
    "TOD_COMPAT_RENDERER",
}


def discover_supported_resolutions():
    try:
        text = (REPO_ROOT / "compat" / "include" / "resolution.h").read_text(
            encoding="utf-8"
        )
        block = text.split("kSupportedResolutions[] = {", 1)[1].split("};", 1)[0]
        values = [
            "%sx%s" % (width, height)
            for width, height in re.findall(
                r"\{\s*(\d+)\s*,\s*(\d+)\s*\}", block
            )
        ]
        if values:
            return values
    except Exception:
        pass
    return list(FALLBACK_RESOLUTIONS)


def discover_missions():
    try:
        text = (REPO_ROOT / "compat" / "include" / "mission.h").read_text(
            encoding="utf-8"
        )
        values = [
            (int(index), name)
            for name, index in re.findall(
                r'\{\s*"([^"]+)"\s*,\s*(\d+)\s*\}', text
            )
        ]
        if values:
            return values
    except Exception:
        pass
    return list(FALLBACK_MISSIONS)


@dataclass
class LaunchConfig:
    compat_binary: str = DEFAULT_COMPAT_BINARY
    game_exe: str = DEFAULT_GAME_EXE
    working_dir: str = DEFAULT_WORKING_DIR
    run: bool = True
    show_fps: bool = False
    fullscreen: bool = False
    ghost_rider: bool = False
    renderer: str = ""
    resolution: str = ""
    mission: str = ""
    extra_args: str = ""
    env_bools: dict = field(default_factory=dict)
    env_values: dict = field(default_factory=dict)
    config_path: str = str(DEFAULT_CONFIG_PATH)

    def to_dict(self):
        return {
            "compat_binary": self.compat_binary,
            "game_exe": self.game_exe,
            "working_dir": self.working_dir,
            "run": self.run,
            "show_fps": self.show_fps,
            "fullscreen": self.fullscreen,
            "ghost_rider": self.ghost_rider,
            "renderer": self.renderer,
            "resolution": self.resolution,
            "mission": self.mission,
            "extra_args": self.extra_args,
            "env_bools": dict(self.env_bools),
            "env_values": dict(self.env_values),
        }

    @staticmethod
    def from_dict(data):
        cfg = LaunchConfig()
        if not isinstance(data, dict):
            return cfg
        for key in (
            "compat_binary",
            "game_exe",
            "working_dir",
            "renderer",
            "resolution",
            "mission",
            "extra_args",
        ):
            value = data.get(key)
            if isinstance(value, str):
                setattr(cfg, key, value)
        for key in ("run", "show_fps", "fullscreen", "ghost_rider"):
            value = data.get(key)
            if isinstance(value, bool):
                setattr(cfg, key, value)
        bools = data.get("env_bools")
        if isinstance(bools, dict):
            cfg.env_bools = {
                str(k): bool(v) for k, v in bools.items() if isinstance(v, bool)
            }
        values = data.get("env_values")
        if isinstance(values, dict):
            cfg.env_values = {
                str(k): str(v) for k, v in values.items() if isinstance(v, str)
            }
        return cfg


def load_config(path=None):
    cfg = LaunchConfig()
    target = Path(path) if path else Path(cfg.config_path)
    cfg.config_path = str(target)
    try:
        cfg = LaunchConfig.from_dict(json.loads(target.read_text(encoding="utf-8")))
        cfg.config_path = str(target)
    except Exception:
        pass
    return cfg


def save_config(cfg):
    try:
        target = Path(cfg.config_path)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(
            json.dumps(cfg.to_dict(), indent=2, sort_keys=True) + "\n",
            encoding="utf-8",
        )
    except Exception:
        pass


def build_command(cfg):
    cmd = [cfg.compat_binary]
    if cfg.run:
        cmd.append("--run")
    if cfg.show_fps:
        cmd.append("--show-fps")
    if cfg.renderer:
        cmd.append("--renderer=" + cfg.renderer)
    if cfg.resolution:
        cmd.append("--resolution=" + cfg.resolution)
    if cfg.fullscreen:
        cmd.append("--fullscreen")
    if cfg.ghost_rider:
        cmd.append("--ghost-rider")
    if cfg.mission:
        cmd.append("--mission=" + cfg.mission)
    if cfg.extra_args.strip():
        cmd.extend(shlex.split(cfg.extra_args))
    cmd.append(cfg.game_exe)
    return cmd


def build_env_overrides(cfg):
    """Returns only the environment variables controlled by the launcher."""
    overrides = {}
    for name in BOOL_ENV_VARS:
        if cfg.env_bools.get(name):
            overrides[name] = "1"
    for name in VALUE_ENV_VARS:
        value = cfg.env_values.get(name, "")
        if value:
            overrides[name] = value
    return overrides


def build_environment(cfg, base=None):
    env = dict(os.environ if base is None else base)
    for name in MANAGED_ENV_VARS:
        env.pop(name, None)
    env.update(build_env_overrides(cfg))
    return env


def format_preview(cfg):
    lines = []
    if cfg.working_dir:
        lines.append("cd " + shlex.quote(cfg.working_dir))
    overrides = build_env_overrides(cfg)
    env_prefix = " ".join(
        "%s=%s" % (name, shlex.quote(value))
        for name, value in overrides.items()
    )
    command = " ".join(shlex.quote(part) for part in build_command(cfg))
    lines.append((env_prefix + " " if env_prefix else "") + command)
    return "\n".join(lines)


class DebugLauncher:
    def __init__(self, root, cfg):
        import tkinter as tk
        from tkinter import ttk

        self.tk = tk
        self.ttk = ttk
        self.root = root
        self.cfg = cfg
        self.process = None
        self.log_path = None
        self.log_file = None
        self.log_offset = 0
        self.log_lines = []
        self.poll_id = None

        root.title("Total Overdose Debug Launcher")
        root.minsize(880, 600)
        try:
            from tkinter import font as tkfont
            for font_name in ("TkDefaultFont", "TkTextFont", "TkHeadingFont"):
                tkfont.nametofont(font_name).configure(size=9)
        except Exception:
            pass

        self.compat_var = tk.StringVar(value=cfg.compat_binary)
        self.exe_var = tk.StringVar(value=cfg.game_exe)
        self.cwd_var = tk.StringVar(value=cfg.working_dir)
        self.run_var = tk.BooleanVar(value=cfg.run)
        self.show_fps_var = tk.BooleanVar(value=cfg.show_fps)
        self.fullscreen_var = tk.BooleanVar(value=cfg.fullscreen)
        self.ghost_rider_var = tk.BooleanVar(value=cfg.ghost_rider)
        self.renderer_var = tk.StringVar(value=cfg.renderer)
        self.resolution_var = tk.StringVar(value=cfg.resolution)
        self.mission_var = tk.StringVar(value=cfg.mission)
        self.extra_args_var = tk.StringVar(value=cfg.extra_args)
        self.resolutions = discover_supported_resolutions()
        self.missions = discover_missions()
        self.mission_display_by_name = {
            name: "%d: %s" % (index, name) for index, name in self.missions
        }
        self.mission_name_by_index = {index: name for index, name in self.missions}
        self.mission_name_by_display = {
            display: name
            for name, display in self.mission_display_by_name.items()
        }
        mission_display = "(default / New Game)"
        if cfg.mission:
            mission_name = cfg.mission
            if mission_name.isdigit():
                mission_name = self.mission_name_by_index.get(int(mission_name), "")
            if mission_name in self.mission_display_by_name:
                mission_display = self.mission_display_by_name[mission_name]
            else:
                mission_display = "(custom) " + cfg.mission
                self.mission_name_by_display[mission_display] = cfg.mission
        self.mission_display_var = tk.StringVar(value=mission_display)
        self.bool_vars = {
            name: tk.BooleanVar(value=bool(cfg.env_bools.get(name)))
            for name in BOOL_ENV_VARS
        }
        self.value_vars = {
            name: tk.StringVar(value=cfg.env_values.get(name, ""))
            for name in VALUE_ENV_VARS
        }
        self.status_var = tk.StringVar(value="Ready.")
        self.preview_var = tk.StringVar(value="")

        main = ttk.Frame(root, padding=6)
        main.pack(fill="both", expand=True)
        main.columnconfigure(0, weight=1)

        files = ttk.LabelFrame(main, text="Files", padding=4)
        files.grid(row=0, column=0, sticky="ew", pady=(0, 4))
        files.columnconfigure(1, weight=1)
        self._add_path_row(files, 0, "tod_compat binary", self.compat_var, "file")
        self._add_path_row(files, 1, "Game executable", self.exe_var, "file")
        self._add_path_row(files, 2, "Working directory", self.cwd_var, "dir")

        options = ttk.LabelFrame(main, text="Options", padding=4)
        options.grid(row=1, column=0, sticky="ew", pady=(0, 4))
        options.columnconfigure(1, weight=1)
        ttk.Checkbutton(options, text="--run (execute the image)", variable=self.run_var).grid(row=0, column=0, sticky="w")
        ttk.Checkbutton(options, text="--show-fps (FPS overlay + log)", variable=self.show_fps_var).grid(row=0, column=1, sticky="w")
        ttk.Checkbutton(options, text="--fullscreen (fullscreen desktop)", variable=self.fullscreen_var).grid(row=0, column=2, sticky="w")
        ttk.Checkbutton(options, text="--ghost-rider (built-in)", variable=self.ghost_rider_var).grid(row=0, column=3, sticky="w")

        ttk.Label(options, text="Renderer (--renderer=NAME)").grid(row=1, column=0, sticky="w", pady=(4, 0))
        ttk.Combobox(options, textvariable=self.renderer_var, state="readonly", values=RENDERERS).grid(row=1, column=1, sticky="ew", pady=(4, 0))

        ttk.Label(options, text="Resolution (--resolution=WxH)").grid(row=2, column=0, sticky="w", pady=(4, 0))
        ttk.Combobox(options, textvariable=self.resolution_var, state="readonly", values=[""] + self.resolutions).grid(row=2, column=1, sticky="ew", pady=(4, 0))

        ttk.Label(options, text="Mission (--mission=NAME|INDEX)").grid(row=3, column=0, sticky="w", pady=(4, 0))
        mission_values = ["(default / New Game)"] + [
            self.mission_display_by_name[n] for _, n in self.missions
        ]
        if self.mission_display_var.get() not in mission_values:
            mission_values.append(self.mission_display_var.get())
        ttk.Combobox(options, textvariable=self.mission_display_var, state="readonly", values=mission_values).grid(row=3, column=1, sticky="ew", pady=(4, 0))

        ttk.Label(options, text="Extra arguments").grid(row=4, column=0, sticky="w", pady=(4, 0))
        ttk.Entry(options, textvariable=self.extra_args_var).grid(row=4, column=1, sticky="ew", pady=(4, 0))

        env_frame = ttk.LabelFrame(main, text="Environment variables", padding=4)
        env_frame.grid(row=2, column=0, sticky="ew", pady=(0, 4))
        env_frame.columnconfigure(1, weight=1)
        env_frame.columnconfigure(4, weight=1)
        for i, name in enumerate(BOOL_ENV_VARS):
            ttk.Checkbutton(env_frame, text=name, variable=self.bool_vars[name]).grid(row=i // 2, column=(i % 2) * 2, columnspan=2, sticky="w")
        value_rows = [
            ("TOD_COMPAT_SCREENSHOT_DIR", None),
            ("TOD_COMPAT_SCREENSHOT_EVERY", "SDL_VIDEODRIVER"),
            ("SDL_AUDIODRIVER", None),
        ]
        row = (len(BOOL_ENV_VARS) + 1) // 2
        for left, right in value_rows:
            ttk.Label(env_frame, text=left).grid(row=row, column=0, sticky="w", pady=(2, 0))
            ttk.Entry(env_frame, textvariable=self.value_vars[left]).grid(row=row, column=1, sticky="ew", padx=(4, 4), pady=(2, 0))
            if left == "TOD_COMPAT_SCREENSHOT_DIR":
                ttk.Button(env_frame, text="Browse...", command=self._browse_screenshot_dir).grid(row=row, column=2, padx=(0, 6), pady=(2, 0))
            if right:
                ttk.Label(env_frame, text=right).grid(row=row, column=3, sticky="w", pady=(2, 0))
                ttk.Entry(env_frame, textvariable=self.value_vars[right]).grid(row=row, column=4, sticky="ew", padx=(4, 0), pady=(2, 0))
            row += 1

        preview_frame = ttk.LabelFrame(main, text="Command preview", padding=4)
        preview_frame.grid(row=3, column=0, sticky="ew", pady=(0, 4))
        preview_frame.columnconfigure(0, weight=1)
        self.preview_text = tk.Text(preview_frame, height=3, wrap="word", font=("TkFixedFont", 9))
        self.preview_text.grid(row=0, column=0, sticky="ew")
        self.preview_text.configure(state="disabled")

        buttons = ttk.Frame(main)
        buttons.grid(row=4, column=0, sticky="ew", pady=(0, 4))
        self.launch_button = ttk.Button(buttons, text="Launch", command=self.launch)
        self.launch_button.pack(side="left")
        self.kill_button = ttk.Button(buttons, text="Kill", command=self.kill, state="disabled")
        self.kill_button.pack(side="left", padx=(6, 0))
        ttk.Button(buttons, text="Copy command", command=self.copy_command).pack(side="left", padx=(6, 0))
        ttk.Label(buttons, textvariable=self.status_var).pack(side="left", padx=(12, 0))

        log_frame = ttk.LabelFrame(main, text="Log (live output, last 2000 lines)", padding=4)
        log_frame.grid(row=5, column=0, sticky="nsew")
        main.rowconfigure(5, weight=1)
        log_frame.columnconfigure(0, weight=1)
        log_frame.rowconfigure(0, weight=1)
        self.log_text = tk.Text(log_frame, height=4, wrap="word", font=("TkFixedFont", 8), state="disabled")
        self.log_text.grid(row=0, column=0, sticky="nsew")
        scroll = ttk.Scrollbar(log_frame, orient="vertical", command=self.log_text.yview)
        scroll.grid(row=0, column=1, sticky="ns")
        self.log_text.configure(yscrollcommand=scroll.set)

        for var in (
            self.compat_var, self.exe_var, self.cwd_var, self.run_var,
            self.show_fps_var, self.fullscreen_var, self.ghost_rider_var,
            self.renderer_var, self.resolution_var, self.mission_display_var,
            self.extra_args_var,
        ):
            var.trace_add("write", lambda *_args: self.refresh_preview())
        for var in list(self.bool_vars.values()) + list(self.value_vars.values()):
            var.trace_add("write", lambda *_args: self.refresh_preview())
        self.refresh_preview()
        root.update_idletasks()
        width = min(max(root.winfo_reqwidth(), 880), max(root.winfo_screenwidth() - 80, 640))
        height = min(max(root.winfo_reqheight(), 600), max(root.winfo_screenheight() - 120, 480))
        root.geometry("%dx%d" % (width, height))
        root.protocol("WM_DELETE_WINDOW", self.on_close)

    def _add_path_row(self, parent, row, label, var, kind):
        self.ttk.Label(parent, text=label).grid(row=row, column=0, sticky="w")
        self.ttk.Entry(parent, textvariable=var).grid(row=row, column=1, sticky="ew", padx=(6, 4), pady=2)
        self.ttk.Button(parent, text="Browse...", command=lambda: self._browse(var, kind)).grid(row=row, column=2, pady=2)

    def _browse(self, var, kind):
        from tkinter import filedialog

        if kind == "dir":
            value = filedialog.askdirectory(initialdir=var.get() or str(Path.home()))
        else:
            value = filedialog.askopenfilename(initialdir=str(Path(var.get()).parent) if var.get() else str(Path.home()))
        if value:
            var.set(value)

    def _browse_screenshot_dir(self):
        from tkinter import filedialog

        var = self.value_vars["TOD_COMPAT_SCREENSHOT_DIR"]
        value = filedialog.askdirectory(initialdir=var.get() or "/tmp/opencode")
        if value:
            var.set(value)

    def collect_config(self):
        cfg = LaunchConfig()
        cfg.compat_binary = self.compat_var.get().strip()
        cfg.game_exe = self.exe_var.get().strip()
        cfg.working_dir = self.cwd_var.get().strip()
        cfg.run = bool(self.run_var.get())
        cfg.show_fps = bool(self.show_fps_var.get())
        cfg.fullscreen = bool(self.fullscreen_var.get())
        cfg.ghost_rider = bool(self.ghost_rider_var.get())
        cfg.renderer = self.renderer_var.get()
        cfg.resolution = self.resolution_var.get()
        display = self.mission_display_var.get()
        cfg.mission = self.mission_name_by_display.get(display, "") if display else ""
        cfg.extra_args = self.extra_args_var.get().strip()
        cfg.env_bools = {name: bool(var.get()) for name, var in self.bool_vars.items()}
        cfg.env_values = {name: var.get().strip() for name, var in self.value_vars.items()}
        cfg.config_path = self.cfg.config_path
        return cfg

    def refresh_preview(self):
        cfg = self.collect_config()
        preview = format_preview(cfg)
        self.preview_text.configure(state="normal")
        self.preview_text.delete("1.0", "end")
        self.preview_text.insert("1.0", preview)
        self.preview_text.configure(state="disabled")
        self.preview_var.set(preview)

    def copy_command(self):
        self.root.clipboard_clear()
        self.root.clipboard_append(self.preview_var.get())
        self.status_var.set("Command copied to clipboard.")

    def append_log(self, text):
        if not text:
            return
        self.log_text.configure(state="normal")
        self.log_text.insert("end", text)
        if not text.endswith("\n"):
            self.log_text.insert("end", "\n")
        self._trim_log()
        self.log_text.configure(state="disabled")
        self.log_text.see("end")

    def _trim_log(self):
        try:
            lines = int(str(self.log_text.index("end-1c")).split(".")[0])
            if lines > 2200:
                self.log_text.delete("1.0", "%d.0" % (lines - 2000))
        except Exception:
            pass

    def launch(self):
        from tkinter import messagebox

        if self.process is not None and self.process.poll() is None:
            messagebox.showinfo("Already running", "The game is already running. Use Kill first.")
            return
        cfg = self.collect_config()
        self.cfg = cfg
        if not cfg.compat_binary or not Path(cfg.compat_binary).is_file():
            messagebox.showerror("Missing binary", "tod_compat binary not found:\n" + cfg.compat_binary)
            return
        if not cfg.game_exe or not Path(cfg.game_exe).is_file():
            messagebox.showerror("Missing game executable", "Game executable not found:\n" + cfg.game_exe)
            return
        if cfg.working_dir and not Path(cfg.working_dir).is_dir():
            messagebox.showerror("Missing working directory", "Working directory not found:\n" + cfg.working_dir)
            return
        try:
            if cfg.extra_args.strip():
                shlex.split(cfg.extra_args)
        except ValueError as exc:
            messagebox.showerror("Invalid extra arguments", str(exc))
            return
        command = build_command(cfg)
        env = build_environment(cfg)
        save_config(cfg)
        log_path = Path("/tmp/opencode/debug_launcher_%d.log" % int(time.time()))
        log_path.parent.mkdir(parents=True, exist_ok=True)
        self.log_path = log_path
        self.log_offset = 0
        self.log_lines = []
        self.log_text.configure(state="normal")
        self.log_text.delete("1.0", "end")
        self.log_text.configure(state="disabled")
        self.append_log("$ " + format_preview(cfg) + "\n")
        try:
            self.log_file = open(log_path, "w", encoding="utf-8", errors="replace")
        except Exception as exc:
            messagebox.showerror("Log error", str(exc))
            return
        try:
            self.process = subprocess.Popen(
                command,
                cwd=cfg.working_dir or None,
                env=env,
                stdout=self.log_file,
                stderr=subprocess.STDOUT,
                start_new_session=True,
            )
        except Exception as exc:
            self.log_file.close()
            self.log_file = None
            messagebox.showerror("Launch failed", str(exc))
            return
        self.launch_button.configure(state="disabled")
        self.kill_button.configure(state="normal")
        self.status_var.set("Running (PID %d) — log: %s" % (self.process.pid, log_path))
        self.poll_log()

    def _read_new_log(self):
        if self.log_path is None:
            return
        try:
            with open(self.log_path, "rb") as handle:
                handle.seek(self.log_offset)
                chunk = handle.read()
            if chunk:
                self.log_offset += len(chunk)
                text = chunk.decode("utf-8", "replace")
                self.log_text.configure(state="normal")
                self.log_text.insert("end", text)
                self._trim_log()
                self.log_text.configure(state="disabled")
                self.log_text.see("end")
        except Exception:
            pass

    def poll_log(self):
        self._read_new_log()
        if self.process is not None:
            rc = self.process.poll()
            if rc is not None:
                self._read_new_log()
                self.status_var.set("Exited with code %s" % rc)
                self.launch_button.configure(state="normal")
                self.kill_button.configure(state="disabled")
                if self.log_file is not None:
                    try:
                        self.log_file.close()
                    except Exception:
                        pass
                    self.log_file = None
                return
        self.root.after(200, self.poll_log)

    def kill(self):
        if self.process is None or self.process.poll() is not None:
            self.kill_button.configure(state="disabled")
            self.launch_button.configure(state="normal")
            return
        try:
            os.killpg(os.getpgid(self.process.pid), signal.SIGKILL)
        except Exception:
            try:
                self.process.kill()
            except Exception:
                pass
        try:
            self.process.wait(timeout=2)
        except Exception:
            pass
        self.status_var.set("Killed.")
        self.kill_button.configure(state="disabled")
        self.launch_button.configure(state="normal")

    def on_close(self):
        if self.process is not None and self.process.poll() is None:
            self.kill()
        save_config(self.collect_config())
        self.root.destroy()


def run_selftest():
    failures = 0

    def check(ok, what):
        nonlocal failures
        print(("PASS" if ok else "FAIL") + ": " + what)
        if not ok:
            failures += 1

    resolutions = discover_supported_resolutions()
    missions = discover_missions()
    check("1920x1080" in resolutions and "640x480" in resolutions,
          "resolution table contains expected modes (%d found)" % len(resolutions))
    check(any(i == 3 and n == "MM020_ContactMarco" for i, n in missions),
          "mission table contains MM020_ContactMarco at index 3 (%d found)" % len(missions))
    check(any(i == 64 and n == "ARCADE_CHALLENGE_01" for i, n in missions),
          "mission table contains ARCADE_CHALLENGE_01 at index 64")

    cfg = LaunchConfig(
        compat_binary="/tmp/bin/tod compat",
        game_exe="/tmp/game/TOD-GOG.exe",
        working_dir="/tmp/game dir",
        run=True,
        show_fps=True,
        fullscreen=True,
        ghost_rider=True,
        renderer="opengl",
        resolution="1366x768",
        mission="MM020_ContactMarco",
        env_bools={"TOD_COMPAT_BINK_FAST": True, "TOD_COMPAT_NO_GPU_DRAW": False},
        env_values={"TOD_COMPAT_SCREENSHOT_DIR": "/tmp/my shots", "SDL_VIDEODRIVER": "x11", "SDL_AUDIODRIVER": "dummy"},
    )
    cmd = build_command(cfg)
    check(cmd == [
        "/tmp/bin/tod compat", "--run", "--show-fps", "--renderer=opengl",
        "--resolution=1366x768", "--fullscreen", "--ghost-rider",
        "--mission=MM020_ContactMarco", "/tmp/game/TOD-GOG.exe",
    ], "command line built with all options in expected order")
    restored = LaunchConfig.from_dict(LaunchConfig(fullscreen=True, ghost_rider=True).to_dict())
    check(restored.fullscreen and restored.ghost_rider,
          "fullscreen and ghost rider options round-trip through the launcher config")
    default_cmd = build_command(LaunchConfig(compat_binary="b", game_exe="g"))
    check("--fullscreen" not in default_cmd and "--ghost-rider" not in default_cmd,
          "fullscreen and ghost rider options are omitted by default")
    no_run = LaunchConfig(compat_binary="b", game_exe="g", run=False)
    check(build_command(no_run) == ["b", "g"], "omitting --run works")
    extra = LaunchConfig(compat_binary="b", game_exe="g", extra_args="--foo bar")
    check(build_command(extra) == ["b", "--run", "--foo", "bar", "g"],
          "extra arguments are split with shlex")

    env = build_env_overrides(cfg)
    check(env.get("TOD_COMPAT_BINK_FAST") == "1", "enabled bool env is set to 1")
    check("TOD_COMPAT_NO_GPU_DRAW" not in env, "disabled bool env is omitted")
    check(env.get("TOD_COMPAT_SCREENSHOT_DIR") == "/tmp/my shots",
          "value env is passed through")
    base = {"TOD_COMPAT_SHOW_FPS": "1", "TOD_COMPAT_RENDERER": "vulkan", "KEEP_ME": "yes"}
    full_env = build_environment(LaunchConfig(env_bools={"TOD_COMPAT_SHOW_FPS": False}), base=base)
    check("TOD_COMPAT_SHOW_FPS" not in full_env,
          "inherited managed env var is removed when unchecked")
    check("TOD_COMPAT_RENDERER" not in full_env,
          "inherited TOD_COMPAT_RENDERER is removed (renderer uses --renderer)")
    check(full_env.get("KEEP_ME") == "yes", "unrelated env vars are preserved")

    preview = format_preview(cfg)
    check("cd '/tmp/game dir'" in preview, "preview quotes working directory")
    check("'/tmp/bin/tod compat'" in preview, "preview quotes binary path")
    check("TOD_COMPAT_BINK_FAST=1" in preview, "preview includes env overrides")
    check("TOD_COMPAT_SCREENSHOT_DIR='/tmp/my shots'" in preview,
          "preview quotes env values with spaces")
    check("--mission=MM020_ContactMarco" in preview,
          "preview includes mission option")

    if failures:
        print("%d selftest(s) failed" % failures)
        return 1
    print("all debug launcher selftests passed")
    return 0


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    config_path = None
    print_command = False
    selftest = False
    i = 0
    while i < len(argv):
        arg = argv[i]
        if arg == "--print-command":
            print_command = True
        elif arg == "--selftest":
            selftest = True
        elif arg == "--config" and i + 1 < len(argv):
            i += 1
            config_path = argv[i]
        elif arg.startswith("--config="):
            config_path = arg.split("=", 1)[1]
        elif arg in ("-h", "--help"):
            print(__doc__)
            return 0
        else:
            print("unknown argument: %s" % arg, file=sys.stderr)
            print(__doc__, file=sys.stderr)
            return 2
        i += 1

    if selftest:
        return run_selftest()
    cfg = load_config(config_path)
    if config_path:
        cfg.config_path = config_path
    if print_command:
        print(format_preview(cfg))
        return 0
    try:
        import tkinter as tk
    except Exception as exc:
        print("tkinter is required for the GUI: %s" % exc, file=sys.stderr)
        return 1
    root = tk.Tk()
    DebugLauncher(root, cfg)
    root.mainloop()
    return 0


if __name__ == "__main__":
    sys.exit(main())
