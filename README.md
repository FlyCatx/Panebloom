# 桌面组件 0.0.1

**效率桌面为主，系统监控为特色。** 这是一个使用 Win32、DXGI、D3D11、
Direct2D、DirectWrite、WIC 与 DirectComposition 实现的原生 Windows 桌面组件宿主。
渲染路径使用 C++，公共插件边界保持 C ABI；社区插件 DLL 只在独立的
`plugin_worker.exe` 中加载。

0.0.1 是本地开发发行版。实际验证范围、通过/失败/阻塞状态以
[验收报告](docs/ACCEPTANCE_REPORT.md) 为准；不要把功能清单当成所有平台都已验证的声明。

## 本批完成

- **简体中文为默认界面**，设置中可切换 English。托盘、管理中心、内置组件标签、
  保存状态、校验错误和插件故障提示均使用稳定的文字 ID。CPU / RAM / GPU 等缩写保留英文。
- **组件管理中心**：我的桌面、添加组件、外观与布局、扩展管理、设置、关于与诊断。
  不编辑 JSON 即可添加、显示/隐藏、定位、重命名、复制和移除组件；属性按
  内容/外观/位置/交互/显示层级分组，使用中文选项和开关。
- **便签**：多实例、纯文本、原生编辑窗口、中文输入法、复制粘贴、撤销/重做、
  长文本滚动、停止输入约 500 ms 后自动保存，显示正在保存/已保存/保存失败，
  失败保留草稿并可重试；关闭不丢内容；删除进入回收站。
- **待办**：多清单、增删改、完成/取消完成、上下移动排序、隐藏已完成、可选
  本地截止日期（YYYY-MM-DD）、今天/逾期文字状态，全部持久化。
- **日历**：6×7 月视图、今天与选中日期两种状态、前后月、回到今天、
  周一/周日周起始日、日期选择、按日期查看/新增任务、所有清单未完成数量标记，
  与桌面待办共用同一任务服务。
- **时钟**：日期、星期、12/24 小时制、秒显示，文案本地化。
- **系统监控**：RAM 命名、下载/上传、电量、简洁/详细布局；无电池或采样不可用时
  显示“不适用/--”，不伪造 0。
- **现有问题修复**：配置保存先构造候选并校验再原子替换；配置重载按稳定 ID
  差异更新，语言/颜色变化不重建全部窗口；图片 `contain` 按比例绘制；默认模板
  移除开发演示组件。
- **默认桌面**：时钟、系统监控、欢迎便签、空待办清单、日历；默认普通悬浮，
  适配工作区，不覆盖小屏。
- **数据与恢复**：配置、用户内容、运行状态分离；内容单一写入者、revision 冲突
  检测、原子提交、轮转备份、损坏文件保留与备份恢复；删除内容进入回收站。

## 下一批

倒计时和番茄钟计划在 0.0.1 之后实现。本批不显示“可用”的倒计时/番茄钟入口，
它们在管理中心“添加组件”页明确标注为下一批。

## 未实现/已知限制

- 云同步、账户、网络组件商店、天气、富文本笔记、日程服务、重复任务规则：
  **NOT_IMPLEMENTED**（不在本批范围）。
- AppContainer 安全沙箱：**NOT_IMPLEMENTED**。worker 进程与 Job 对象提供故障和
  生命周期隔离，不是安全沙箱。不要运行不可信 DLL。
- Windows 11 24H2：**BLOCKED**（验证机为 Windows 10 Pro 22H2 build 19045）。
- 真实 GPU 驱动移除：**BLOCKED**；只执行了受控设备域重建。
- 100%/200% DPI：**BLOCKED**（机器提供 150%/175%，已逐项记录）。
- 关闭状态下的会话恢复、完整睡眠/热插拔验收未自动化。

详见 [docs/LIMITATIONS.md](docs/LIMITATIONS.md)。

## 构建

要求 Visual Studio 2026（Desktop C++、MSVC x64）、Windows SDK 10.0.26100、
CMake 3.25+（VS 自带即可）、PowerShell 5.1+。脚本从自身位置推导仓库，支持空格和
非 ASCII 路径，不依赖当前工作目录。

```powershell
.\scripts\build.ps1 -Configuration Debug
.\scripts\build.ps1 -Configuration Release
```

默认产物在相邻的 `Desktop-widget-local`：

```text
Desktop-widget-local/
  build/dev-debug/       build/dev-release/       build/release-candidate/
  test-runs/<run-id>/    runtime/acceptance/<run-id>/
  releases/<name>/       dist/
```

可用 `-ArtifactsRoot <绝对路径>` 覆盖。禁止源码内构建。

## 运行

```powershell
.\Desktop-widget-local\build\dev-debug\bin\Debug\desktop_widget.exe `
  --config .\config --schemas .\schemas `
  --plugins .\Desktop-widget-local\build\dev-debug\bin\Debug\plugins `
  --worker .\Desktop-widget-local\build\dev-debug\bin\Debug\plugin_worker.exe `
  --data-dir .\Desktop-widget-local\runtime\dev
```

首次运行会把发行模板复制到数据目录的 `config`，之后只写用户数据目录；不会修改
仓库 `config/`。可用参数：

- `--validate`：校验配置并以 0/2 退出。
- `--open-manager`：启动后打开管理中心。
- `--data-dir <dir>`：隔离的运行时数据目录。
- `--exit-after <ms>`：测试用自动退出。
- `--diagnostics <path>`：退出时写诊断 JSON。
- `--no-tray`、`--simulate-device-rebuild`、`--try-sandbox`、`--test-fail-content-writes`。
- `--help` / `--version`。

## 使用说明

- **打开管理中心**：左键单击托盘图标；或托盘右键菜单“打开管理中心”。
- **添加组件**：管理中心 → 添加组件 → 便签/待办/日历。倒计时和番茄钟标注为下一批。
- **编辑便签**：点击便签正文或“编辑便签…”按钮；在原生编辑窗口中输入。
  停止输入后自动保存，底部显示保存状态。拖拽便签标题区域可以移动。
- **待办**：点击 `+` 添加；点击整行切换完成；点击行右侧 `↕` 的上/下半区上移/下移；
  点击底部“隐藏已完成/显示已完成”。
- **日历**：`<`/`>` 切换月份，“今天”回到当前月；点击日期查看该日未完成任务；
  “添加任务”会把选中日期预填为截止日期；有多个清单时可选择清单。
- **改名/复制/删除实例**：我的桌面 → 选择组件 → 修改“名称”并应用；按钮提供
  显示/隐藏、定位、复制、移除。移除显示实例不会删除便签/任务内容。
- **回收站**：关于与诊断 → 回收站，可恢复删除的便签/待办/清单或清空回收站。
  便签内容属性页也提供“移入回收站”。
- **找回组件**：设置 → 找回屏幕外组件；托盘菜单也有入口。不会重置内容。
- **点击穿透**：组件属性“点击穿透”，或托盘/设置“临时解除点击穿透”120 秒；
  期间从托盘或管理中心恢复。
- **语言**：设置 → 界面语言 → 简体中文 / English。切换立即更新菜单、管理中心和
  内置标签；不修改用户内容、ID 或 JSON 协议键。已经打开的便签编辑窗口保留其
  系统按钮文字，关闭重新打开后跟随新语言。
- **开机启动**：设置 → 开机自动启动，默认关闭；开启后只写当前用户 Run 项，
  可再次关闭删除，不需要管理员权限。
- **编辑模式快捷键**：默认 `Ctrl+Alt+Shift+W`。被占用时设置页会提示冲突并允许更换。

## 数据目录与恢复

`--data-dir` 下的实际布局：

```text
settings.json          语言、周起始日、快捷键、启动偏好、首次运行标记
content/content.json   便签、清单、任务、回收站（schema_version + revision）
backups/               内容与配置的有限轮转备份（各保留最近 8–10 份）
runtime-state.json     窗口位置与 revision
config/                首次运行复制的用户配置（widget.json、theme.json）
logs/                  稳定事件码日志，不含用户正文
diagnostics/           诊断 JSON
```

- 写入使用同目录临时文件、flush、原子替换；失败不覆盖旧文件，内存草稿保留。
- 内容文件损坏时保留为 `content/corrupt-<timestamp>.json`，优先尝试 `backups/`
  最新有效备份；更高 `schema_version` 只读拒绝写回。
- 删除便签/待办/清单进入回收站；默认不自动永久清空。
- 内容正文上限 64 KiB、标题 200 字节、任务标题 512 字节；超限明确拒绝，不静默截断。

## 测试与打包

```powershell
.\scripts\test.ps1 -Configuration Debug
.\scripts\test.ps1 -Configuration Release
.\scripts\package.ps1 -Version 0.0.1
```

`test.ps1` 在唯一 `test-runs/<run-id>` 中保存原始 CTest 日志和 `*-results.json`。
自动化测试覆盖 strict JSON、schema、配置序列化/迁移、日历、内容存储/冲突/故障注入、
本地化、IPC、插件隔离、图形与输入。

打包从干净提交构建 Release、运行 CTest、按安装白名单 staging、从独立工作目录
验证 staging、解压 ZIP 再冒烟测试，然后写入 `releases/<name>` 和 SHA-256。
`-AllowDirty` 只能生成明确标记的 `-dirty` 开发候选。本批不授权远程上传、发布或推送标签。

## 目录

```text
src/app/        宿主、管理中心、便签编辑窗口、场景构建、托盘
src/i18n/       稳定文字 ID 与中英文资源
src/content/    便签/清单/任务/回收站单一写入者
src/calendar/   纯日期与月视图模型
src/config/     配置、设置、运行时位置、watcher
src/data/       PDH / 系统数据
src/gfx/        D3D11 / D2D / DirectComposition / layered 后端
src/plugin/     插件目录、supervisor、worker
src/scene/      声明式场景与校验
src/window/     原生组件窗口、命中测试、显示器
docs/           架构、测试、限制、验收
```

## 许可证

项目使用 MIT；cJSON 为 MIT，保留上游许可证。见 [LICENSE](LICENSE) 与
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
