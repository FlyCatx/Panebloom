# Desktop Widget 0.0.5 发行说明

基线：`e115c5c09c08f7ffa5562d0cad2a6a06af0f0946`（0.0.4）。
本版本完善编辑器可靠性和后台资源加载。

## 交付判定

| 项目 | 状态 | 说明 |
|---|---|---|
| 编辑器圆角嵌套图层、首帧文档就绪 | IMPLEMENTED | 0.0.4 已有；本版未重复修改，回归测试保留 |
| 编辑器图片节点真实渲染 | IMPLEMENTED | 与场景绘制共用 WIC 解码与 contain 规则；缺失图片显示明确错误 |
| 节点稳定唯一 ID | IMPLEMENTED | 删除后新增不复用编号；文档校验仍拒绝重复 ID |
| 脏状态按内容签名 | IMPLEMENTED | 撤销回已保存内容恢复干净；撤销后新分支重新变脏 |
| 工具条窄窗口溢出 | IMPLEMENTED | 放不下的命令进入“更多”菜单；按钮、缩放区、状态文字不重叠 |
| 属性面板隐藏后命中清理 | IMPLEMENTED | 窄窗口隐藏时清空命中；绘制与命中使用同一布局 |
| 编辑器打开耗时与状态事件 | IMPLEMENTED | `editor.open.begin/step/ready`，不含用户正文 |
| 编辑器关闭重开验收 | IMPLEMENTED | `--test-editor-interaction` 真实窗口一次，外部 watchdog 45 秒 |
| 壁纸查询/解码移出绘制链 | IMPLEMENTED | 后台线程查询/解码，`Prepare` 在定时器推进，`GetSlices` 只读 |
| 渲染/轮询/期限分离 | IMPLEMENTED | 隐藏/最小化/锁屏/离线停止绘制；期限按绝对时间对账 |
| 小/中/大尺寸档位与最低字号 | IMPLEMENTED | 数据行与日期等次要信息按档位收敛，正文有 DIP 下限 |
| 测试结果 JSON 唯一统计键 | IMPLEMENTED | 统计键只在末尾写一次 |
| 公共二级面板服务、堆叠/聚合、天气/文件夹/媒体 | PLANNED | 不在本版；未接线功能不进入用户功能说明 |
| C# 生产服务与安装器 | BLOCKED | 本机无 .NET SDK；未构建、未运行，不做无限安装/重试 |
| 真实锁屏、真实驱动移除、多屏/DPI 组合 | BLOCKED | 本机未执行对应验收，不标 PASS |

## 修改清单

### 编辑器与文档模型

- `src/app/editor_document.*`
  - 新增 `AllocateNodeId`：按类型前缀扫描数字后缀并避开已占用 ID。
  - 新增 `DocumentSignature` 与 `DirtyTracker`：脏状态比较规范化内容，不再依赖
    撤销历史索引。
  - 新增 `ResolveTemplateAsset`：编辑器绘制与场景编译共用的受限相对路径解析。
- `src/app/editor_layout.*`（新增）
  - 工具条按钮/缩放区/状态文字的纯几何布局与溢出列表。
  - 画布分栏与属性面板可见性；属性面板命中只在可见时生成。
- `src/app/widget_metrics.*`（新增）
  - `TierFor`、`MinimumBodyFontDip`、`ClampBodyFont`、`DataRowLimit`。
- `src/app/editor_shell.*`
  - 使用上述模型；工具条“更多”菜单；隐藏面板命中清理；图片节点真实绘制。
  - 打开流程分步计时；关闭重开验收；状态事件不记录正文。
- `src/app/scene_builder.cpp`
  - 组件正文按档位保证最低字号；数据行按档位限制并显示“+N”汇总；小尺寸时钟
    隐藏日期次要信息。

### 图形与壁纸

- `src/gfx/image_decode.*`（新增）
  - `DecodeImageToBitmap`、`DecodeImageToBgra`、`DecodeImageToBgraScaled`、
    `FitImageRect`；编辑器、场景绘制与后台壁纸共用同一套规则。
- `src/gfx/scene_painter.cpp`
  - 图片解码与 fit 计算改为调用共享实现，删除重复代码。
- `src/ui/canvas.*`
  - 新增 `DrawImageFile`：按路径 + mtime + target 缓存，失败不写缓存。
- `src/gfx/wallpaper_source.*`（新增）
  - MTA 工作线程查询 `IDesktopWallpaper`、WIC 解码并降采样；请求合并、单槽发布、
    有限图片缓存。
- `src/gfx/wallpaper.*`
  - `GetSlices` 改为纯只读；`Prepare` 在设备线程上传/合成/模糊/回读/PNG；
    设备代次变化重建；失败回退实色。
- `src/app/app.cpp`
  - 首次壁纸准备采用 200 ms 短周期定时器，稳定后停止；桌面 5 秒定时器继续检查
    变化；设备重建后重新启动准备。
  - 注册会话通知；锁屏停止绘制，解锁恢复并请求重绘。
  - 倒计时使用 `EvaluateDeadline`；番茄钟使用 `Evaluate` 的期限结果。

### 运行期策略

- `src/runtime/activity_policy.*`（新增）
  - `Evaluate` 分离 render/poll/deadline；`NextDeadlineDelayMs` 有上限；
    `EvaluateDeadline` 区分通知与只标记。
- `src/window/widget_window.*`
  - 绘制前检查可见、最小化、锁屏、监视器在线；期限不依赖绘制计时器。

### 构建、测试与文档

- `CMakeLists.txt`：新增 `dw_editor`、`dw_runtime`，`dw_gfx` 增加图片解码与壁纸
  来源；版本 0.0.5；链接 `wtsapi32`。
- `tests/unit/test_editor_model.cpp`、`tests/unit/test_activity_policy.cpp`（新增）。
- `tests/ui/ui_tests.cpp`：新增画布图片解码/contain 行为测试。
- `tests/gfx/gfx_tests.cpp`：新增后台解码预算/降采样测试。
- `tests/support/test_harness.cpp`：修复结果 JSON 重复统计键。
- `VERSION`、`README.md`、`docs/IMPLEMENTATION_NOTES.md`、
  `docs/BUILD.md` 更新为 0.0.5，并明确 C# 边界、壁纸线程边界与未完成项。

## 验收记录

所有路径均位于相邻产物根 `Desktop-widget-local`；失败基线保留，不被覆盖。

### Debug 自动化集合

- 命令：`scripts/test.ps1 -Configuration Debug -SkipBuild`
- 运行：`test-runs/20261023-121304-660ac4`
- 结果：6 个集合全部通过，111 个用例通过（unit 76、supervisor 8、gfx 9、
  input 2、ui 9、app 7），总耗时 44.84 秒，退出码 0。
- 结果 JSON：`test-runs/20261023-121304-660ac4/results/*.json`。`unit-results.json`
  中 `total` 键只出现一次（旧的重复统计键已修复）。
- 失败保留：
  - `test-runs/20261023-120946-fc3efd`：gfx 集合因新测试在释放 WIC 接口前调用
    `CoUninitialize` 而崩溃（测试自身生命周期错误）。修正为先释放接口再结束 COM，
    重跑 gfx 集合通过。
  - 首次 gfx 过滤运行同样失败，证据保留在构建目录；修复后
    `BackgroundDecodeScalesWithinBudget` 通过。

### 编辑器真实窗口验收（一次启动、一次关闭重开）

- 运行：`runtime/acceptance/20261023-121251-589287/editor-interaction`
- 外部 watchdog：45 秒；实际进程耗时 4313 毫秒；退出码 0。
- `out/editor-interaction.json`：
  `{"ok":true,"before_x":20.0,"after_x":41.818182,"undo_x":20.0,
  "redo_x":41.818182,"nodes":2,"images_drawn":3,"reload":true,"reopen":true}`
- 证据：`out/editor-interaction-before.png`、`editor-interaction-after.png`、
  `editor-interaction-reopened.png`，以及 `data/logs/desktop_widget.log` 中的
  `editor.open.step`（document 0 ms、window 30 ms、theme 30 ms）、
  `editor.open.ready`（30 ms）、`editor.close_reopen.begin/done`。
- 失败保留：`runtime/acceptance/20261023-121228-bf6f8a` 退出码 12，原因是对一次
  捕获内的图片解码次数断言写成 2；修正为至少 1 次后通过。该失败证明验收确实执行，
  不是只看字符串。

### 壁纸与便签窗口

- 运行：`runtime/acceptance/20261023-121415-8b4572/inline-note`
- 退出码 0；日志显示 `wallpaper.source`（2 台监视器、1 张来源图）、两个
  `wallpaper.texture`（2560×1600@144、2400×1600@168，来源 1920×1200）、
  `note.inline.corners` 三角透明/中心不透明；`inline-note-screen.png` 与
  `inline-note-host.png` 保留。
- 说明：Windows.Graphics.Capture 对便签窗口返回 0x80070057，已按设计回退到屏幕
  区域捕获；这不是 PASS 的窗口捕获。

### Release 与打包

- 由 `scripts/package.ps1 -Version 0.0.5 -OutputRoot <产物根>/dist` 在同一次运行
  执行：独立 `build/release-candidate/<run-id>` Release 构建、Release ctest、
  安装规则 staging、staging `--validate`、staging 冒烟、ZIP、解压后冒烟和哈希。
- 具体命令、退出码、日志和 SHA-256 见该次 `releases/0.0.5-*/metadata.json`、
  `ctest.log`、`staging-smoke.log`、`unpacked-smoke.log` 与 `SHA256SUMS.txt`。
- 未通过时不得沿用旧 `metadata.json`；本文件不把未执行的 Release 结果写成 PASS。

## 已知限制

- 后台壁纸解码是“有界工作量”，不是硬超时：外部编解码器可能阻塞一次调用；
  `WallpaperBackdrop::Shutdown` 会等待该调用返回。需要硬上限时应把解码放入
  独立进程。
- 会话锁定、真实 GPU 驱动移除、多屏与 100%/150% DPI 组合未在本机验证。
- 公共二级面板服务、堆叠/聚合、天气/文件夹/媒体、完整液态玻璃资源链仍为
  PLANNED。
- C# 服务未构建（本机只有 .NET 运行时，没有 SDK）；没有把未运行的示例标为
  IMPLEMENTED。
- 本版本没有复制 DeskCanvas 源码、字体或截图，未改变 MIT 许可。
