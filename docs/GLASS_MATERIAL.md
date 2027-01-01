# PaneBloom 玻璃材质

## 当前编译与加载路径

build034 沿用 build033 的实现。[CMake](../CMakeLists.txt) 用 Windows SDK 的 FXC 编译 [liquid_glass.hlsl](../src/gfx/liquid_glass.hlsl)，入口为 `GlassMain`，目标为 `ps_5_0`，优化参数为 `/O3`。构建目录中的 `liquid_glass.h.inc` 定义 `gPaneGlass`。[D2D 效果](../src/gfx/liquid_glass_effect.cpp) 从这个数组加载像素着色器。

[打包脚本](../scripts/package.ps1) 对照同一次编译的 `liquid_glass.cso` 确认主程序包含对应字节码，并记录 SHA-256。脚本排除旧字节码和独立的 CSO 文件。安装目录中的 `licenses/THIRD_PARTY_NOTICES.md` 说明这两条路径的区别。

## 合成与边缘

- [材质实现](../src/gfx/liquid_glass.cpp) 处理壁纸裁块和高斯模糊，液态模式再应用折射和边光。光学参数布局以 HLSL 的 `Material` 和 C++ 效果绑定为准。
- [场景绘制](../src/gfx/scene_painter.cpp) 先清除为透明色，再用同一个带抗锯齿的贝塞尔遮罩合成背景和内容。窗口外包区域保留曲线边缘部分覆盖的像素，文字和控件不参与折射。
- 组件外观与设置预览复用材质实现。修改窗口边缘时应保留 [公共曲线](../src/geometry/geometry.cpp) 的控制点和现有着色器编译方式。

## 历史材料与分发边界

早期 GlassClone 实验保存在 [历史来源记录](../third_party/liquidglass_clone/NOTICE.md)。旧 `shader_00.cso` 与资源脚本不属于当前构建输入。仓库没有记录其再分发授权，不将该旧字节码或含有它的构建对外分发。分发完整源树前也需排除未获授权的历史材料或先取得授权。
