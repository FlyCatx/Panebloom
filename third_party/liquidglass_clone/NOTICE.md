# GlassClone 液态玻璃着色器（克隆工程来源）

本目录仅保留早期实验文件。以下迁移记录描述当时的实现。build033 和 build034 使用 [PaneGlass 源码编译路径](../../docs/GLASS_MATERIAL.md)，不嵌入这里的旧字节码。

## 来源

- 工程：本地逆向克隆工程 `克隆工程`（`qwen-agent/JzqLvVGhFk/逆向/克隆工程`）。
- 依据：`clone_d2d.cpp` 的 D2D 路线（Atlas → GaussianBlur → GlassClone），
  固定 96B 常量缓冲模板（`gGlassCB`），玻璃尺寸 800×500。
- 字节码：`shader_00.cso`，31,687 字节，DXBC 容器（ps_5_0）。
- SHA-256：`A9AE0A0017BAD9C583671A493A34940142B09EE1BE9A2D912727D9641DD0FC7F`。

## 历史迁移方式

- 效果类、常量缓冲、属性绑定按 `clone_d2d.cpp` 的 `GlassEffect` 重写并迁入
  `src/gfx/liquid_glass_effect.{h,cpp}`；着色器字节码与 96B 常量缓冲字段保持不变。
- 只改工程接入：着色器由 RCDATA 资源 102 编入可执行文件，不再运行时读
  `shader_00.cso`；常量按卡片尺寸线性换算，从而在桌面组件尺寸下保持克隆
  工程的折射比例。
- 克隆工程里 `SetDrawInfo` 先于 `LoadPixelShader` 调用会返回
  `0x80070490`（元素未找到），这是它的正常两阶段流程；本迁移在创建效果
  前先加载着色器，避免该中间失败。

## 许可证边界

克隆工程没有附带 LICENSE/COPYING/NOTICE。这里不声明许可证，只在本仓库
所有者的本地开发授权范围内使用；对外发行前必须补充上游授权，或替换为有
明确许可证的实现。
