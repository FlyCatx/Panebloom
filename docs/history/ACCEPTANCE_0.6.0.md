# Desktop Widget 0.6.0 验收记录

日期：2026-12-11。基线为 0.5.0（`aa089f0`），本轮验收在
在独立工作树中执行。报告由产生原始日志的同一次 Release
构建与 CTest 运行生成；未执行项明确标为 PARTIAL / BLOCKED。

## 1. 本轮改动

- 液态玻璃改为“卡片附近裁剪 → 可分离高斯 → 光学着色（厚度/IOR、色散、
  Fresnel、方向炫光）→ 染色/曝光”，移除旧的“先折射再高斯”顺序。
- 新增 `ior/fresnel/glare/exposure` 参数，旧玻璃配置键保持兼容；`plain` 只保留
  普通壁纸高斯。
- 玻璃结果继续按来源、窗口、圆角、参数和光模式缓存；动态帧复用同一 D2D 位图。
- 保留原生 D2D 自定义特效实验代码，但不进入默认链；相关限制见
  `docs/GLASS_MATERIAL.md`。
- `VERSION`、CMake、可执行文件版本资源和 README 更新为 0.6.0。

## 2. 环境

| 项目 | 值 |
|---|---|
| 操作系统 | Windows 10 Pro 22H2，10.0.19045 |
| 构建 | Visual Studio 2026 / MSVC 14.51.36231，Windows SDK 10.0.26100，Release x64 |
| 图形 | 本机硬件 D3D11/D2D；测试同时覆盖 WARP 回退路径 |
| 数据目录 | 验收命令显式 `--data-dir`，不写仓库 config |

## 3. 验证结果

| 检查 | 结果 | 证据 |
|---|---|---|
| Release 构建 | PASS | `Desktop-widget-local/logs/build-20261211-203426-7ca5d7` |
| 完整 CTest（unit/supervisor/gfx/input/ui/app） | PASS，6/6 套件、184 项 | `test-runs/20261211-203432-d2b237` |
| unit：配置/内容/布局/设置/天气/网格等 | PASS，139/139 | 同上 |
| supervisor：插件隔离/崩溃/挂起/坏场景 | PASS，8/8 | 同上 |
| gfx：玻璃顺序、像素输出、缓存、动态注入 | PASS，15/15 | 同上 |
| input：拖动与桌面层级 | PASS，2/2 | 同上 |
| ui：贝塞尔/几何/主题/可访问性 | PASS，10/10 | 同上 |
| app：启动/重排/锁屏/热加载/GPU 重建/截图 | PASS，10/10 | 同上 |
| 玻璃合成样本 | PASS（人工核对） | `build/dev-release/test-work/glass-visual/glass-base.png`、`glass-refracted.png`、`glass-lit.png` |
| 组件场景截图 | PASS（drawing path） | `evidence/0.6.0-dev/scenes/*.png` |
| 原生 D2D 特效默认启用 | PARTIAL / 未启用 | 注册、初始化、绘制已打通；Atlas→GaussianBlur 输出边界与形状 UV 未对齐，见 `docs/GLASS_MATERIAL.md` |
| 真实动态壁纸 | BLOCKED | 本机 `CreateForWindow` 返回 `E_INVALIDARG`；静态回退路径 PASS |
| Windows 11 24H2 / Windows 10 1809 | BLOCKED | 本机无环境 |
| 真实 GPU 驱动移除 | BLOCKED | 仅受控 `--simulate-device-rebuild` PASS |
| 屏幕阅读器语音 / IME 候选窗 | BLOCKED | 本机未执行 |
| 解包 ZIP 启动与版本资源 | PASS | `dist/DesktopWidget-0.6.0/`、`dist/metadata.json`、release record 的 `staging-smoke.log` / `unpacked-smoke.log` |

## 4. 复现命令

```powershell
.\scripts\build.ps1 -Configuration Release -WithTestPlugins
.\scripts\test.ps1 -Configuration Release -SkipBuild

# 玻璃合成样本（64×64，梯度壁纸；测试工作目录）
dw_gfx_tests.exe --repo <repo> --build <build> --bin <bin> `
  --work <build>\test-work\glass-visual --filter GlassMaterial

# 组件场景截图（使用隔离的 config/data 副本，避免写仓库 fixture）
desktop_widget.exe --config <copied-config> --schemas <repo>\schemas `
  --plugins <bin>\plugins --worker <bin>\plugin_worker.exe `
  --data-dir <evidence>\data --capture-widget-scenes <evidence>\scenes `
  --no-live-wallpaper --no-tray --exit-after 12000
```

## 5. 已知限制与说明

- 组件场景截图中的玻璃在纯色/浅灰壁纸上对比度有限；合成样本使用梯度壁纸，
  用于核对折射、色散、Fresnel 与炫光。
- 动态壁纸真实帧仍未在本机验证；`InjectLiveFrameForTesting` 只证明“帧 → 玻璃
  采样 → 像素”渲染链，不证明真实宿主抓取。
- 原生 D2D 特效的参考源码位于仓库外，未进入发行内容；不提交或打包参考程序的
  `shader_00.cso`。
- 0.4.0–0.5.0 的独立 release notes/acceptance 仍有记录缺口；本版只保证 0.6.0
  自身记录完整，不伪造历史验收。
