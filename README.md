# 桌面组件 0.0.4

原生 Windows 桌面组件宿主，技术栈固定为 Win32、DXGI、D3D11、Direct2D、
DirectWrite、WIC 与 DirectComposition。绘制路径使用 C++，公开插件边界保持 C ABI；
社区插件 DLL 只在 `plugin_worker.exe` 中加载。

0.0.4 在既有组件之上完成原位便签编辑、模板编辑器首期闭环、圆角壁纸遮罩、
菜单同层悬停与退出命令，并完全移除整组件点击穿透。便签编辑发生在组件内部，
模板设计、部署实例和用户内容相互分离；组件背景使用系统壁纸的高斯模糊和
半透明深蓝黑底色，管理中心与编辑器保持实色背景。

## 功能

- **管理中心**：我的桌面、添加组件、外观与布局、扩展管理、设置、关于与诊断。
  自绘标题栏、红黄绿窗口按钮、侧栏、卡片、输入、下拉、开关、复选、单选、标签、
  滚动条和焦点环。最小窗口 800×560 DIP，内容区独立滚动并预留滚动条槽。
- **草稿提交**：组件属性按对象保存草稿；切换页面或组件不丢草稿。右下角固定
  “取消 / 应用 / 保存”；取消撤销未提交内容，应用持久化并保留窗口，保存成功
  后关闭管理窗口到托盘。关闭有未提交修改时提示保存、放弃或返回编辑。
- **壁纸模糊**：通过公开 `IDesktopWallpaper` 查询壁纸、显示方式和背景色，WIC
  解码，Direct2D GaussianBlur 生成每台监视器的背景纹理，并以 PNG 缓存。组件先
  绘制背景，再叠加半透明深蓝黑底色和控件。管理中心保持实色，不使用系统云母、
  亚克力、私有 DWM 或实时桌面捕获。
- **菜单**：自绘圆角菜单，DirectWrite 测量中英文、快捷键、勾选和子菜单列，按
  显示器工作区定位，支持键盘上下/左右/Enter/Esc、滚轮和点击外部关闭。托盘菜单
  与组件右键菜单共用同一实现；组件菜单按 capability 显示“编辑内容”和“组件设置”，
  并包含锁定位置、层级、移动显示器、复制、显隐、移除和末尾独立分组的“退出程序”。
- **原位便签**：点击便签正文或“编辑”后在原组件位置进入编辑态，保留标题、正文、
  滚动上下文和 IME；Ctrl+S 保存、Esc 取消，保存失败保留草稿，取消恢复最近持久化
  版本。输入宿主是按组件矩形和圆角裁切的 owner 窗口，随组件移动而更新，不漂到
  屏幕其他位置。
- **模板编辑器**：左侧图层树与工具箱、中间可缩放画布、右侧属性面板；支持文字、
  矩形/圆角形状、图片和日期时间/监控数据文本，选择、移动、缩放、键盘微移、
  撤销/重做、保存并重新打开、预览和部署为桌面组件。模板 JSON 有版本、节点数量、
  重复 ID、坐标和资源路径校验；预览与部署共用场景编译器。
- **倒计时**：绝对目标时刻、标题、本地时区展示、一次性到期提醒、重新计时和
  重启恢复；过期不显示负数，错过的旧提醒不重复弹出。
- **番茄钟**：专注/短休息/长休息、可设时长和长休间隔、开始/暂停/跳过/重置、
  轮次与自动开始；状态、UTC 截止时刻、暂停剩余时间和通知标记持久化。睡眠恢复
  只结束当前阶段一次，不自动补算多轮。
- **快捷启动**：应用、文件、文件夹和网页；名称、目标、参数、类型和图标可编辑，
  支持上移/下移/删除。使用 `ShellExecuteEx`，路径与参数分离，不拼接 shell 命令；
  网页只允许 http/https，缺失目标有明确错误。
- **便签**：多实例、中文多行、自动保存、回收站恢复；缺失引用区分回收站、永久
  缺失和读取失败，提供恢复、新建或重新关联；复制便签创建独立内容。
- **待办**：多清单、完成/取消完成、排序、截止日期、隐藏已完成；空库时先创建
  清单再继续添加任务，失效清单可重新选择或新建，关联组件同步刷新。
- **日历**：6×7 月视图、月切换、今天、周起始日、按日期查看未完成待办。
- **时钟与系统监控**：时钟处理时间变化和休眠恢复；CPU、RAM、网络真实采样，
  无电池显示“不适用”，采样失败显示“--”。
- **设置**：语言、周起始日、启动打开管理中心、开机启动、快捷键、桌面编辑模式、
  找回屏幕外组件、数据与恢复、扩展和诊断。
- **可访问性**：自绘控件提供 Tab/Shift+Tab、Enter/Space、Escape、方向键和 MSAA
  名称/角色/状态/动作；原生文本输入保留 IME、选择、剪贴板、撤销和读屏。

## 数据与恢复

`--data-dir` 下的布局：

```text
settings.json          语言、周起始日、快捷键、启动偏好、界面主题/强调色、首次运行标记
content/content.json   便签、清单、任务、回收站（schema_version + revision）
backups/               内容与配置的有限轮转备份
runtime-state.json     窗口位置与 revision
config/                用户配置（widget.json、theme.json）和 cache/wallpaper/
logs/                  稳定事件码日志，不含用户正文
diagnostics/           诊断 JSON
```

- 写入使用同目录临时文件、flush、原子替换；失败保留内存草稿，不显示成功。
- 内容文件损坏时保留 `content/corrupt-<timestamp>.json`，优先尝试最新有效备份；
  更高 `schema_version` 只读拒绝写回。
- 删除便签、清单或任务进入回收站；删除组件只移除桌面实例，不删除内容。
- 旧 `ui_material` 字段可读取但不影响渲染；壁纸模糊是组件背景行为，不是用户设置。

## 构建

要求 Visual Studio 2026（Desktop C++、MSVC x64）、Windows SDK 10.0.26100、
CMake 3.25+（VS 自带即可）、PowerShell 5.1+。脚本从自身位置推导仓库，支持空格和
非 ASCII 路径。

```powershell
.\scripts\build.ps1 -Configuration Debug
.\scripts\build.ps1 -Configuration Release
.\scripts\test.ps1 -Configuration Debug
.\scripts\test.ps1 -Configuration Release -SkipBuild
.\scripts\package.ps1 -Version 0.0.4
```

构建产物在相邻的 `Desktop-widget-local`：

```text
Desktop-widget-local/
  build/dev-debug/       build/dev-release/       build/release-candidate/
  test-runs/<run-id>/    runtime/acceptance/<run-id>/
  screenshots/<run-id>/  releases/<version-run-id>/       dist/
```

禁止源码内构建，旧 CMake 缓存不复制；可用 `-ArtifactsRoot` 覆盖产物根。

## 运行

```powershell
<artifacts>\build\dev-debug\bin\Debug\desktop_widget.exe `
  --config .\config --schemas .\schemas `
  --plugins <artifacts>\build\dev-debug\bin\Debug\plugins `
  --worker <artifacts>\build\dev-debug\bin\Debug\plugin_worker.exe `
  --data-dir <artifacts>\runtime\manual
```

首次运行会把发行模板复制到数据目录的 `config`，之后只写用户数据目录。常用参数：

- `--open-manager`：启动后打开管理中心。
- `--data-dir <dir>`：隔离运行数据目录；测试和截图必须显式指定。
- `--validate`：校验配置并以 0/2 退出。
- `--capture-ui <dir>`：离屏渲染深浅主题、中英文管理页、模板编辑器和
  800×560 DIP 的 96/120/144/168/192 DPI 布局样张，然后退出。
- `--exit-after <ms>`、`--diagnostics <path>`、`--no-tray`、`--simulate-device-rebuild`、
  `--try-sandbox`、`--test-fail-content-writes`。

## 使用说明

- **打开管理中心**：左键单击托盘图标，或托盘右键“打开管理中心”。
- **添加组件**：管理中心 → 添加组件 → 便签/待办/日历/时钟/系统监控/倒计时/
  番茄钟/快捷启动。
- **属性草稿**：修改后使用右下角“应用”持久化；选择“取消”放弃当前组件草稿；
  “保存”提交所有草稿并关闭管理中心到托盘。
- **壁纸模糊**：组件背景自动使用当前系统壁纸；纯色桌面正常显示深蓝黑底色。
  管理中心始终使用实色背景。
- **组件右键菜单**：编辑内容（便签/待办）、组件设置、锁定位置、层级、移动显示器、
  复制、隐藏/显示、移除和退出程序。
- **原位便签**：点击便签正文或“编辑”，在原组件内修改标题和正文；Ctrl+S 保存，
  Esc 取消。离开编辑区不会静默丢弃草稿。
- **模板编辑器**：管理中心“打开组件编辑器”或侧栏入口进入；保存后点“部署”创建
  桌面实例，预览在独立临时窗口中打开。
- **红黄绿按钮**：红关闭当前窗口（托盘程序继续运行）；黄最小化；绿最大化/还原。
  退出程序使用托盘菜单或组件菜单末尾命令。

## 目录

```text
src/ui/         类型化 token、贝塞尔几何缓存、D2D 控件、窗口外壳、菜单、可访问性
src/app/        宿主、管理中心、模板编辑器、原位便签、场景构建、托盘
src/i18n/       稳定文字 ID 与中英文资源
src/content/    便签/清单/任务/回收站单一写入者
src/calendar/   纯日期与月视图模型
src/config/     配置、设置、运行时位置、watcher
src/data/       PDH / 系统数据
src/gfx/        D3D11 / D2D / DirectComposition / layered 后端 / 壁纸模糊
src/plugin/     插件目录、supervisor、worker
src/scene/      声明式场景与校验
src/window/     原生组件窗口、命中测试、显示器
tools/          控件状态样张工具
docs/           架构、构建、测试、插件、数据格式
```

## 许可证

项目使用 MIT；cJSON 为 MIT，保留上游许可证。见 [LICENSE](LICENSE) 与
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
