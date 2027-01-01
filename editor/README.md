# Desktop Widget editor

`dw_editor.py` is a small tkinter editor for `config/widget.json`. It is a
separate process from the host:

- It edits `widget.json` with an atomic temporary-file replacement and keeps a
  `.bak` copy.
- It calls the real host (`panebloom.exe --validate`) for schema and
  semantic validation, so editor and host cannot disagree silently.
- It never writes `runtime-state.json`; the host's drag positions are stored
  separately and use revision-checked updates.
- Preview launches the host with a temporary `--data-dir` and `--exit-after 5000`.

Run with Python 3.10+ (tkinter required):

```powershell
python editor\dw_editor.py
python editor\dw_editor.py --self-test
```

The editor exposes the common fields (ID, type, anchor, monitor, size, offset,
input mode, text, font size, plugin ID). Plugin-specific `settings` objects and
hit regions are preserved when editing other fields; use the JSON file directly
for advanced plugin settings.
