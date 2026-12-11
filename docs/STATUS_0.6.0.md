# Desktop Widget 0.6.0 状态

更新日期：2026-12-11。

## 基线

- 上一发行：0.5.0，提交 `aa089f0`。

## 已实现

- 液态玻璃 v5：采样顺序改为裁剪 → 高斯 → 光学着色；新增折射率、Fresnel、
  炫光和曝光；旧参数键兼容。
- 玻璃像素缓存、动态帧复用、参数/形状/设备代次失效和普通壁纸回退。
- 原生 D2D 自定义特效骨架与参考代码对照；默认链仍使用 C# NativeAOT，避免在
  当前驱动组合下引入未稳定的 Atlas/Blur 边界问题。
- 版本、README、构建文档和 0.6.0 验收记录。

## 验证

- 完整 CTest：PASS，6/6 套件、184 项；运行目录
  `Desktop-widget-local/test-runs/20261211-203432-d2b237`。
- Release 构建：PASS；日志
  `Desktop-widget-local/logs/build-20261211-203426-7ca5d7`。
- 玻璃合成样本：`build/dev-release/test-work/glass-visual/`。
- 组件场景：`Desktop-widget-local/evidence/0.6.0-dev/scenes/`。

## 未完成 / 阻塞

- 真实动态壁纸抓取：本机 `CreateForWindow` 返回 `E_INVALIDARG`，回退静态；
  动态视觉验收 BLOCKED。
- 原生 D2D 特效：默认未启用；Atlas→GaussianBlur 输出边界/形状 UV 尚未对齐。
- Windows 11 24H2、Windows 10 1809、真实 GPU 驱动移除、屏幕阅读器语音、IME
  候选窗：本机未执行，保持 BLOCKED。

## 发行

- 目标包：`Desktop-widget-local/dist/DesktopWidget-0.6.0/` 与同名
  `DesktopWidget-0.6.0-win64.zip`。
- 正式包来自干净提交；release record 位于
  `Desktop-widget-local/releases/0.6.0-<short-sha>-<run-id>/`。
- ZIP SHA-256、完整 commit、工具链和测试/冒烟结果以 `dist/PACKAGE_INFO.txt`
  与 `dist/metadata.json` 为准；不在仓库文档里硬编码可能随重打包变化的哈希。
