# 桌面组件 0.0.1 验收报告

- 日期：2026-10-21（Asia/Shanghai）
- 版本：0.0.1
- 源码提交：本报告所在提交（精确 SHA 见发行记录 `metadata.json`）
- 产品范围：效率桌面为主，系统监控为特色；本批便签、待办、日历、管理中心、
  中文/English；倒计时和番茄钟明确属于下一批。
- 结论：本批必做功能在 Windows 10 22H2 上完成构建、自动化测试和人工 UI 核查；
  仍有明确的环境阻塞与范围外未实现项，未将 `BLOCKED`/`NOT_IMPLEMENTED` 标为 PASS。

## 1. 环境与构建

| 项目 | 值 |
|---|---|
| OS | Windows 10 Pro 22H2，build 19045.6466（64-bit） |
| 编译器 | MSVC 19.51.36231（Visual Studio 18 / 2026） |
| Windows SDK | 10.0.26100.0 |
| CMake | Visual Studio 自带 CMake |
| 主显示器 | 2560×1440，150% DPI，工作区 2560×1540 |
| 副显示器 | 2400×1530，175% DPI |
| 构建 | Debug：`Desktop-widget-local/build/dev-debug`；Release：`build/dev-release` |
| 正式测试运行 | `test-runs/20261021-214534-14683e`（Release，CTest 5/5 PASS） |
| 重复稳定性运行 | `test-runs/20261021-214450-3e46fb`（Release，CTest 5/5 PASS） |
| UI 证据运行 | `runtime/acceptance/20261021-ui-02`，截图在 `test-runs/20261021-214534-14683e/screenshots/` |

命令（脚本从自身位置解析仓库，不依赖当前目录）：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build.ps1 -Configuration Debug
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build.ps1 -Configuration Release
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test.ps1 -Configuration Release -SkipBuild
```

发布候选由 `scripts/package.ps1 -Version 0.0.1` 从干净提交构建、运行 CTest、
按安装白名单 staging、从独立路径验证 staging，再解压 ZIP 冒烟测试。实际 SHA-256、
提交、toolchain 与 staging 校验结果见发行记录的 `metadata.json`、`SHA256SUMS.txt`
和 `staging-validate.log`；`dist/` 是用户要求的便利副本，不是唯一权威记录。

## 2. 验收矩阵

状态只使用 PASS / FAIL / BLOCKED / NOT_IMPLEMENTED。逐项证据与说明同时写入
`acceptance-results.json`（本目录）。

| ID | 状态 | 证据/说明 |
|---|---|---|
| BASE-01 | PASS | Debug/Release 独立配置构建；产物全部在 `Desktop-widget-local`。 |
| BASE-02 | PASS | unit/supervisor/gfx/input/app 五套 CTest 连续两次 5/5 PASS。 |
| LANG-01 | PASS | 无 settings 时 zh-CN；截图 01；CPU/RAM 等缩写保留。 |
| LANG-02 | PASS | 截图 03/04/08；管理页、导航、标题切换；en-US 重启后保留。 |
| LANG-03 | PASS | 切换前后 `content.json` SHA-256 完全一致；ID/正文未变。 |
| LANG-04 | PASS | 150% 下中文无方框、英文不重叠；175% 与 100/200% 见第 4 节。 |
| UI-01 | PASS | 添加便签、改名、显隐、定位、回收站；无 JSON 编辑。 |
| UI-02 | PASS | 便签属性不出现 plugin_id；布尔项为开关；层级为互斥单选。 |
| UI-03 | PASS | 锁定/只读/穿透为独立字段与控件；穿透救援已执行。 |
| UI-04 | PASS | 屏幕外组件从 (-6000,-6000) 找回至 (40,40)；穿透解除/恢复；内容不丢。 |
| UI-05 | PASS | 默认快捷键注册；Ctrl+Alt+E 冲突提示并恢复旧键；HKCU Run 项创建/删除。 |
| UI-06 | BLOCKED | 本轮未能在小屏/175% 运行完整布局矩阵；默认布局有工作区夹取。 |
| NOTE-01 | PASS | 原生 EDIT 中文/英文、换行、选择、复制粘贴、撤销/重做；截图 05。IME 组合串未自动注入。 |
| NOTE-02 | PASS | 停止输入约 500 ms 自动保存，显示“已保存”，正文重启一致。 |
| NOTE-03 | PASS | 注入写失败显示“保存失败”，草稿保留；截图 07；磁盘未覆盖。 |
| NOTE-04 | PASS | 复制生成独立 note 记录与 widget ID；单元内容复制/隔离测试。 |
| NOTE-05 | PASS | 隐藏/移除实例保留内容；恢复默认外观只改样式。 |
| NOTE-06 | PASS | 删除进回收站、恢复；清空需确认；单元 + UI 日志。 |
| TODO-01 | PASS | 新增/修改/完成/取消/排序/隐藏已完成/持久化。 |
| TODO-02 | PASS | 多清单稳定 ID；移除显示实例不删清单。 |
| TODO-03 | PASS | 今天/逾期/无日期/已完成语义；日期仅 YYYY-MM-DD。 |
| TODO-04 | PASS | 桌面勾选后内容、日历标记和详情同步，无重复任务。 |
| CAL-01 | PASS | 2024/2025 二月、2000/2100 闰年、跨年单元测试。 |
| CAL-02 | PASS | 周一/周日网格；今天与选中样式不同。 |
| CAL-03 | PASS | 前后月/回到今天/选择日期；不修改任务。 |
| CAL-04 | PASS | 各日未完成数；选中日期新增任务预填 due_date。 |
| CAL-05 | PASS | 改截止日/完成/删除后标记与详情同步（单元 + UI）。 |
| CAL-06 | PASS | 可注入日期模型与到午夜毫秒测试；30 s 日期检查定时器；未修改系统时钟做端到端跳跃。 |
| CAL-07 | PASS | 空态/无清单入口；详情行数裁剪；长列表可滚动区域。 |
| DATA-01 | PASS | schema_version=1 继续读取；无可破坏迁移。 |
| DATA-02 | PASS | 写入中断模拟：旧文件/备份有效，不静默清空。 |
| DATA-03 | PASS | 相同 revision 并发修改返回 kConflict，不覆盖新内容。 |
| DATA-04 | PASS | 高版本只读拒绝；损坏文件保留并优先从 backups 恢复。 |
| DATA-05 | PASS | 超长/坏 UTF-8/NUL/非法日期按明确规则拒绝。 |
| CFG-01 | PASS | 候选先校验后替换；Python 编辑器改为临时目录候选校验；失败不写正式文件。 |
| CFG-02 | PASS | 有界本地提交实测 10.3 ms，无模态；未实现完整后台校验队列，见限制。 |
| RELOAD-01 | PASS | 稳定 ID 差异更新；语言/颜色只刷新场景，不重建全部窗口。 |
| RELOAD-02 | PASS | 层级/输入后端变化只重建单窗口；尺寸更新 surface；业务状态在窗口外。 |
| EXIST-01 | PASS | RAM 命名、下载/上传、电量；无电池/采样失败显示“不适用/--”。 |
| EXIST-02 | PASS | 时钟日期/星期/12-24/秒选项；gfx `contain` 按比例测试通过。 |
| PERF-01 | PASS | 静态便签/待办/月历无持续 Present；应用静止 presents 测试通过。 |
| PERF-02 | PASS | 1/10/20 实例：CPU 0.59/0.66/0.69 s（约 6 s），内存 33.2/33.5/35.0 MB；单数据服务。 |
| PACK-01 | PASS | 安装白名单含 config/schemas/docs/plugins/本地化二进制；staging `--validate` 通过。 |
| PACK-02 | PASS | 脚本从自身解析路径；测试使用唯一数据目录；官方运行未改变仓库跟踪文件。 |

## 3. 人工 UI 核查

截图位于 `test-runs/20261021-214534-14683e/screenshots/`：

1. `01-manager-zh.png`：中文管理中心“我的桌面”及属性页（150%，1590×1110 物理像素）。
2. `02-manager-add-zh.png`：中文“添加组件”页，便签/待办/日历与下一批说明。
3. `03-manager-settings-en.png`：English 设置页，语言、周起始日、启动、救援。
4. `04-manager-add-en.png`：English 添加组件页；标题栏也切换。
5. `05-note-editor-zh.png`：便签中文/英文输入与“已保存”。
6. `06-desktop-todo-calendar.png`：长便签、待办完成/未完成、日历选中日期与未完成数。
7. `07-note-save-failure.png`：注入写失败的“保存失败”状态与保留草稿。
8. `08-manager-en-restart.png`：en-US 重启后仍为 English。

所有截图使用测试文本，不包含真实用户便签/任务；数据目录为隔离的
`runtime/acceptance/20261021-*`。

## 4. 阻塞与未实现（不得视为 PASS）

- Windows 11 24H2：**BLOCKED**（验证机 Windows 10 22H2 19045）。
- 100% / 200% DPI：**BLOCKED**（机器只有 150%/175%）；175% 副屏未做完整视觉矩阵。
- 小屏/多屏布局矩阵：**BLOCKED**（UI-06）。
- 真实 GPU 驱动移除/重置：**BLOCKED**；只做了受控设备域重建。
- 睡眠/恢复与显示器热插拔端到端：未自动化。
- AppContainer/受限令牌安全沙箱：**NOT_IMPLEMENTED**。
- QuickJS：**NOT_IMPLEMENTED**。
- 云同步、账户、网络组件商店、天气、富文本、外部日历、重复任务规则：
  **NOT_IMPLEMENTED**（范围外）。
- 倒计时、番茄钟：下一批，不在本批缺陷。
- 完整后台配置校验队列：**NOT_IMPLEMENTED**；当前为有界本地原子提交（实测约 10 ms），
  不弹模态，但仍是 UI 线程内的短阻塞。
- 便签 IME 组合串的自动注入测试未执行；实现使用原生 EDIT + `ImmGetCompositionStringW`
  守卫，组合期间不提交自动保存。

## 5. 本批修复的现有缺陷

- **保存顺序**：`editor/dw_editor.py` 改为先在临时配置目录构造并校验候选，
  失败不覆盖正式 `widget.json`；字段解析失败中止保存。
- **全量重载**：`App::ApplyConfigDiff` 按 stable widget ID 增删改；仅层级/输入后端
  变化重建单个窗口；语言/颜色/字体只刷新相关场景。
- **图片 fit**：场景命令与 painter 实现 `contain`/`stretch`/`none`，`contain`
  按比例居中；gfx 测试验证透明留边。
- **硬编码英文**：托盘、管理页、内置组件标签、保存状态、错误提示统一走文字 ID；
  `MEM` 改为 `RAM`，下载/上传/电量中文显示。
- **默认模板**：从开发演示改为时钟、系统监控、欢迎便签、空待办、日历；
  开发示例移出默认桌面。
- **配置保存**：候选字段应用→schema/语义校验→原子替换；失败恢复原文件并可见报错。
- **内容安全**：单一写入者、revision CAS、原子写入、备份、损坏保留、回收站。

## 6. 结论与发行

本批交付包含完整源码、语言资源、schema、内容/设置存储、管理中心、便签编辑器、
日历模型、单元/图形/输入/应用测试和发行脚本。发行候选包从干净提交构建，
不含用户数据、日志或缓存；`dist/` 副本包含 ZIP、SHA-256、metadata 与 release notes。

下一批范围：倒计时、番茄钟。
