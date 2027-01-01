# Desktop Widget 0.2.0 验收与状态报告

日期：2026-10-24。本报告由实际构建、单元/集成测试、真实进程截图与配置迁移运行生成；
没有使用旧版本报告代替本版，也没有把占位界面或模拟数据写成功能完成。

## 1. 基线

- 仓库：`仓库根目录`
- 起始提交：`5fab6b4`（release: Desktop Widget 0.1.0 …），开始时工作树干净。
- 起始版本：`0.1.0`；本版：`0.2.0`。
- 工具链：Visual Studio 18 / MSVC 19.51、CMake 4.3.1、Windows SDK 10.0.26100、
  运行环境 Windows 10 19045、双显示器 144 DPI（DISPLAY1 / DISPLAY6）。
- 构建目录：`Desktop-widget-local/build/dev-release`。

## 2. 本版实际完成

1. **组件注册表**（`src/widget/registry.{h,cpp}`）：43 个类型（含 5 个兼容旧类型）、
   分类、七档支持尺寸、默认尺寸；序列化名称与注册表由单元测试交叉校验。
2. **分区网格**（`src/layout/grid.{h,cpp}`、`src/app/layout_service.{h,cpp}`）：
   行列整数为权威位置；有效格按工作区裁剪；行优先首次适配、曼哈顿最近空位、
   拖放预览吸附、Esc/非法格回退、跨屏、屏幕稳定 ID（显示器设备名）。
3. **旧布局迁移**：schema 1 → 2；按旧 anchor/offset/size 解析、匹配最近支持跨度、
   最近格→空位→未放置；写入前备份 widget.json；幂等；未知类型保留为未放置。
4. **管理中心九类页面**：我的桌面、组件库（注册表/搜索/分类/尺寸/屏幕/添加）、
   屏幕与布局（区域步进、应用、恢复默认、未放置列表）、常规、数据与服务
   （AI 连接表单、天气与服务状态）、外观、配置方案（保存/应用/删除/导入/导出）、
   高级（插件与诊断）、关于。
5. **组件模块**：时间、效率、系统、工具、小游戏、容器、AI 与玻璃模块共 29 个新增
   组件；状态保存到每实例 `settings` 对象，换尺寸不换实例。
6. **AI**：多连接配置、Windows Credential Manager 密钥、URL 校验（HTTPS/回环、
   userinfo 拒绝）、WinHTTP 流式请求、SSE 组帧、停止/generation 防迟到回调、
   会话历史、独立聊天窗口（原生 EDIT，保留 IME）。
7. **液态玻璃**：仅 2×2 组件。Direct2D DisplacementMap + 分通道色散 + 模糊，
   输入仅系统壁纸缓存；失败回退普通壁纸；缓存按尺寸/圆角/设备代次失效。
8. **验证设施**：`--capture-widgets DIR` 输出组件场景 PNG；`--capture-ui DIR`
   输出全部管理页与编辑器 PNG。

## 3. 验证证据

| 项目 | 命令/位置 | 结果 |
|---|---|---|
| Release 构建 | `scripts/build.ps1 -Configuration Release` | PASS（见 `Desktop-widget-local/logs/build-*.log`） |
| 单元测试 | `dw_unit_tests` / ctest `unit` | 101/101 PASS（含 DPI、AI 错误/迟到、真实剪贴板/文件夹服务） |
| 插件隔离 | ctest `supervisor` | 8/8 PASS |
| 图形/壁纸 | ctest `gfx` | 12/12 PASS（含液态玻璃 GPU 路径、后台图片缓存） |
| 输入/拖动/吸附 | ctest `input` | 2/2 PASS（拖动断言改为网格吸附语义） |
| UI 几何/无障碍/统一标准 | ctest `ui` | 10/10 PASS（含 `ui_standard` 设置行测量与窄窗堆叠） |
| 进程/管理页/编辑器/崩溃重建 | ctest `app` | 10/10 PASS（含 UI 参数页真实鼠标消息、WM_DISPLAYCHANGE 重排、锁屏/解锁自测） |
| 旧布局迁移 + 双屏 | 运行 0.1.0 配置，检查写回 widget.json | 已放置、不重叠、生成 2 个屏幕区域；日志 `layout.migrated` |
| 系统服务 | 运行控制中心/文件夹/媒体/剪贴板/单项控制展示配置 | 文件夹显示真实 18 项目录；音量读取默认输出端点；媒体无会话显示空状态；见 `runtime/acceptance/system-0.2.0` |
| 显示变化 150% DPI | ctest `app` / `AppDisplayChangeReflowKeepsWindows` | 发送 WM_DISPLAYCHANGE + SPI_SETWORKAREA，窗口保持且诊断计数 1 |
| 125%/150% DPI 换算 | ctest `unit` / `LayoutServiceScalesAt125And150PercentDpi` | DIP→物理窗口矩形、边界与比例校验通过 |
| 锁屏/解锁 | ctest `app` / `AppSessionLockAndUnlockPauseRendering` | 发送 WTS_SESSION_LOCK/UNLOCK，日志记录 locked/unlocked 且正常退出 |
| 管理页截图 | `--capture-ui` | 70 张 PNG（9 页 × 2 主题 × 2 语言 + 编辑器 4 + 响应式 30） |
| 组件截图 | `--capture-widgets` | 10 个组件 PNG（场景回读，不含壁纸背景） |
| 玻璃 GPU 路径 | 运行 glass 组件日志 `glass.material` | `gpu=true, ok=true`；视觉截图未捕获壁纸合成，见阻塞 |

证据目录：

- `Desktop-widget-local/runtime/acceptance/showcase-0.2.0/ui/`
- `Desktop-widget-local/runtime/acceptance/showcase-0.2.0/widgets/`
- `Desktop-widget-local/runtime/acceptance/smoke-0.2.0/`（迁移后配置与日志）
- `Desktop-widget-local/test-runs/`（每次运行的 results JSON 与 test-summary.json）

## 4. 阶段状态

| 阶段 | 状态 | 说明 |
|---|---|---|
| P0 基线与注册表 | IMPLEMENTED / VERIFIED | 注册表与类型名一致性测试通过；旧数组入口已被组件库替换 |
| P1 网格与迁移 | IMPLEMENTED / VERIFIED（部分场景 NOT RUN） | 单元测试覆盖七档、占位、最近空位、迁移幂等；真实 150% DPI 热插拔未执行 |
| P2 主设置与界面标准 | PARTIAL | 九页可打开并截图；“参数”页覆盖标量/容器/列表；已修复四类 ID 区间冲突：弹窗 >=4000、屏幕选择吞步进/应用、组件库类型吞添加/尺寸、方案应用/删除/导出重叠，以及快捷启动行按钮只响应索引 0 的问题；链接列表、屏幕间距应用、快捷启动第 2 行删除+应用、组件库首卡添加、AI 新建+保存、配置方案保存/删除通过真实 WM_LBUTTONDOWN/UP 消息验证，导出/导入文件链路已测；其余页面按钮未逐一点击 |
| P3 现有组件七档 | PARTIAL | 注册表声明全部档位；场景按分档布局；逐组件逐档人工回归 NOT RUN |
| P4 系统/文件/媒体/工具 | PARTIAL | 音频端点/文件夹枚举/剪贴板监听/媒体 SMTC/主动取色已接入宿主服务；文件夹分页和部分工具动作仍缺；亮度已接 WMI |
| P5 AI | PARTIAL | 配置、凭据、流式服务、聊天窗口已实现；真实流式回答与 /models 探针成功，401/429/500/截断 SSE/迟到事件已覆盖；测试按钮无密钥错误路径已点击验证 |
| P6 其余组件/游戏/容器 | PARTIAL | 规则与渲染实现；容器参数页可添加/移除子项；交互场景 NOT RUN |
| P7 2×2 液态玻璃 | PARTIAL | GPU 折射/色散路径已由 gfx 测试自动执行；监视器合成截图含背景，未做逐像素误差与多壁纸定量对比 |
| P8 集成与交付 | PARTIAL | 构建、测试、发行打包完成；交叉场景（热插拔、锁屏、设备丢失期间 AI 流）未执行 |

## 5. 组件矩阵

图例：IMPLEMENTED=代码与入口存在；VERIFIED=有运行证据；PARTIAL=只完成部分路径；
NOT_IMPLEMENTED=未实现；NOT_RUN=未执行验证；BLOCKED=环境不具备。

| 组件 | 支持尺寸 | 设置 | 数据/交互 | 保存恢复 | 错误状态 | 证据 | 状态 |
|---|---|---|---|---|---|---|---|
| 数字时钟 | 1×1,2×1,2×2,4×2 | 旧属性页 | 真实时间 | 配置 | 无 | app/启动截图 | IMPLEMENTED / NOT_RUN（逐档） |
| 模拟时钟 | 1×1,2×2,4×4 | 无专属 | 真实时间 | 配置 | 无 | `widgets/analog.png` | IMPLEMENTED / VERIFIED（渲染） |
| 日期 | 1×1,2×1,2×2 | 无专属 | 本地日期 | 配置 | 无 | `widgets/date.png` | IMPLEMENTED / VERIFIED（渲染） |
| 月历 | 2×2,4×2,4×4 | 旧属性页 | 任务计数/切月 | 配置+内容 | 内容缺失路径 | 单元/进程测试 | IMPLEMENTED / PARTIAL |
| 日程 | 2×2,2×4,4×2,4×4 | 参数页事件列表（日期/开始/结束/标题） | 读取 settings.events | 配置 | 空列表/字段校验 | 列表规格单元测试 | PARTIAL（编辑 UI 已实现，点击未回归） |
| 倒计时 | 1×1,2×1,2×2,4×2 | 属性页 | 到期提醒 | 配置 | 到期 | 既有测试 | IMPLEMENTED / PARTIAL |
| 秒表 | 2×1,2×2,4×2 | 无 | 开始/暂停/复位 | settings | 未运行 | 场景模块 | IMPLEMENTED / NOT_RUN |
| 番茄钟 | 1×1,2×1,2×2,4×2 | 属性页 | 阶段/提醒 | 配置 | 到期 | 既有测试 | IMPLEMENTED / PARTIAL |
| 便签 | 1×1,2×2,2×4,4×2,4×4 | 属性页 | 原位编辑 | 内容库 | 冲突/回收站 | 既有验收 | IMPLEMENTED / VERIFIED（旧场景） |
| 待办 | 1×1,2×1,2×2,2×4,4×4 | 属性页 | 勾选/详情 | 内容库 | 内容缺失 | 既有验收 | IMPLEMENTED / VERIFIED（旧场景） |
| 习惯 | 1×1,2×2,2×4,4×4 | 参数页习惯名称列表 | 今日打卡 | settings | 无 | 列表规格单元测试 | PARTIAL（编辑 UI 已实现，点击未回归） |
| 课程表 | 2×2,2×4,4×2,4×4 | 参数页课程列表（星期/开始/结束/名称/地点） | 当前/下节 | settings | 空列表/字段校验 | 列表规格单元测试 | PARTIAL（编辑 UI 已实现，点击未回归） |
| 目标 | 1×1,2×1,2×2,4×2 | 参数页（标题/目标/当前/单位） | 增加/重置 | settings | 无 | 场景模块 | PARTIAL |
| 天气 | 1×1,1×2,2×1,2×2,2×4,4×2,4×4 | 属性页 | 真实 Open-Meteo | 配置 | 过期/失败 | 0.1.0 测试 | IMPLEMENTED / PARTIAL |
| 系统状态 | 1×1,1×2,2×1,2×2,4×2,4×4 | 属性页 | PDH/IP Helper | 配置 | 不可用 | 单元测试 | IMPLEMENTED / NOT_RUN（逐档） |
| 电池 | 1×1,2×1,2×2 | 无 | 电池快照 | 配置 | 无电池 | `widgets/battery.png` | IMPLEMENTED / VERIFIED（渲染） |
| 控制中心 | 2×2,4×2,4×4 | 无 | 音量/静音、媒体命令、亮度 ±10、系统设置 | 配置 | 无设备时明确不可用 | `brightness-0.2.0/widgets/control.png` | PARTIAL / VERIFIED（音量/亮度读取） |
| 单项控制 | 1×1,1×2,2×1,2×2 | 参数页（类型/名称/状态） | 音量/静音、亮度 50/100 真实动作 | settings | 不支持时打开设置 | `brightness-0.2.0/widgets/toggle.png` | IMPLEMENTED / VERIFIED（亮度读取） |
| 应用启动器 | 1×1…4×4 | 属性页 | 真实 ShellExecute | 配置 | 无效目标 | 既有测试 | IMPLEMENTED / PARTIAL |
| 文件夹 | 2×2,2×4,4×2,4×4 | 参数页路径 + 选择文件夹 | 异步枚举、打开、上一级、刷新 | settings | 无权限/空目录 | `FolderServiceEnumeratesSortsAndReportsErrors`；`system-0.2.0/widgets/folder.png` | VERIFIED（服务/枚举）；打开动作 NOT_RUN |
| 常用链接 | 1×1,2×1,2×2,2×4,4×2 | 参数页链接列表（名称/URL） | 打开 http(s)；管理按钮定位到参数页 | settings | scheme 拒绝 | 列表规格单元测试 | PARTIAL（点击未回归） |
| 搜索入口 | 1×1,2×1,4×2 | 参数页查询词 | 设置内条目过滤；无匹配时 Bing 搜索 | settings | 空查询打开参数页 | 参数页单元测试 | PARTIAL（点击未回归） |
| 媒体控制 | 2×1,2×2,4×2,4×4 | 无 | 真实 SMTC 会话/播放暂停/上下首/封面/分段进度跳转 | 封面缓存 | 无会话空状态 | `system-0.2.0/widgets/media.png` | IMPLEMENTED / NOT_RUN（本机无会话） |
| 图片轮播 | 1×1,2×2,2×4,4×2,4×4 | 参数页目录/间隔/填充 | 目录枚举 + 绝对路径图片绘制/上一张/下一张 | settings | 空目录/解码失败 | `slides-0.2.0/widgets/slides.png`；`HostImageCacheDecodesOffThreadAndReusesResult` | VERIFIED（后台解码/显示） |
| 每日一句 | 2×1,2×2,4×2 | 参数页偏移 | 本地语料+日期 | settings | 无 | 场景模块 | IMPLEMENTED / NOT_RUN |
| 计算器 | 2×2,4×2,4×4 | 无 | 四则/括号 | settings | 表达式错误 | `widgets/calc.png` | IMPLEMENTED / NOT_RUN（点击） |
| 单位换算 | 2×2,4×2 | 参数页类别/单位/数值 | 显示换算 | settings | 无 | 参数页单元测试 | PARTIAL（换算按钮未接） |
| 取色器 | 1×1,2×2 | 参数页 HEX | 全屏主动取色/取消/复制 | settings | 无 | 代码路径 | IMPLEMENTED / NOT_RUN（交互） |
| 剪贴板 | 2×2,2×4,4×2,4×4 | 参数页开关 | 监听/复制回/清空、容量 20 | settings（历史会话内） | 空/未开启 | `ClipboardServiceCapturesClearsAndCopies` | VERIFIED（服务层） |
| 翻译 | 2×2,4×2,4×4 | 参数页目标语言/输入/连接 | AI 会话发送/停止，终态回写结果 | settings + ai 会话 | 未配置模型连接 | `slides-0.2.0/widgets/translate.png` | IMPLEMENTED / NOT_RUN（无密钥） |
| AI 对话 | 全部七档 | 服务页连接表单 + 测试连接/模型列表 + 参数页（连接/点击行为） | 流式请求/停止/历史；异步 GET /models | ai.json/历史 | 明确状态 | 真实流式回答与探针 `ai-real-0.2.0`，URL/429/500/迟到单测 | VERIFIED（聊天/探针后端，测试按钮无密钥路径） |
| 骰子 | 1×1,2×2 | 参数页（数量/面数） | 真随机/有界 | settings | 无 | `widgets/dice.png` | IMPLEMENTED / NOT_RUN |
| 2048 | 2×2,4×4 | 无 | 合并/分数/胜负 | settings | 无 | 场景模块 | IMPLEMENTED / NOT_RUN |
| 扫雷 | 2×2,4×4 | 未提供难度 | 首击安全/标记 | settings | 失败/胜利 | `widgets/mine.png` | IMPLEMENTED / NOT_RUN |
| 井字棋 | 2×2,4×4 | 无 | 双人/简单对手 | settings | 平局 | `widgets/ttt.png` | IMPLEMENTED / NOT_RUN |
| 堆叠 | 2×2,2×4,4×2,4×4 | 参数页添加/移除子项 | 子项渲染/轮换/路由 | settings | 空容器 | 场景模块 | PARTIAL（添加子项未点击回归） |
| 组合面板 | 4×2,4×4 | 参数页添加/移除子项（自动找空 2×2） | 本地网格/子项路由 | settings | 越界跳过 | 场景模块 | PARTIAL（添加子项未点击回归） |
| 液态玻璃 | 仅 2×2 | 参数页（模糊/折射/色散/染色/高光/方向/模式） | 真实折射/色散/回退 | settings | 回退普通壁纸 | `GlassMaterialRunsGpuPathAndProducesPixels`（dispersion 改变输出）；`widgets-screen/glass.png` | PARTIAL / VERIFIED（GPU 路径+合成截图，差异未量化） |

## 6. 未完成与阻塞（不得当作 PASS）

1. **AI 连接验证**：已验证流式请求和 `/models`，本地测试覆盖限流、服务错误、截断 SSE 和迟到事件。
2. **仍缺的系统/工具链**：亮度仅支持 WMI 可写的内置屏，外接屏回退设置页；翻译
   复用 AI 会话，已随聊天链路验证。文件夹枚举、剪贴板监听、SMTC 会话读取、
   音量/静音、主动取色、媒体封面/进度跳转、容器子项与四类列表编辑均已接入。
3. **参数页边界**：属性面板“参数”页覆盖标量参数、容器子项和链接/日程/习惯/
   课程表列表；仍有媒体/控制中心等无参数组件显示“没有可编辑参数”，属预期。
4. **逐档与交叉场景**：七档逐个切换、物理热插拔、物理锁屏、设备丢失、AI 流中
   删除组件等未全部执行。已有 125%/150% DPI 布局单测与合成锁屏/显示变化测试。
5. **液态玻璃视觉证据**：`glass.material` 记录 GPU 路径成功；`--capture-widgets`
   现在优先监视器合成截图（含壁纸/桌面），窗口抓取失败才回退场景。已取得含背景的
   `glass.png`，但未做逐像素折射误差或不同壁纸的定量对比。
6. **真实设备交互**：音量/静音点击、文件夹打开/上一级、媒体控制命令、屏幕取色
   仍只在代码路径与空/有数据状态下验证；剪贴板与文件夹服务已有真实系统/文件系统
   单元测试，但对应组件按钮未点击。
7. **轮播解码路径**：轮播与媒体封面已改为 `HostImageCache` 后台 WIC 解码，绘制线程
   只上传 BGRA；`--capture-widgets` 会等待首帧。尚未做多图快速切换压力测试。

## 7. 来源与许可

- 参考代码：TaskScheduler、DeskCanvas、macOS 组件库仅作行为/结构参考，未复制其
  资产或整份源码；本项目 AI 适配与网格/组件实现为独立 C++ 实现。
- 既有第三方：cJSON 1.7.19（MIT），许可证保留在 `third_party/cjson/LICENSE` 与
  `THIRD_PARTY_NOTICES.md`。
- 未引入 SF 字体、参考项目图片或私有 DWM/实时桌面捕获。

## 8. 发行位置

- 源码：本仓库 `0.2.0` 提交。
- 发行包：`Desktop-widget-local/dist/`（由
  `scripts/package.ps1 -Version 0.2.0 -OutputRoot <dist>` 生成，包含 staging、
  ZIP、SHA256 与 metadata）。
- 用户数据、密钥、缓存、旧构建不进入发行包。
