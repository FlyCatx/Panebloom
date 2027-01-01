# Desktop Widget 0.2.1 验收与状态报告

日期：2026-10-25。本报告由实际 Release 构建、6 组自动化测试、真实进程运行、监视器合成截图
与配置加载日志生成；旧版本报告只作历史资料，未代替本版结果。

## 1. 基线与版本

- 源码仓库：`Desktop-widget`。
- 起始版本：`0.2.0`；起始提交：`4dc36fe`。
- 本版版本：`0.2.1`；功能提交：`0f11034bd9e2ba3f338388b4cab549176556c34f`。
  本报告随后单独提交；发行包 `metadata.json` 记录包含本报告的最终完整 SHA。
- 工作树：提交后干净；发行包由该提交构建。
- 工具链：Visual Studio 18 / MSVC 19.51、Windows SDK 10.0.26100、CMake 4.x。
- 运行环境：Windows 10 19045，双显示器 144 DPI（DISPLAY1 / DISPLAY6），
  NVIDIA RTX 3060 Laptop GPU，DirectComposition 后端。
- 构建目录：产物根下 `build/dev-release`。所有日志、截图和测试数据均在仓库外
  `Desktop-widget-local`。

## 2. 本版实际改动

### 2.1 网格与屏幕身份（G01–G03）

- `layout::AutoWorkAreaRegion` 按 DIP 工作区、目标节距与 12 DIP 安全边距求整数
  行列；方格节距同时铺满宽高，余数两侧均分，不再返回固定 6×4 居中块。
- schema 升到 3，屏幕新增 `mode: auto | custom`。`auto` 每次按显示器工作区/DIP
  重新解析，`custom` 保留用户编辑值。旧 schema 1/2 均在首次启动迁移。
- 0.2.0 schema 2 屏幕上保存的固定 6×4 旧默认，只有与旧算法数值等价时才升级为
  `auto`；其他区域一律保留 `custom`。升级先构造候选、重排冲突、保留未放置项，
  再提交；第二次启动不再迁移。
- `MetricsForScreen` 不再对已登记但断开的屏幕回落主屏；断屏保留 `screenId`、
  `mode`、原占位和组件内容，重新连接后恢复。
- “恢复默认区域”提交当前工作区自动区域并保持 `auto` 语义；间距等实际编辑
  与自动区域比较时包含 gap，避免把用户修改误判为默认。

### 2.2 AI 来源、探针与会话（A03–A06）

- 凭据目标改为 `规范化 origin + 连接 ID`。origin 由 WinHTTP URL 解析器和
  `IdnToAscii` 生成，包含 scheme、IDNA host、有效端口，不含 path/query/userinfo。
- 旧 0.2 仅按连接 ID 保存的密钥不再被读取；删除连接时清理旧目标，用户换源后
  必须重新输入密钥。
- Models URL 与 Chat URL 不同源时，模型发现请求不带 Authorization，改为匿名
  发现；同源时才复用聊天密钥。聊天/探针请求禁用自动跨源重定向。
- 探针拆成 `kModels` 与 `kResponse`：前者 GET 模型列表，后者发送一次最小真实
  回答请求并解码 SSE/非流响应；两者都记录连接 ID、profile revision、requestId、
  模型、耗时和状态。
- `StopConversation(conversationId)` 只取消匹配会话；停止其他卡片返回 false。
  独立聊天窗口和大卡片停止均绑定自己的会话。
- AI 连接保存改为候选 + 基线回滚：磁盘保存失败时恢复内存中的已保存配置，
  表单草稿保留；删除连接先保存成功再删除凭据，避免部分成功不可恢复。

### 2.3 AI 大卡片与图标（A01–A02）

- 新增 `AiChatInput`：以组件窗口为 owner 的无边框输入宿主，内部为原生多行
  EDIT，保留 IME、选择、撤销和剪贴板；Enter 发送、Shift+Enter 换行，IME 组合
  期间 Enter 不发送，发送失败保留正文。
- 4×2/4×4 大卡片的输入区命中改为聚焦原生输入，发送按钮直接发送，不再打开独立
  窗口；仅图标尺寸（1×1、1×2、2×1、2×2、2×4）统一走 `ai.click`。
- `ai.click` 在 `click=expand` 时只执行展开并立即聚焦新实例，成功分支 return，
  不再落穿到 `OpenAiChat`；窗口模式才打开窗口。展开前重新读取实例，避免旧指针。
- 缺少默认连接时不再暗选 `connections.front()`；提示并打开服务页。
- 容器、窗口销毁、编辑模式切换和配置变化时同步/隐藏/解除输入宿主，避免悬空
  owner；组件删除时把未发送文本写回会话草稿。

### 2.4 容器、工具与系统组件（C01–C05、V02 部分）

- 容器子项使用保存的稳定 `id`，缺失时才生成 `parent.childN`；子项自己的
  `columns/rows` 进入 `UiContext`，组合面板按真实跨度布局。
- 旧时钟/天气/便签/待办/倒计时/番茄钟通过统一场景入口渲染，并把内容引用和
  常用强类型字段映射回子实例。
- 堆叠按 `last_rotate_ms + rotate_seconds` 计算当前可见索引，刷新期限与子项
  `next_update_ms` 取最早；首次 `last_rotate_ms=0` 从保存索引开始，不把 Unix
  纪元当起点。手动上一项/下一项从当前可见项继续并重置计时。
- 容器子项服务动作通过 `ResolveContainerChild` 解析为独立子实例，宿主可在
  父容器上下文中执行打开/媒体/系统动作，`PersistContainerChild` 写回子设置。
- 单位换算的 `conv.from` / `conv.to` 真实轮换单位并跳过与另一侧重复的单位；
  交换时把原输出值作为新输入并保持物理量。
- 文件夹支持分页：显示页码/总页数，上一页/下一页写入 `settings.page`，路径
  切换重置到第 1 页。
- 修复新组件面板颜色：`AddPanel` 的 `scene::Color` 之前默认白色不透明，导致
  未显式设置背景色的组件整卡白色、文字不可读；现在从空 alpha 开始再解析主题/
  实例背景色，真实截图已确认深色面板恢复。

### 2.5 液态玻璃（L01–L05）

- 位移图 BGRA 编码修正为 `[2]=R=dx`、`[1]=G=dy`，与 DisplacementMap 的
  R/G 选择一致；B 保持中性。水平/垂直方向不再共用常量通道。
- 采样区域先按 `blur*3 + 折射 + 色散` 增加 padding，再做模糊/位移/色散，最后
  由既有贝塞尔圆角遮罩裁切；位移图与卡片位图使用监视器 DPI，避免 96 DPI 与
  125%/150% 背景错位。
- 高光由光源角度与四边法线点积决定（0° 右、90° 下、180° 左、270° 上）；
  前景不再画固定水平线。tint 可归零，不再铺固定深色 AA 蒙层。
- 材质状态来自实际 `DrawGlass` 结果：首帧回退显示“已回退普通壁纸”，GPU 成功
  后才显示 GPU；日志记录 `glass.material` 的 gpu/ok/error。
- 设备代次变化时释放旧上下文和位移图；静态内容按分钟刷新，不再每秒重建。
- 真实进程截图 `glass-card.png` 显示深色玻璃、GPU 状态和右侧方向高光。

## 3. 验证证据

| 项目 | 命令/位置 | 结果 |
|---|---|---|
| Release 构建 | `scripts/build.ps1`/CMake Release | PASS，`desktop_widget.exe` 生成 |
| 单元/集成测试 | ctest `unit` | 112/112 PASS |
| 插件隔离 | ctest `supervisor` | PASS |
| 图形/壁纸/玻璃 | ctest `gfx` | 12/12 PASS |
| 输入/拖动/吸附 | ctest `input` | PASS |
| UI 几何/设置行/无障碍 | ctest `ui` | PASS |
| 进程/管理页/编辑器/崩溃重建 | ctest `app` | 10/10 PASS |
| 全量 ctest | `logs/ctest-021-final2.log` | 6/6 测试目标通过，exit 0 |
| 真实进程五种组件 | `runtime/acceptance/repair-0.2.1/widgets2/` | 5 张监视器合成 PNG |
| 玻璃 GPU 路径 | 该次运行日志 `glass.material` | 首帧 fallback，随后 `gpu=true, ok=true` |
| 文件夹分页 | `folder-card.png` | 显示 `1 / 11`，上一页/下一页命中可见 |
| 堆叠自动轮换 | `stack-card.png` | 5 秒后显示第 `2 / 2` 项天气子实例 |
| 自动网格桌面 | `runtime/acceptance/repair-0.2.1/desktop-workarea.png` | 组件从工作区左上/边缘开始，无固定居中块 |
| 单位换算 | 单元 `ConverterUnitButtonsSwapAndPreservePhysicalQuantity` | PASS |
| 网格迁移/断屏 | 单元 `LayoutMigrationUpgradesOldDefaultButPreservesCustom` 等 | PASS |
| AI 来源/停止/探针 | 单元 `AiCanonicalOriginBindsSchemeHostAndPort` 等 | PASS，本地回环服务 |

原始测试记录：`Desktop-widget-local/logs/ctest-021-final2.log` 与
`Desktop-widget-local/build/dev-release/test-work/Release/*-results.json`。
截图与运行日志：`Desktop-widget-local/runtime/acceptance/repair-0.2.1/`。

## 4. 缺陷状态

| ID | 状态 | 证据/说明 |
|---|---|---|
| G01 全屏自动网格 | IMPLEMENTED / VERIFIED | 自动区域单测五种工作区 + 真实桌面截图 |
| G02 旧 0.2 布局升级 | IMPLEMENTED / VERIFIED | schema 2 旧默认识别、custom 保留、二次迁移幂等 |
| G03 断屏不叠回主屏 | IMPLEMENTED / VERIFIED | `DisconnectedScreenKeepsPlacement...` |
| A01 大卡片原位输入 | IMPLEMENTED / PARTIAL | 原生宿主代码接入；未用真实密钥点击发送 |
| A02 展开/窗口互斥 | IMPLEMENTED / VERIFIED（路由） | `ai.click` 终结分支；展开后聚焦 |
| A03 凭据来源绑定 | IMPLEMENTED / VERIFIED | origin 单测、跨源匿名探针逻辑 |
| A04 会话取消隔离 | IMPLEMENTED / VERIFIED | `StopConversation` 单测 |
| A05 保存失败回滚 | IMPLEMENTED | 候选/基线回滚代码路径；磁盘失败未做注入点击 |
| A06 发现/响应分离 | IMPLEMENTED / VERIFIED | 本地回环真实响应探针单测 |
| L01 位移通道 | IMPLEMENTED / VERIFIED（代码） | R=dx、G=dy；gfx 玻璃测试通过 |
| L02 方向高光 | IMPLEMENTED / VERIFIED（单测） | 0/90/180/270/45 权重单测 + 截图 |
| L03 tint/真实状态 | IMPLEMENTED / VERIFIED（截图） | tint 可零；状态来自实际材质结果 |
| L04 缓存/静态刷新 | IMPLEMENTED / PARTIAL | 设备代次释放、分钟刷新；多实例缓存键未做压力测试 |
| L05 DPI/padding | IMPLEMENTED / VERIFIED（代码+截图） | 监视器 DPI、光学 padding；逐像素误差未量化 |
| C01 换算单位按钮 | IMPLEMENTED / VERIFIED | 单测 |
| C02 旧类型子项渲染 | IMPLEMENTED / PARTIAL | 截图天气子项；便签/待办输入未在容器中点击 |
| C03 子项 ID/跨度 | IMPLEMENTED / VERIFIED | 单测稳定 ID/跨度 |
| C04 真实轮换 | IMPLEMENTED / VERIFIED | 单测 + 截图第 2 项 |
| C05 子项服务动作 | IMPLEMENTED / PARTIAL | 解析/写回路径接入；全部子类型未逐项点击 |
| U01 标准设置行 | PARTIAL | AI 表单已用真实测量 + `LayoutSettingRow`；其余页面未全量迁移 |
| U02 两次测量 | PARTIAL | 文本宽度→高度→行高并在窄窗堆叠；长中文逐页未全测 |
| V01 玻璃验收 | PARTIAL | 方向/通道/GPU/截图；逐像素和多壁纸定量未执行 |
| V02 全范围闭环 | PARTIAL | 本报告不把未逐档执行的项目写成 PASS |

## 5. 组件矩阵（本版状态）

尺寸为产品声明档位；未逐档点击的项目标为 NOT_RUN，不用“注册表存在”冒充完成。

| 组件 | 尺寸 | 状态 | 本版说明 |
|---|---|---|---|
| 数字时钟 | 1×1,2×1,2×2,4×2 | IMPLEMENTED / NOT_RUN（逐档） | 真实时间；可作容器子项 |
| 模拟时钟 | 1×1,2×2,4×4 | IMPLEMENTED / NOT_RUN | — |
| 日期 | 1×1,2×1,2×2 | IMPLEMENTED / NOT_RUN | — |
| 月历 | 2×2,4×2,4×4 | IMPLEMENTED / PARTIAL | 切月/任务计数路径既有 |
| 日程 | 2×2,2×4,4×2,4×4 | IMPLEMENTED / NOT_RUN | 本地事件列表 |
| 倒计时 | 1×1,2×1,2×2,4×2 | IMPLEMENTED / NOT_RUN | 到期提醒 |
| 秒表 | 2×1,2×2,4×2 | IMPLEMENTED / NOT_RUN | 单调计时 |
| 番茄钟 | 1×1,2×1,2×2,4×2 | IMPLEMENTED / NOT_RUN | 阶段/提醒 |
| 便签 | 1×1,2×2,2×4,4×2,4×4 | IMPLEMENTED / VERIFIED（旧场景） | 原位编辑既有验收 |
| 待办 | 1×1,2×1,2×2,2×4,4×4 | IMPLEMENTED / VERIFIED（旧场景） | 详情/勾选既有验收 |
| 习惯 | 1×1,2×2,2×4,4×4 | IMPLEMENTED / NOT_RUN | 打卡/历史 |
| 课程表 | 2×2,2×4,4×2,4×4 | IMPLEMENTED / NOT_RUN | 当前/下节 |
| 目标进度 | 1×1,2×1,2×2,4×2 | IMPLEMENTED / NOT_RUN | 增加/重置 |
| 天气 | 1×1,1×2,2×1,2×2,2×4,4×2,4×4 | IMPLEMENTED / VERIFIED（渲染） | 容器子项截图“上海” |
| 系统状态 | 1×1,1×2,2×1,2×2,4×2,4×4 | IMPLEMENTED / NOT_RUN | PDH 采样 |
| 电池 | 1×1,2×1,2×2 | IMPLEMENTED / NOT_RUN | 无电池状态 |
| 控制中心 | 2×2,4×2,4×4 | IMPLEMENTED / PARTIAL | 音量/亮度服务既有 |
| 单项控制 | 1×1,1×2,2×1,2×2 | IMPLEMENTED / PARTIAL | 音量/亮度 |
| 应用启动器 | 六档至 4×4 | IMPLEMENTED / NOT_RUN | ShellExecute |
| 文件夹 | 2×2,2×4,4×2,4×4 | IMPLEMENTED / VERIFIED（分页/枚举） | 截图 1/11；打开动作未点击 |
| 常用链接 | 1×1,2×1,2×2,2×4,4×2 | IMPLEMENTED / NOT_RUN | scheme 拒绝 |
| 搜索入口 | 1×1,2×1,4×2 | PARTIAL | 仍未提供原生原位输入 |
| 媒体控制 | 2×1,2×2,4×2,4×4 | IMPLEMENTED / NOT_RUN | 本机无 SMTC 会话 |
| 图片轮播 | 1×1,2×2,2×4,4×2,4×4 | IMPLEMENTED / PARTIAL | 后台解码既有 |
| 每日一句 | 2×1,2×2,4×2 | IMPLEMENTED / NOT_RUN | 本地语料 |
| 计算器 | 2×2,4×2,4×4 | IMPLEMENTED / NOT_RUN | 四则/括号 |
| 单位换算 | 2×2,4×2 | IMPLEMENTED / VERIFIED | 单测 + 截图 |
| 取色器 | 1×1,2×2 | IMPLEMENTED / NOT_RUN | 主动取色 |
| 剪贴板 | 2×2,2×4,4×2,4×4 | IMPLEMENTED / VERIFIED（服务） | 服务测试既有 |
| 翻译 | 2×2,4×2,4×4 | IMPLEMENTED / NOT_RUN | 复用 AI；无真实密钥 |
| AI 对话 | 七档 | IMPLEMENTED / PARTIAL | 图标互斥/大卡输入/来源/探针；真实服务未点 |
| AI 摘要改写 | 通过 AI 入口 | PARTIAL | 复用 AI 模式，未逐项点击 |
| 骰子 | 1×1,2×2 | IMPLEMENTED / NOT_RUN | 有界随机 |
| 2048 | 2×2,4×4 | IMPLEMENTED / NOT_RUN | 合并/胜负 |
| 扫雷 | 2×2,4×4 | IMPLEMENTED / NOT_RUN | 首击/标记 |
| 井字棋 | 2×2,4×4 | IMPLEMENTED / NOT_RUN | 轮次/胜负 |
| 堆叠 | 2×2,2×4,4×2,4×4 | IMPLEMENTED / VERIFIED（轮换/子项） | 稳定 ID/跨度/真实轮换 |
| 组合面板 | 4×2,4×4 | IMPLEMENTED / PARTIAL | 本地网格；服务动作路径接入 |
| 液态玻璃 | 仅 2×2 | IMPLEMENTED / PARTIAL | 通道/方向/padding/状态；逐像素未测 |

## 6. 未完成与阻塞

1. 真实 AI 服务：本次未使用用户密钥，聊天上传与真实厂商响应标记 NOT_RUN；
   本地回环 HTTP 已验证流式/非流、429/500、截断 SSE、迟到事件和真实响应探针。
2. 大卡片原位输入：宿主窗口、IME 子类、Enter/Shift+Enter 和发送路由已接入，
   但没有可用密钥完成一次真实文本发送的点击验收，状态保持 PARTIAL。
3. 物理热插拔、物理锁屏/解锁、GPU 设备丢失、屏幕阅读器语音未在本次执行；
   已有模拟 `WM_DISPLAYCHANGE`、`WTS_SESSION_LOCK/UNLOCK` 和受控设备重建测试，
   不把模拟消息写成物理硬件证据。
4. 玻璃仅完成方向/通道/GPU/真实截图；未做逐像素折射误差、多壁纸定量对比和
   多尺寸实例缓存抖动压力测试。
5. 43 种组件 × 全部声明尺寸的人工逐档点击未全部执行；上表按实际证据标注。
6. 标准设置行只迁移到 AI 表单；其余管理页仍使用既有布局代码，U01/U02 保持
   PARTIAL。

## 7. 来源与许可

- 参考 TaskScheduler、DeskCanvas 与 macOS 组件库仅作行为/结构参考；本版为独立
  C++ 实现，没有复制其资产或整份源码。
- 既有第三方 cJSON 1.7.19（MIT）许可保留在 `third_party/cjson/LICENSE` 和
  `THIRD_PARTY_NOTICES.md`。
- 未引入 SF 字体、参考项目图片、私有 DWM 入口或实时桌面捕获。

## 8. 发行

- 版本 `0.2.1`；功能提交 `0f11034bd9e2ba3f338388b4cab549176556c34f`，最终发行提交见
  `Desktop-widget-local/dist/metadata.json`。
- 发行包由 `scripts/package.ps1 -Version 0.2.1` 从该提交的独立 Release 候选构建、
  安装规则 staging、ZIP 与解压冒烟生成。
- 发行目录与 ZIP SHA-256 见 `Desktop-widget-local/dist/metadata.json`、
  `PACKAGE_INFO.txt` 和 `SHA256SUMS.txt`。
- 用户数据、密钥、聊天历史、缓存和参考材料不进入发行包。
