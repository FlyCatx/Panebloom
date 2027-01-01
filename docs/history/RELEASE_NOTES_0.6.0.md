# Desktop Widget 0.6.0

## 液态玻璃 v5

- 渲染顺序改为“卡片附近裁剪 → 可分离高斯 → 光学着色”：厚度/IOR 折射、R/G/B
  色散、Fresnel 边缘、方向炫光、染色与曝光。旧 0.5.0 的“先折射再高斯”会把
  边缘形变抹平，本版不再使用。
- 新增 `ior`、`fresnel`、`glare`、`exposure` 参数；`refraction`、`dispersion`、
  `highlight`、`light_angle`、`tint`、`blur`、`mode` 旧键继续兼容。`plain`
  仍只保留普通壁纸高斯。
- 玻璃结果按来源内容戳、窗口像素矩形、圆角、全部参数和光模式缓存；动态帧更新
  同一 D2D 位图，不按帧新建卡片纹理；绘制回调只读结果位图。
- 保留 C# NativeAOT 路径作为默认实现。原生 D2D 自定义特效的实验结论、限制和
  参考源码边界见 `docs/GLASS_MATERIAL.md`；本版不把参考程序的原始字节码打进包。

## 工程与记录

- `VERSION`、CMake、可执行文件版本资源与 README 更新为 0.6.0。
- 参考逆向源码位于仓库外，仅用于行为/视觉对照；未提交 `shader_00.cso` 或反编译
  字节码。
- 测试新增玻璃像素输出样本（`glass-base/refracted/lit.bmp`）和新的顺序断言；
  壁纸缓存预算按“模糊背景 + 未模糊源”两块纹理更新。

## 已知限制

- 真实动态壁纸抓取在本机仍受 Windows 10 `CreateForWindow` `E_INVALIDARG` 限制；
  产品回退静态壁纸，动态视觉验收标 BLOCKED。
- 原生 D2D 玻璃特效尚未进入默认链：自定义特效注册/绘制已打通，但
  Atlas→GaussianBlur 的输出边界与形状贴图 UV 对不齐，继续作为实验代码。
- Windows 11 24H2、Windows 10 1809、真实 GPU 驱动移除、屏幕阅读器语音和 IME
  候选窗未在本机执行，保持 BLOCKED。
