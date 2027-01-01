# Desktop Widget 0.6.1 状态

更新日期：2026-12-11。

## 基线

- 上一发行：0.6.0，提交 `5b9610e`，标签 `v0.6.0`。

## 已实现

- `UserSettings::glass` 全局材质：mode、blur、background_opacity、tint、
  refraction、ior、dispersion、fresnel、glare、light_angle、exposure。
- 外观与布局页单一最大预览 + 全局模式/模糊/透明度控件；预览使用
  `RenderGlassPreview` 的确定性渐变样本，不依赖桌面壁纸。
- 全局 mode 与液态玻璃预览组件自己的 mode 独立。
- 玻璃组件支持 7 档尺寸；所有尺寸只显示居中“液态玻璃”，非紧凑尺寸保留
  原切换/重置控件。
- 移除视觉 HRGN，窗口完整矩形 + `WM_NCHITTEST` 圆角外穿透，D2D 遮罩抗锯齿。
- 背景不透明度进入 C# 预乘 Alpha；Fresnel 强度下调，避免白色硬边。
- 版本、CMake、资源版本和 README 更新为 0.6.1。

## 验证

- Release 构建 PASS。
- 完整 CTest：PASS，6/6 套件、185 项；运行目录
  `Desktop-widget-local/test-runs/20261211-221431-89c75f`。
- 7 档尺寸截图：`Desktop-widget-local/evidence/0.6.1-final/sizes/`。
- 桌面玻璃出图：`evidence/0.6.1-clone-cso-app/widgets/liquid-glass.png`。
- 外观页截图：`evidence/0.6.1-final/ui/manager-dark-zh-p5.png`。

## 未完成 / 阻塞

- 8× 贝塞尔参考的逐像素圆角误差报告尚未生成；当前以输入穿透 + 场景截图为证，
  抗锯齿项标 PARTIAL。
- 真实动态壁纸抓取、Windows 11 24H2、Windows 10 1809、真实 GPU 驱动移除、
  屏幕阅读器语音、IME 候选窗仍为 BLOCKED。
- 原生 D2D 单输入玻璃链已进入默认路径；C# NativeAOT 作为注册/加载失败回退。
  原生 shader 直接嵌入克隆工程 `shader_00.cso` 的 `resources/glass_clone.cso`
  副本，构建时转 RCDATA；发布前需确认该克隆资源的再分发授权。

## 发行

- 目标包：`Desktop-widget-local/dist/DesktopWidget-0.6.1/` 与同名 ZIP。
- 完整 SHA、工具链、测试/冒烟结果与 ZIP SHA-256 以 `dist/PACKAGE_INFO.txt`
  和 `dist/metadata.json` 为准。
