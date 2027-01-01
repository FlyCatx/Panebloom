# Desktop Widget 0.3.2 验收记录

日期：2026-12-09。本记录由产生原始日志的同一次 Release 构建填写；能复现的结论标为 PASS，环境限制导致无法执行的标为 BLOCKED，未执行的标为 NOT_RUN。证据位于相邻的 `Desktop-widget-local/evidence/0.3.2-20261209/`，发布包记录位于 `Desktop-widget-local/releases/<release>/`。

## 1. 本版改动

- 紧凑卡片：1×1、1×2、2×1、2×2 的旧版内容组件与功能型注册组件按真实窗口宽高绘制图标卡片，主值/标签/次要信息分别拟合字号；图片、文本和 2×2 液态玻璃预览保留内容绘制。
- 动态壁纸：检测桌面壁纸宿主窗口，尝试只抓取壁纸窗口的 Windows.Graphics.Capture 连续帧，降采样后交给 C# NativeAOT 玻璃材质；失败回退静态壁纸并记录原因。
- 诊断：新增 `--capture-widget-scenes`、`--capture-live-wallpaper`、`--no-live-wallpaper`；新增受控动态壁纸源 `dw_live_wallpaper_probe.exe`（不安装到发行包）。
- 版本：`VERSION`、CMake、可执行文件版本资源与 README 统一为 0.3.2。

## 2. 环境

| 项目 | 值 |
|---|---|
| 操作系统 | Windows 10 Pro 22H2，10.0.19045 |
| 显示器 | 2560×1600，工作区 2560×1540 物理像素；DPI 144（150%） |
| GPU | NVIDIA GeForce RTX 3060 Laptop GPU；WARP=false |
| 桌面 | Explorer 桌面；Wallpaper Engine（wallpaper64.exe）运行中 |
| 构建 | Visual Studio 18 2026 / MSVC 19.51，Windows SDK 10.0.26100，Release x64，静态运行库 |

环境原始快照：`evidence/0.3.2-20261209/logs/environment-evidence-run.json`。

## 3. 验证结果

| 检查 | 结果 | 证据 |
|---|---|---|
| Release 严格警告构建 | PASS | release record 的 `install.log` / 构建日志 |
| 完整 CTest（unit / supervisor / gfx / input / ui / app） | PASS，6/6 套件，165 项 | release record 的 `ctest.log` |
| unit：JSON/schema/config/内容/日历/布局/天气/组件设置等 | PASS，121/121 | 同上 |
| unit：紧凑卡片形状、文字宽度、字号拟合、截断 | PASS | `CompactShapeFollowsAspectRatio` 等 4 项 |
| unit：紧凑卡片命令不越出实际窗口 | PASS | `CompactWidgetScenesStayInsideActualWindowBounds` |
| gfx：既有玻璃 GPU 路径与设备重建 | PASS | `GlassMaterialRunsGpuPathAndProducesPixels` |
| gfx：动态帧内容指纹 | PASS | `WallpaperFrameFingerprintDetectsContentChange` |
| gfx：注入动态帧改变 C# 玻璃输出 | PASS | `LiveWallpaperInjectedFramesFeedGlassSampling`（只证明渲染链路） |
| input：拖动与置后于前台窗口 | PASS，2/2 | `DragMovesInteractiveWidget`、`DesktopWidgetStaysBehindForegroundWindow` |
| ui：贝塞尔曲线/几何缓存/主题/可访问性 | PASS，10/10 | release record 的 `ctest.log` |
| app：启动渲染、显示变化重排、配置热加载、GPU 重建、桌面绑定、管理界面截图 | PASS，10/10 | 同上 |
| 紧凑卡片实际排版（时钟/数据/便签/待办/日历/倒计时/番茄钟/快捷启动/日期/模拟时钟/电池/媒体） | PASS | `evidence/.../widget-scenes/*.png` |
| 2×2 数据卡两行指标（修复旧 `RAM 34% · 10.8…` 截断） | PASS | `widget-scenes/data-square.png` |
| 2×2 液态玻璃预览恢复内容绘制 | PASS | `widget-scenes/glass-compact.png`（显示时间、材质状态） |
| 组件菜单/尺寸切换/拖动/碰撞 | PASS（既有 CTest app/input 覆盖） | release record 的 `ctest.log` |
| 动态壁纸宿主识别（真实 Wallpaper Engine） | PASS，识别 `WPEDesktopDX11Window`/`WPELiveWallpaper`，pid 16452 | `live-wallpaper/real-wallpaper-engine.json` |
| 真实壁纸窗口抓取 | BLOCKED：`CreateForWindow` 返回 `E_INVALIDARG`，系统声明 `capture_supported=true` | 同上；独立进程自检 `probe-self-capture.txt` 同一错误 |
| 动态壁纸失败回退静态壁纸与诊断记录 | PASS | 同上，`live_status=static`，错误写入诊断 JSON |
| 受控动态壁纸源验证真实抓取 | BLOCKED（同一 `E_INVALIDARG`） | `live-wallpaper/probe-host-attempt.json` |
| 动态帧 → C# 材质渲染链路 | PASS（注入帧验证，非真实壁纸） | `LiveWallpaperInjectedFramesFeedGlassSampling` |
| 真实动态壁纸持续更新时的帧率/延迟/P95 | NOT_RUN：窗口抓取被环境阻断 | — |
| 多显示器动态取样 | NOT_RUN：本机单显示器，且只选择一个宿主监视器 | — |
| 触控/指针按压、屏幕阅读器语音、真实 GPU 驱动移除 | NOT_RUN：无设备或未授权场景 | — |
| 通过最终 `dist` 包启动并核对版本资源 | PASS | `dist/PACKAGE_INFO.txt`、`dist/metadata.json` |

## 4. 复现命令

```powershell
# 测试
.\scripts\test.ps1 -Configuration Release

# 组件场景回读（排版证据，不写仓库 config）
desktop_widget.exe --config <外部配置副本> --schemas .\schemas `
  --plugins <bundle>\plugins --worker <bundle>\plugin_worker.exe `
  --data-dir <外部数据目录> --capture-widget-scenes <证据目录> `
  --no-live-wallpaper --no-tray --exit-after 12000

# 动态壁纸宿主检测（真实壁纸）
desktop_widget.exe --config <外部配置副本> --schemas .\schemas `
  --plugins <bundle>\plugins --worker <bundle>\plugin_worker.exe `
  --data-dir <外部数据目录> --capture-live-wallpaper <证据目录> `
  --no-tray --exit-after 15000

# 受控壁纸源
dw_live_wallpaper_probe.exe --seconds 20
dw_live_wallpaper_probe.exe --capture-self <证据目录>\probe-self-capture.png

# 打包
.\scripts\package.ps1 -Version 0.3.2 -OutputRoot ..\Desktop-widget-local\dist
```

## 5. 已知限制与回退

- 本机 Windows 10 的 Windows.Graphics.Capture 窗口级抓取对 Explorer 的 `WorkerW`/`Progman` 和 Wallpaper Engine 的 `WPEDesktopDX11Window` 均返回 `E_INVALIDARG`；监控器级抓取仍可用（合成截图由它产生）。产品保持静态壁纸回退，并在诊断 JSON 与“背景状态”中标记。
- 动态取样当前按监视器选择第一个可捕获的宿主；多显示器、Wallpaper Engine 其他渲染模式、受控源的持续帧率均未验证。
- 触摸、真实多屏与混合 DPI、真实显卡驱动移除、屏幕阅读器语音未执行。
- 回退方式：`--no-live-wallpaper` 关闭动态取样；也可整体回退到 `dist/DesktopWidget-0.3.1` 与对应 ZIP（保留在 dist 中）。
