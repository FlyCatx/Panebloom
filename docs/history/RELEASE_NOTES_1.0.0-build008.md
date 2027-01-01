# Desktop Widget 1.0.0-build008

Commit: 6ebde04338a45555a31c93297f5b28d8a99417cb (6ebde04)
Built: 2026-12-19T15:10:18.9111654+08:00
Platform: Windows x64
Build: Release, MSVC 14.52.37025, Windows SDK 10.0.26100.0
Tests: PASS (exit 0)
Staging acceptance: PASS
Unpacked archive smoke: PASS

## Installation

Extract the ZIP and run `desktop_widget.exe`. The `config` directory next to
the executable contains the default widgets and theme; `plugins` contains the
sample native plugin packages. The host never loads a community plugin DLL in
process: `plugin_worker.exe` does.

## Changes in 1.0.0-build008

- AI 组件保留 2×2 和 4×2，支持同窗会话切换和 Markdown 本地预览。
- 弹窗背景可单独选择液态玻璃、高斯模糊或实色。改进圆角、侧栏和拖动效果。
- 高德搜索和坐标驾车规划可免 Key 打开网页版。内嵌高德结果需要 Web 服务密钥。
- 语言文本位于 resources/language.ini。发行包仅包含程序、插件、运行资源、配置与许可文件。

## Behavior notes

- Double-click weather, clock or schedule cards to open their windows. Click a note to open Notes.
- Click the world map to choose nearby cities. Shift-click for the time preview.
- System Monitor is available from the tray or --monitor. Local application usage tracking
  is opt-in and independent of metric history. Process lists are never written to history.

- Open calendar, tasks, notes and clock from the tray. Dated tasks appear on the calendar.
- Back up your data directory before upgrading. Content is saved in schema v3.
  Restore the original backup if returning to an older release.

- Desktop widgets draw a Gaussian-blurred copy of the system wallpaper with a
  translucent deep blue-black scrim; the management center and editor shell stay
  solid. No Mica, acrylic, private DWM API or live desktop capture is used.
- Liquid glass uses the native GlassClone ps_5_0 shader embedded in the executable:
  wallpaper crop -> Gaussian blur -> refraction/fresnel/glare. The global material
  mode, blur strength and background transparency apply to component cards.
  No .NET runtime or managed glass DLL is shipped.
- Countdown, Pomodoro, weather and media offer size-specific controls.
- Plugin isolation is a process/Job fault boundary, not a security sandbox.

## Known limitations

- The offline clock catalog uses a curated city list. GPU shows the busiest engine and
  disk traffic is aggregated. Live device changes, media handover and mixed-DPI touch
  interactions require additional hardware validation.

- Reminders require the application to be running. Clock sharing covers the first
  top-level stopwatch and focus widgets. Notes support file attachments and line
  formatting, with no inline table or embedded image editor.

Windows 10 22H2 build 19045 is the primary test machine. Windows 11 24H2,
Windows 10 1809, real GPU driver removal, screen-reader speech and IME candidate
window acceptance were not executed on this machine and remain BLOCKED. See the
release record and external acceptance evidence for details.
