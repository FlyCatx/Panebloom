# Desktop Widget 0.1.0 发行说明

基线：0.0.5 / `61b1de94c2424109a9ca50e918ef74a7ca0782b0`。
本版本完善壁纸、图形、活动策略、面板和待办，并新增天气组件。

## 交付判定

| 项目 | 状态 | 说明 |
|---|---|---|
| F01 壁纸内容键缓存 | VERIFIED | 查询序号不参与 key；相同来源不重传/重模糊；直接 GPU 位图绘制，无运行期 PNG 往返 |
| F02 编辑器图片异步 | VERIFIED | ImageAssetService 后台解码、UI 上传、绘制只读；缺失/加载占位；文档清理释放资源 |
| F03 数据采样活动接线 | VERIFIED | owner 租约；零订阅等待事件；恢复重建差分基线；渲染/期限分离 |
| F04 壁纸失败缓存 | IMPLEMENTED_UNVERIFIED | 失败 30 s TTL、手动重试入口、COM 失败可见错误；未做故障注入 UI 验证 |
| F05 壁纸字节预算/LRU | IMPLEMENTED_UNVERIFIED | 64 MiB 预算、LRU 淘汰、无淘汰则拒绝新增；单元测试覆盖内容复用，未单独压测预算边界 |
| F07 完成通知 | VERIFIED | 工作线程完成后合并 PostMessage；应用立即 Prepare，5 s 定时器只作兜底 |
| 公共 PanelService | VERIFIED | owner+key 单例、250 ms 冷却、Esc/失去激活/owner 删除关闭、工作区夹取、焦点回归 |
| 待办→详情闭环 | VERIFIED | 新增、勾选、原子保存、卡片刷新、关闭重开、Esc、外部点击 |
| 天气 | VERIFIED | Open-Meteo 真实 HTTP；同地点共享请求；当前/逐小时/7 天；stale/error；卡片与详情面板；经纬度/单位/刷新编辑 |
| 天气城市搜索 | PARTIAL | 当前用经纬度/地点名编辑；未接入 geocoding 搜索结果列表 |
| SharedProvider | PARTIAL | 天气按 key 单飞/TTL/失败旧值；通用 provider 未抽成独立模板供媒体复用 |
| SettingsSession | PARTIAL | 沿用 0.0.5 的 per-widget 草稿/取消/应用；未新增跨文件事务日志或冲突 UI |
| 文件夹 / 媒体 / 堆叠 / 聚合 / 场景预设 / 玻璃 | PLANNED | 未实现；不在用户功能说明中 |
| C# 生产服务 | BLOCKED | 本机无 .NET SDK，未构建 |

## 主要修改

### 壁纸与图形

- `src/gfx/wallpaper.*`：`Prepare` 按内容键（来源、显示方式、监视器、DPI、模糊参数、
  设备代次）复用 `ID2D1Bitmap`；删除 CPU 回读、PNG 编码与磁盘缓存；`Draw` 只读
  位图并直接绘制；64 MiB 预算与 LRU 淘汰。
- `src/gfx/surface.*`、`src/gfx/scene_painter.*`：新增遮罩内背景回调，避免为了
  绘制壁纸而构造 PNG 场景命令。
- `src/gfx/wallpaper_source.*`：失败项 30 s TTL、手动 `RetryFailed`、64 MiB
  字节预算 LRU、只接受更新完成序号、完成回调；COM 初始化失败发布可见错误。
- `src/gfx/image_asset.*`：后台 WIC 解码、失败短 TTL、目标绑定上传缓存、按 target
  释放；`src/ui/canvas.*` 只接受已上传位图，不再在绘制中 stat/decode。
- `src/app/editor_shell.*`：图片请求、50 ms 轮询、文档代次清理、加载/缺失状态；
  关闭重开等待图片稳定后截图。

### 运行期活动

- `src/data/data.*`：`Sampler::ResetDeltas`；`Service::Acquire/Release` 按 owner
  计数；零 owner 时条件变量等待；恢复后首个样本不伪造 CPU/网络速率。
- `src/app/app.cpp`：数据/插件窗口可见性同步租约；锁屏释放、解锁重建；诊断输出
  订阅数；天气完成通知与 60 s TTL 检查。
- `src/runtime/activity_policy.*`：保留 0.0.5 的渲染/轮询/期限分离。

### 面板与待办

- `src/runtime/panel_service.*`：单实例状态机、冷却、owner 清理、工作区定位、
  刷新/重定位；单元测试覆盖单例、冷却、独立 owner、负坐标夹取。
- `src/ui/secondary_panel_window.*`：复用现有窗口外壳；Esc、失去激活、红色按钮
  统一关闭；模态输入期间暂停自动关闭；关闭后焦点回归 owner。
- `src/app/todo_panel.*`：详情面板；任务行勾选、新增、保存错误提示；写入唯一
  `ContentStore`；验收覆盖点击→勾选→原子保存→关闭重开→Esc→失去激活。

### 天气

- `src/data/weather.*`：WinHTTP HTTPS GET、512 KiB 限制、8 s 超时、JSON 校验；
  key=(纬经度 3 位小数,单位)，单飞/TTL 10 分钟/8 条缓存；失败保留旧值标 stale；
  逐小时从当前小时开始。
- `src/app/weather_panel.*`：当前、逐小时、7 天；更新与地点/经纬度/单位/刷新频率
  编辑；保存回宿主配置。
- `src/app/scene_builder.*`：天气卡片、尺寸档位、详情/更新命中；不显示 0 度假值。
- `src/config/config.*`、`schemas/widget.schema.json`、`management_window.*`：
  新类型、字段校验、创建入口、默认值；旧的未知字段仍拒绝。
- 天气真实验收：Open-Meteo 返回上海 21.9 °C、24 小时、7 天、`Asia/Shanghai`。

## 验收记录

路径均相对 `Desktop-widget-local`。

### Debug 自动化

- 命令：`scripts/test.ps1 -Configuration Debug -SkipBuild`
- 运行：`test-runs/20261023-130717-bf5ac2`
- 结果：6 个集合全部通过，121 个用例通过（unit 85、supervisor 8、gfx 10、
  input 2、ui 9、app 7），45.25 秒，退出码 0；运行前后仓库状态未变化。
- 结果 JSON：`test-runs/20261023-130717-bf5ac2/results/*.json`；统计键唯一。

### 编辑器真实窗口

- 运行：`runtime/acceptance/20261023-130655-70f7a2/editor-interaction`
- 退出码 0，外部 45 秒 watchdog 下实际 4615 ms；结果：
  `{"ok":true,"before_x":20.0,"after_x":41.818182,"undo_x":20.0,
  "redo_x":41.818182,"nodes":2,"images_drawn":3,"reload":true,"reopen":true}`
- 证据：`before/after/reopened.png` 与 `desktop_widget.log` 中
  `editor.open.step`、`editor.close_reopen.begin/done`。图片由后台服务解码，
  绘制截图不再出现“图片加载中”占位。

### 待办详情面板

- 运行：`runtime/acceptance/20261023-130655-284936/todo-panel`
- 退出码 0；`todo-panel-acceptance.json`：
  `{"ok":true,"widget":"todo-main","task":"task-3b768759d8e29f9f","done":true,
  "esc_closed":true,"outside_closed":true,"saved_revision":4}`
- 证据：`todo-panel.png`、`desktop_widget.log` 中 `todo.panel.toggle` 与
  `todo.panel.acceptance`。点击行后 `ContentStore` 已原子保存，关闭重开保持勾选，
  Esc 与失去激活都会关闭。

### 天气（真实网络）

- 运行：`runtime/acceptance/20261023-130655-154bf2/weather`
- 退出码 0；`weather-acceptance.json`：上海 21.9 °C、code 3、24 小时、7 天、
  `Asia/Shanghai`、非 stale；`weather-card.png` 显示 13:00–16:00 逐小时（从当前
  小时开始），不是 00:00 的旧数据。
- 共享请求/解析/TTL/stale/错误由 unit 的 4 个天气用例覆盖（fake transport）。

### Release 与打包

- 由 `scripts/package.ps1 -Version 0.1.0 -OutputRoot <产物根>/dist` 在同一运行完成：
  独立 Release 候选构建、Release ctest、安装规则 staging、staging `--validate`、
  staging 冒烟、ZIP、解压后冒烟、哈希。
- 具体退出码与 SHA-256 见该次 `releases/0.1.0-*/metadata.json`、`ctest.log`、
  `staging-smoke.log`、`unpacked-smoke.log` 与 `SHA256SUMS.txt`。

## 已知限制

- 壁纸来源工作线程仍需等待单次 WIC/HTTP 调用返回；不承诺硬超时。需要硬上限时
  应放入独立进程。
- 天气依赖公网；离线只显示 stale/error，不提供离线历史。城市搜索未实现。
- 文件夹、媒体、堆叠、聚合、玻璃、场景预设、网格迁移未实现。
- 设置仍是 per-widget 草稿；跨文件提交没有事务日志。
- 会话锁屏、真实 GPU 驱动移除、多屏/DPI 实机组合未验证。
- 本版本未复制 DeskCanvas 源码/字体/截图，许可边界不变。
