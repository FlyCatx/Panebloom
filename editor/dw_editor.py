#!/usr/bin/env python3
"""Minimal JSON editor for Desktop Widget.

The editor is deliberately a separate process: it edits widget.json, calls the
real host for validation, and never writes the host's runtime-state.json. The
host and editor therefore cannot silently overwrite each other's positions.
"""

from __future__ import annotations

import argparse
import copy
import json
import os
import shutil
import subprocess
import sys
import tempfile
import tkinter as tk
from pathlib import Path
from tkinter import messagebox, ttk

ANCHORS = [
    "top-left", "top", "top-center", "top-right",
    "left", "center-left", "center", "center-right", "right",
    "bottom-left", "bottom", "bottom-center", "bottom-right",
]
INPUT_MODES = ["none", "drag", "interactive", "local"]
WIDGET_TYPES = ["rect", "text", "clock", "image", "data", "plugin"]


def default_paths() -> tuple[Path, Path, Path]:
    root = Path(__file__).resolve().parent.parent
    return root / "config", root / "schemas", root / "panebloom.exe"


def load_json(path: Path) -> dict:
    with path.open("r", encoding="utf-8") as handle:
        return json.load(handle)


def atomic_write(path: Path, data: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    backup = path.with_suffix(path.suffix + ".bak")
    if path.exists():
        backup.write_bytes(path.read_bytes())
    fd, temporary = tempfile.mkstemp(prefix=path.name + ".", dir=str(path.parent))
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as handle:
            json.dump(data, handle, ensure_ascii=False, indent=2)
            handle.write("\n")
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


def run_host_validate(host: Path, config: Path, schemas: Path) -> tuple[bool, str]:
    if not host.exists():
        return False, f"host executable not found: {host}"
    with tempfile.TemporaryDirectory(prefix="dw-editor-validate-") as data_dir:
        command = [
            str(host),
            "--validate",
            "--config", str(config),
            "--schemas", str(schemas),
            "--data-dir", data_dir,
        ]
        completed = subprocess.run(
            command,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=30,
        )
        return completed.returncode == 0, completed.stdout


class Editor(tk.Tk):
    def __init__(self, config_dir: Path, schemas_dir: Path, host: Path) -> None:
        super().__init__()
        self.title("Desktop Widget editor 0.0.1")
        self.geometry("780x620")
        self.config_dir = config_dir
        self.schemas_dir = schemas_dir
        self.host = host
        self.widget_file = config_dir / "widget.json"
        self.document = load_json(self.widget_file)
        self.selection: int | None = None
        self._build()
        self.refresh_list()

    def _build(self) -> None:
        left = ttk.Frame(self, padding=8)
        left.pack(side=tk.LEFT, fill=tk.Y)
        self.listbox = tk.Listbox(left, width=26, exportselection=False)
        self.listbox.pack(fill=tk.Y, expand=True)
        self.listbox.bind("<<ListboxSelect>>", lambda _event: self.select_widget())
        ttk.Button(left, text="Add widget", command=self.add_widget).pack(fill=tk.X, pady=(6, 0))
        ttk.Button(left, text="Remove widget", command=self.remove_widget).pack(fill=tk.X, pady=(4, 0))

        right = ttk.Frame(self, padding=8)
        right.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        self.fields: dict[str, tk.Variable] = {}
        rows = [
            ("id", "ID"), ("type", "Type"), ("anchor", "Anchor"), ("monitor", "Monitor"),
            ("width", "Width DIP"), ("height", "Height DIP"), ("x", "Offset X"), ("y", "Offset Y"),
            ("input", "Input"), ("topmost", "Topmost (true/false)"),
            ("draggable", "Draggable (true/false)"), ("text", "Text"),
            ("font_size", "Font size"), ("plugin_id", "Plugin ID"),
        ]
        for index, (key, label) in enumerate(rows):
            ttk.Label(right, text=label).grid(row=index, column=0, sticky="w", pady=2)
            if key == "type":
                variable = tk.StringVar()
                widget = ttk.Combobox(right, textvariable=variable, values=WIDGET_TYPES,
                                      state="readonly")
            elif key == "anchor":
                variable = tk.StringVar()
                widget = ttk.Combobox(right, textvariable=variable, values=ANCHORS,
                                      state="readonly")
            elif key == "input":
                variable = tk.StringVar()
                widget = ttk.Combobox(right, textvariable=variable, values=INPUT_MODES,
                                      state="readonly")
            else:
                variable = tk.StringVar()
                widget = ttk.Entry(right, textvariable=variable)
            widget.grid(row=index, column=1, sticky="ew", pady=2)
            self.fields[key] = variable
        right.columnconfigure(1, weight=1)

        buttons = ttk.Frame(right)
        buttons.grid(row=len(rows), column=0, columnspan=2, sticky="ew", pady=(12, 0))
        ttk.Button(buttons, text="Apply fields", command=self.apply_fields).pack(side=tk.LEFT)
        ttk.Button(buttons, text="Save + validate", command=self.save).pack(side=tk.LEFT, padx=6)
        ttk.Button(buttons, text="Reload", command=self.reload).pack(side=tk.LEFT)
        ttk.Button(buttons, text="Preview 5s", command=self.preview).pack(side=tk.LEFT, padx=6)

        self.status = tk.StringVar(value="Ready")
        ttk.Label(right, textvariable=self.status, foreground="#333").grid(
            row=len(rows) + 1, column=0, columnspan=2, sticky="w", pady=(8, 0))

    def refresh_list(self) -> None:
        self.listbox.delete(0, tk.END)
        for widget in self.document.get("widgets", []):
            self.listbox.insert(tk.END, widget.get("id", "<no id>"))
        if self.listbox.size() and self.selection is None:
            self.selection = 0
            self.listbox.selection_set(0)
            self.select_widget()

    def select_widget(self) -> None:
        selection = self.listbox.curselection()
        if not selection:
            return
        self.selection = int(selection[0])
        widget = self.document["widgets"][self.selection]
        settings = widget.get("settings", {})
        size = widget.get("size", {})
        offset = widget.get("offset", {})
        values = {
            "id": widget.get("id", ""),
            "type": widget.get("type", "text"),
            "anchor": widget.get("anchor", "top-left"),
            "monitor": widget.get("monitor", "primary"),
            "width": str(size.get("width", 240)),
            "height": str(size.get("height", 120)),
            "x": str(offset.get("x", 0)),
            "y": str(offset.get("y", 0)),
            "input": widget.get("input", "interactive"),
            "topmost": str(widget.get("topmost", True)).lower(),
            "draggable": str(widget.get("draggable", True)).lower(),
            "text": str(settings.get("text", "")),
            "font_size": str(settings.get("font_size", 14)),
            "plugin_id": str(settings.get("plugin_id", "")),
        }
        for key, value in values.items():
            self.fields[key].set(value)

    def apply_fields(self) -> bool:
        if self.selection is None:
            return True
        widget = self.document["widgets"][self.selection]
        widget["id"] = self.fields["id"].get().strip()
        widget["type"] = self.fields["type"].get().strip()
        widget["anchor"] = self.fields["anchor"].get().strip()
        widget["monitor"] = self.fields["monitor"].get().strip()
        widget["input"] = self.fields["input"].get().strip()
        try:
            width = float(self.fields["width"].get())
            height = float(self.fields["height"].get())
            offset_x = float(self.fields["x"].get())
            offset_y = float(self.fields["y"].get())
            font_size = float(self.fields["font_size"].get())
        except ValueError:
            messagebox.showerror("Invalid number", "Width, height, offsets and font size must be numbers.")
            return False
        widget["size"] = {"width": width, "height": height}
        widget["offset"] = {"x": offset_x, "y": offset_y}
        widget["topmost"] = self.fields["topmost"].get().strip().lower() == "true"
        widget["draggable"] = self.fields["draggable"].get().strip().lower() == "true"
        settings = widget.setdefault("settings", {})
        settings["text"] = self.fields["text"].get()
        settings["font_size"] = font_size
        plugin_id = self.fields["plugin_id"].get().strip()
        if widget["type"] == "plugin" and plugin_id:
            settings["plugin_id"] = plugin_id
            settings.setdefault("settings", {})
        self.listbox.delete(self.selection)
        self.listbox.insert(self.selection, widget["id"])
        self.status.set("Fields applied. Save to write widget.json.")
        return True

    def add_widget(self) -> None:
        widgets = self.document.setdefault("widgets", [])
        widgets.append({
            "id": f"widget{len(widgets) + 1}",
            "type": "text",
            "monitor": "primary",
            "anchor": "top-left",
            "offset": {"x": 100, "y": 100},
            "size": {"width": 240, "height": 100},
            "layer": "overlay",
            "topmost": True,
            "input": "interactive",
            "draggable": True,
            "max_fps": 4,
            "settings": {"text": "new widget", "font_size": 14},
        })
        self.selection = len(widgets) - 1
        self.refresh_list()
        self.listbox.selection_clear(0, tk.END)
        self.listbox.selection_set(self.selection)
        self.select_widget()

    def remove_widget(self) -> None:
        if self.selection is None:
            return
        del self.document["widgets"][self.selection]
        self.selection = None
        self.refresh_list()
        self.status.set("Widget removed (not saved yet).")

    def reload(self) -> None:
        try:
            self.document = load_json(self.widget_file)
        except (OSError, json.JSONDecodeError) as error:
            messagebox.showerror("Reload failed", str(error))
            return
        self.selection = None
        self.refresh_list()
        self.status.set("Reloaded widget.json")

    def validate_candidate(self) -> tuple[bool, str]:
        """Validate the in-memory candidate without touching the real config."""
        with tempfile.TemporaryDirectory(prefix="dw-editor-candidate-") as temporary:
            candidate_dir = Path(temporary) / "config"
            shutil.copytree(self.config_dir, candidate_dir)
            atomic_write(candidate_dir / "widget.json", self.document)
            return run_host_validate(self.host, candidate_dir, self.schemas_dir)

    def save(self) -> None:
        if not self.apply_fields():
            self.status.set("Not saved: invalid field value.")
            return
        # Contract: construct and validate a candidate first. The real
        # widget.json is replaced only after the host accepted the candidate.
        try:
            ok, output = self.validate_candidate()
        except OSError as error:
            self.status.set("Validation could not run; widget.json unchanged.")
            messagebox.showerror("Validation failed", str(error))
            return
        if not ok:
            self.status.set("Validation failed; widget.json unchanged.")
            messagebox.showerror("Validation failed", output or "host validation failed")
            return
        try:
            atomic_write(self.widget_file, self.document)
        except OSError as error:
            messagebox.showerror("Save failed", str(error))
            return
        self.status.set("Saved and host validation passed.")
        messagebox.showinfo("Saved", "widget.json saved after host validation.")

    def preview(self) -> None:
        if not self.host.exists():
            messagebox.showerror("Preview", f"host not found: {self.host}")
            return
        data_dir = Path(tempfile.mkdtemp(prefix="dw-editor-preview-"))
        command = [
            str(self.host), "--config", str(self.config_dir), "--schemas", str(self.schemas_dir),
            "--data-dir", str(data_dir), "--exit-after", "5000",
        ]
        try:
            subprocess.Popen(command)
            self.status.set("Preview launched for 5 seconds (separate data directory).")
        except OSError as error:
            messagebox.showerror("Preview failed", str(error))


def self_test(config_dir: Path, schemas_dir: Path, host: Path) -> int:
    try:
        document = load_json(config_dir / "widget.json")
    except (OSError, json.JSONDecodeError) as error:
        print(f"FAIL: cannot load widget.json: {error}")
        return 1
    if not isinstance(document.get("widgets"), list) or not document["widgets"]:
        print("FAIL: widget.json has no widgets")
        return 1
    copy_document = copy.deepcopy(document)
    copy_document["widgets"][0].setdefault("settings", {})["font_size"] = 15
    with tempfile.TemporaryDirectory(prefix="dw-editor-selftest-") as temporary:
        temp_config = Path(temporary) / "config"
        temp_config.mkdir()
        for name in ("theme.json",):
            source = config_dir / name
            if source.exists():
                (temp_config / name).write_bytes(source.read_bytes())
        atomic_write(temp_config / "widget.json", copy_document)
        ok, output = run_host_validate(host, temp_config, schemas_dir)
        if not ok:
            print("FAIL: host rejected editor output:\n" + output)
            return 1
    ok, output = run_host_validate(host, config_dir, schemas_dir)
    if not ok:
        print("FAIL: repository configuration was rejected:\n" + output)
        return 1
    print("PASS: editor JSON round-trip and host validation")
    return 0


def main() -> int:
    default_config, default_schemas, default_host = default_paths()
    parser = argparse.ArgumentParser(description="Desktop Widget JSON editor")
    parser.add_argument("--config", type=Path, default=default_config)
    parser.add_argument("--schemas", type=Path, default=default_schemas)
    parser.add_argument("--host", type=Path, default=default_host)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test(args.config, args.schemas, args.host)
    try:
        editor = Editor(args.config, args.schemas, args.host)
    except (OSError, json.JSONDecodeError) as error:
        print(f"cannot start editor: {error}", file=sys.stderr)
        return 1
    editor.mainloop()
    return 0


if __name__ == "__main__":
    sys.exit(main())
