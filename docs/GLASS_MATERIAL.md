# 液态玻璃材质（0.7.0）

## 当前唯一路径

0.7.0 删除旧的 C# NativeAOT `GlassMaterial.dll`、`glass_effect`/`glass_shape_map`
原生特效和形状贴图线路，组件与设置页统一使用当前调试版 GlassClone 材质：

```text
系统壁纸 BGRA → 卡片裁块 → GaussianBlur → GlassClone ps_5_0
              → 宿主总 Alpha（背景透明度） → 共享贝塞尔路径 + D2D 覆盖率遮罩
```

- 着色器：`third_party/liquidglass_clone/shader_00.cso`（31,687 B，ps_5_0），
  克隆工程原字节码，构建时以 RCDATA 嵌入 `desktop_widget.exe` / 测试程序。
  来源、SHA-256 与再分发边界见 `third_party/liquidglass_clone/NOTICE.md`。
- C++ 材质：`src/gfx/liquid_glass.{h,cpp}`。CPU 侧按壁纸显示方式裁出卡片矩形，
  上传为 D2D 位图，经 `ID2D1Effect` 链烘焙；结果位图由材质缓存持有。
- 特效包装：`src/gfx/liquid_glass_effect.{h,cpp}`。单输入、96 B 常量缓冲，
  21 个 float 属性在 `PrepareForRender` 写入 pixel shader，布局与克隆 `GlassCB`
  一致；shader 加载失败时记录 HRESULT 并回退普通壁纸。
- 固定光学模板：`RefFactor=1.7`、`RefDispersion=1`、`FresnelHardness=20`、
  `GlareRange=0.5`、`GlareConvergence=10`、`ShapeRoundness=3`；
  `RefThickness` 由 `refraction` 映射，`FresnelFactor` 由 `fresnel×40` 映射，
  `GlareFactor` 由 `glare×80` 映射；`BitmapWidth/Height` 使用实际卡片像素。
- 长度参数按卡片短边相对参考玻璃 500 px 缩放；`ShapeRadius` 使用卡片圆角占
  短边一半的比例，避免大卡片圆角与窗口遮罩不一致。
- 玻璃 shader 输出玻璃层；圆角最终由宿主的共享贝塞尔路径和
  `D2D1_ANTIALIAS_MODE_PER_PRIMITIVE` 遮罩完成。窗口保持完整矩形，
  `WM_NCHITTEST` 对圆角外返回 `HTTRANSPARENT`。
- `plain`（高斯模糊）模式跳过 GlassClone 光学效果，只保留裁块 + 高斯；
  背景透明度在宿主绘制位图时乘入，文字与控件不参与折射。

## 参数

全局默认值保存在 `settings.json` 的 `glass` 对象；`mode` 只控制普通组件的背景
材质，**不会覆盖液态玻璃预览组件自己的 mode 开关**。玻璃预览组件缺失的字段回退
到全局值，`widget.background_opacity`（若显式设置）覆盖全局背景不透明度。

| 字段 | 范围 | 默认 | 含义 |
|---|---|---|---|
| `mode` | `glass` / `plain` | `glass` | 全局背景材质；玻璃预览组件独立读取自己的 mode |
| `blur` | 0–48 | 18 | 高斯 sigma（DIP） |
| `background_opacity` | 0–1 | 0.72 | 背景不透明度；界面显示“透明度 = 1 - opacity” |
| `refraction` | 0–48 | 20 | 映射到 `RefThickness = 30 + refraction × 1.5` |
| `ior` | 1.0–2.0 | 1.7 | 映射到 `RefFactor` |
| `dispersion` | 0–8 | 1.0 | 映射到 `RefDispersion` |
| `fresnel` | 0–1 | 0.5 | 映射到 `RefFresnelFactor = fresnel × 40` |
| `highlight` | 0–1 | 0.5 | 场景高光；与 `glare` 取较大值后映射到 `GlareFactor` |
| `light_angle` | 0–360 | 30 | 光源方向，0° 右、90° 下 |
| `tint` | 0–0.9 | 0.18 | 主题色染色 alpha，由组件场景叠加；材质本身不染色 |
| `exposure` | -1–1 | 0 | 曝光，`2^exposure` |

所有数值在进入材质前由 `GlassParams` 收敛；`plain` 把光学字段归零，只保留高斯。

## 设置页预览

- `WallpaperBackdrop::RenderGlassPreview` 在 CPU 上生成确定性的
  “白色大底 + 黑色文字铺满”样本，再用同一个 `LiquidGlassMaterial` 在较小的
  居中矩形（约 72% × 60%，位于标题下方）上烘焙，回读后按预乘 Alpha 合成。
- 预览加一层很淡的冷色 tint（仅预览），让白色背景上的玻璃边缘可辨认；
  组件材质仍保持克隆模板的 `TintA=0`。
- 拖动“模糊”和“背景透明度”即时重算；结果按尺寸、圆角、参数哈希、设备代次
  缓存。预览只使用 CPU 样本，不查询当前桌面壁纸。

## 缓存与失效

- 材质结果按来源内容戳、卡片像素矩形、圆角、全部预设参数、设备代次组成键；
  最多 16 项或 32 MB，LRU 淘汰。
- 设备代次变化清空材质 D2D 上下文、特效和缓存；绘制回调只读已完成位图。
- 壁纸来源仍是公开 `IDesktopWallpaper` + WIC；不使用 `BitBlt` 整屏抓取、
  私有 DWM、Mica/Acrylic 或其他应用的实时桌面。

## 测试

- `tests/gfx/gfx_tests.cpp` 的液态玻璃用例覆盖：原生后端成功、模糊差异、
  折射差异、高光差异，以及 `DrawGlass` 的像素输出。
- `tests/unit/test_widget_settings.cpp` 覆盖 `GlassParams` 的默认值、范围收敛、
  `plain` 与液态模式的设置映射。
- 设置页预览通过 `tests/gui` 的 UI 截图用例生成，不依赖真实桌面壁纸。
