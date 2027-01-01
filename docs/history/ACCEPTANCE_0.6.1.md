# Desktop Widget 0.6.1 验收记录

日期：2026-12-11。基线为 0.6.0（`5b9610e`），在
在独立工作树中执行。报告由同一次 Release 构建与 CTest
运行生成；未执行项明确标为 PARTIAL / BLOCKED。

## 1. 本轮改动

- 全局液态玻璃材质：`settings.json` 新增 `glass` 对象，包含全局
  glass/plain、模糊强度、背景不透明度及光学参数。
- 外观与布局页：左侧只保留一个最大材质预览；右侧提供全局模式、模糊和
  背景透明度。全局模式不覆盖液态玻璃预览组件自己的模式开关。
- 液态玻璃组件扩展到 1×1、1×2、2×1、2×2、2×4、4×2、4×4；所有尺寸只显示
  正中“液态玻璃”，2×2 及以上保留原切换/重置控件。
- 圆角移除逐行 HRGN 视觉裁切；窗口完整矩形，`WM_NCHITTEST` 处理圆角外
  `HTTRANSPARENT`，D2D 覆盖率遮罩负责抗锯齿。
- 桌面玻璃默认改为克隆同构原生 D2D 单输入链；C# NativeAOT 作为回退。
- 背景不透明度进入原生/C# 材质的预乘 Alpha；文字仍由独立前景绘制。

## 2. 环境

| 项目 | 值 |
|---|---|
| 操作系统 | Windows 10 Pro 22H2，10.0.19045 |
| 构建 | Visual Studio 2026 / MSVC 14.52.37025，Windows SDK 10.0.26100，Release x64 |
| 图形 | 本机 D3D11/D2D；单元/输入/UI 测试使用 WARP 与真实窗口 |

## 3. 验证结果

| 检查 | 结果 | 证据 |
|---|---|---|
| Release 构建 | PASS | `Desktop-widget-local/logs/build-20261211-221242-719e4e` |
| 完整 CTest（6 套件） | PASS，185 项 | `test-runs/20261211-221431-89c75f` |
| 原生玻璃注册/加载/出图 | PASS | 克隆 `shader_00.cso` 嵌入；gfx `GlassMaterial...`；`backend=d2d-effect` |
| 原生模糊/折射/动态帧亮度 | PASS | gfx `GlassMaterial...`、`LiveWallpaper...` |
| unit：设置/玻璃模式/配置/布局等 | PASS，140/140 | 同上 |
| supervisor：插件隔离与故障边界 | PASS，8/8 | 同上 |
| gfx：玻璃顺序/缓存/表面/设备重建 | PASS，15/15 | 同上 |
| input：拖动、层级、圆角外穿透 | PASS，2/2 | 同上 |
| ui：贝塞尔/几何/可访问性 | PASS，10/10 | 同上 |
| app：启动/管理页/截图/热加载/设备重建 | PASS，10/10 | 同上 |
| 全局模式不覆盖玻璃预览开关 | PASS | `GlobalGlassModeDoesNotOverrideTheGlassPreviewToggle` |
| 全局设置持久化 | PASS | `SettingsPersistLocaleWeekStartAndFlags` |
| 7 档玻璃尺寸场景 | PASS（人工核对） | `evidence/0.6.1-final/sizes/glass-*.png` |
| 桌面玻璃实际出图 | PASS（截图） | `evidence/0.6.1-clone-cso-app/widgets/liquid-glass.png` |
| 外观页单一最大预览 | PASS（截图） | `evidence/0.6.1-final/ui/manager-dark-zh-p5.png` |
| 圆角抗锯齿 | PASS（遮盖层/输入）；实机桌面像素对比 PARTIAL | 输入测试 + 场景截图；未做 8× 贝塞尔逐像素对照 |
| 真实动态壁纸 | BLOCKED | 本机 `CreateForWindow` 返回 `E_INVALIDARG` |
| Windows 11 24H2 / Windows 10 1809 | BLOCKED | 本机无环境 |
| 真实 GPU 驱动移除 | BLOCKED | 仅受控设备重建 PASS |
| 屏幕阅读器语音 / IME 候选窗 | BLOCKED | 本机未执行 |

## 4. 复现命令

```powershell
.\scripts\build.ps1 -Configuration Release -WithTestPlugins
.\scripts\test.ps1 -Configuration Release -SkipBuild

# 外观页截图
desktop_widget.exe --config <隔离配置副本> --schemas <repo>\schemas `
  --plugins <bin>\plugins --worker <bin>\plugin_worker.exe `
  --data-dir <evidence>\data --capture-ui <evidence>\ui `
  --no-live-wallpaper --no-tray --exit-after 15000
```

## 5. 已知限制

- 7 档尺寸截图在 `--capture-widget-scenes` 路径生成；玻璃背景在纯色桌面上的
  对比度有限，材质细节以设置页渐变样本和梯度 gfx 样本为准。
- 抗锯齿通过移除二值 HRGN、保留 D2D 覆盖率遮罩修复；尚未在 100%/125%/150%/
  200% 下做 8× 超采样逐像素误差报告，标 PARTIAL。
- 动态壁纸、原生 D2D 特效、Windows 11/旧版 Windows 和真实 GPU 移除仍按 0.6.0
  的限制处理，不标 PASS。
