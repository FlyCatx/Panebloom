# 0.7.0 发行说明

## 主要变化

- 删除旧液态玻璃线路：C# NativeAOT `GlassMaterial.dll`、`glass_effect` /
  `glass_shape_map` 原生特效、形状贴图缓存和旧预览渐变全部移除。
- 所有组件与设置页统一使用当前调试版 `LiquidGlassMaterial`：
  壁纸/样本裁块 → 高斯模糊 → GlassClone `shader_00.cso`（ps_5_0）。
  不再需要 .NET SDK 或 .NET Runtime。
- 组件玻璃参数与调试版对齐：圆角取自组件圆角，折射/菲涅尔按卡片短边相对
  500 px 缩放；高斯强度、背景透明度和全局“液态玻璃/高斯模糊”模式继续可调。
- 外观与布局页预览改为“白色大底 + 黑色文字铺满 + 较小的液态玻璃”：
  预览缩小，旧的黄色说明文字删除，模糊与透明度滑块即时反映在预览上。
- 版本号更新为 0.7.0，安装包不再包含 `GlassMaterial.dll`。

## 验证

- Release x64 构建通过（MSVC 19.52 / Windows SDK 10.0.26100）。
- `ctest -C Release`：unit、gfx、app、input、ui、supervisor 等用例。
- 设置页外观截图（深色/浅色、中/英）确认预览为白底黑字 + 小玻璃。

## 已知限制

- GlassClone 着色器的来源与再分发限制见 [第三方声明](../../third_party/liquidglass_clone/NOTICE.md)。
- Windows 10 22H2 为主测试机；Windows 11 24H2、真实 GPU 驱动移除和
  IME 候选窗验收未在本机执行，按 BLOCKED 记录。
- 液态玻璃只读系统壁纸，不采集其他应用实时桌面；不使用私有 DWM。
