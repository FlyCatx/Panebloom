# 界面系统与视觉参数

## 1. 结构与职责

| 模块 | 职责 |
|---|---|
| `src/ui/types.*` | 颜色、矩形、DIP 坐标、对比度计算 |
| `src/ui/tokens.*` | 启动时加载 `resources/design_tokens.json`，转为类型化结构；缺失或非法时使用编译期默认值，并强制校验两个贝塞尔系数 |
| `src/ui/theme.*` | 系统深浅色/高对比度检测，强调色合成 |
| `src/ui/geometry.*` | 用户给定的三次贝塞尔圆角路径；按尺寸和半径缓存 |
| `src/ui/canvas.*` | D2D/DWrite 绘制、文本布局缓存、画刷缓存、圆角剪裁与几何变换 |
| `src/ui/controls.*` | 按钮、图标按钮、导航、标签、开关、复选、单选、输入框、下拉、卡片、滚动条和工具提示 |
| `src/ui/chrome.*` | 标题栏布局、红黄绿按钮绘制/命中、窗口边框和系统菜单 |
| `src/ui/window.*` | 自绘顶层窗口、D3D/DComp 或 D2D 后端、DPI/Resize、焦点、鼠标捕获、MSAA 接入 |
| `src/ui/accessibility.*` | `WM_GETOBJECT` 的 MSAA 虚拟树：名称、角色、状态、位置、默认动作 |
| `src/app/management_window.*` | 管理中心页面、属性表单、原生文本输入同步、业务命令分发 |
| `src/app/editor_shell.*` | 原生模板设计器；三栏布局、节点编辑、历史、保存、预览与部署 |
| `src/app/editor_document.*` | 模板文档、校验、模板仓库与场景编译 |
| `src/app/inline_note_editor.*` | 便签原位编辑宿主；按组件矩形和圆角裁切 |
| `tools/ui_gallery.cpp` | 离屏控件状态样张生成器 |

管理中心、编辑器外壳和控件样张共用同一套 token、Canvas 和控件函数；桌面组件场景
通过 `dw_geometry` 共用贝塞尔路径。页面不直接读写 JSON，不直接加载插件 DLL。

## 2. 首版参数

参数源文件为 [`resources/design_tokens.json`](../resources/design_tokens.json)，基准单位
DIP。关键值：

| 项目 | 值 |
|---|---|
| 管理中心默认/最小 | 1080×760 / 800×560 DIP |
| 编辑器外壳默认/最小 | 1200×800 / 900×600 DIP |
| 标题栏 | 44 DIP |
| 侧栏/紧凑侧栏 | 200 / 168 DIP |
| 内容外边距 / 卡片间距 / 卡片内边距 | 24 / 16 / 16 DIP |
| 控件高 | 32 DIP；设置行最小 56 DIP |
| 字号/字重 | 正文 14/400；辅助 12/400；分组 16/600；页面标题 22/600 |
| 圆角 | 窗体 16；卡片 12；按钮/输入 8；菜单 10 DIP |
| 贝塞尔曲线 | `handle=radius×0.675`，`epsilon=handle×0.000155` |
| 红黄绿 | 直径 12，中心距 20，命中区 20×24 DIP |

字体优先中文 `Microsoft YaHei UI`、西文 `Segoe UI`。Canvas 按文本是否包含非 ASCII
选择族名，DirectWrite 自身提供系统回退。颜色全部使用 `#RRGGBB` 或 `#RRGGBBAA`；
高对比度使用系统语义色，不套用低对比半透明色。

## 3. 颜色与状态

深色：窗体 `#1E1E1E`、侧栏 `#232323`、卡片 `#282828`、控件 `#353535`、悬停
`#414141`、文字 `#F2F2F2`、强调 `#0A84FF`。浅色：窗体 `#F3F3F5`、卡片 `#FFFFFF`、
控件 `#E9E9ED`、悬停 `#DDDEE4`、文字 `#202124`、强调 `#0066CC`。边框颜色在
深色卡片上达到 3:1，正文在窗体上达到 4.5:1。

状态矩阵：

| 控件 | 状态 | 视觉 | 交互 |
|---|---|---|---|
| button | normal/hover/pressed/focused/disabled | 控件/悬停/按下背景，独立 focus 环，弱化禁用 | 捕获内释放才激活；Enter/Space |
| toggle | off/on/focused/disabled | 中性/accent 轨道，滑块位置保留 | Space 切换 |
| checkbox | checked/unchecked/focused | accent 勾选，边框可辨 | Space 反选 |
| radio | selected/unselected/focused | 同心圆；选中 accent | 方向键或 Space |
| input | normal/focused/error/read_only/disabled | 边框、焦点环、错误色；只读保留选择 | 原生 EDIT 内核处理 IME/撤销/剪贴板 |
| navigation | selected/hover/focused | accent 选中底色和左侧指示条 | 显示对应页面 |
| tab | selected/hover/focused | 卡片底色 + accent 文本 | 显示属性分组 |
| traffic | normal/group_hover/pressed/inactive | 红黄绿圆点；组悬停显示符号；失焦灰化 | 独立命中，分别执行窗口动作 |
| all | capture_lost/inactive_window | 清除按下态；失焦不等于 disabled | 不误触动作；按钮区不拖动 |

`Group Hover` 只在指针位于三个圆点的组合区域时显示关闭、最小化、最大化符号；
每个圆点仍是独立命中区。

## 4. 窗口外壳与背景

- 窗口使用 `WM_NCCALCSIZE` 扩展到整个客户区，标题栏 44 DIP。`WM_NCHITTEST` 返回
  八方向边框或 `HTCAPTION`；按钮区返回 `HTCLIENT`，避免误触拖动。
- 红：发送 `WM_CLOSE`，管理窗口隐藏而托盘程序继续；黄：`SW_MINIMIZE`；绿：
  `SW_MAXIMIZE`/`SW_RESTORE`。系统菜单、Alt+F4、双击标题栏、边缘缩放保留。
- 标题栏使用圆点布局和组悬停表现；三个符号以各自命中矩形的中心绘制。窗口失焦时
  圆点变灰但仍可点击；内部 EDIT、下拉、对话框和菜单拥有前台时保持激活外观。
- 视觉窗口角使用 16 DIP 贝塞尔圆角剪裁。管理中心与编辑器外壳使用实色背景。
- 桌面组件背景使用系统壁纸的高斯模糊：公开 `IDesktopWallpaper` 查询显示方式，
  WIC 解码，Direct2D GaussianBlur 生成监视器纹理并缓存为 PNG，再叠加半透明深蓝黑
  底色和控件。纯色桌面正常降级，不请求云母/亚克力、不使用私有 DWM 入口、不采集
  其他应用的实时桌面，也不以透明色冒充模糊。
- 0.3.1 起组件材质由 C# NativeAOT `GlassMaterial.dll` 在系统壁纸像素上绘制；
  0.6.0 改为“裁剪 → 高斯 → 光学着色（厚度/IOR、色散、Fresnel、炫光）”，
  详见 `docs/GLASS_MATERIAL.md`。原生 Direct2D 位移路径保留为回退。
- 0.6.1 在外观与布局页加入全局液态玻璃卡：左侧一个最大预览，右侧全局
  glass/plain、模糊强度与背景透明度；全局模式不覆盖液态玻璃预览组件的独立
  开关。圆角不再用 HRGN 做视觉裁切，窗口保留完整矩形并由 `WM_NCHITTEST`
  处理圆角外穿透。
- 0.3.2 起可选的动态壁纸取样只抓取桌面外壳内的壁纸渲染窗口（Windows.Graphics.
  Capture），不抓整屏、不包含桌面图标或其他应用；宿主不存在或抓取失败时回退
  静态壁纸，管理中心和编辑器外壳仍保持实色背景。

## 5. 文本输入

DirectComposition 内容会覆盖子 HWND，因此管理中心使用**所有者窗口承载的无边框顶层
EDIT** 作为文本内核。文本值、选择、撤销、剪贴板、IME 和候选窗口仍由系统 EDIT 处理。
同一时刻只有当前活动字段存在输入宿主；切换字段、滚动或切页时销毁旧宿主，文字已由
EN_CHANGE 写入组件草稿。宿主在 DPI 变化和窗口移动时重新定位，管理窗口隐藏/最小化时
不显示；绘制层在输入框位置绘制圆角背景、边框、焦点环和标签。

`WM_CTLCOLOREDIT` 返回主题控件底色，`WM_SETFONT` 使用当前 DPI/语言字体。Tab、
Escape、单行 Enter 通过子类桥接回管理中心；多行编辑保留 Enter 换行。页面刷新只
更新非焦点且未修改的字段，避免覆盖正在输入的内容。

## 6. 焦点、滚动和可访问性

- 焦点顺序按阅读顺序：侧栏导航、页面操作、属性标签、属性字段、应用按钮。Tab/
  Shift+Tab 在自绘控件和原生编辑之间移动；Esc 关闭弹层/交出焦点；方向键在弹层和
  滑块上调节。
- 鼠标悬停与键盘焦点分离；`WM_CAPTURECHANGED` 清除 pressed 状态。
- 页面内容超出可用区域时按 DIP 滚动；滚轮在组件列表、属性页或页面内容上分别滚动，
  滚动条显示位置和可见比例。
- `WM_GETOBJECT` 返回 MSAA 虚拟树。每个节点有稳定名称、角色、状态、屏幕矩形和
  默认动作；窗口按钮也在树中。原生编辑保留系统可访问性。
- 高对比度下使用系统窗口/窗口文字/高亮/边框颜色；焦点环使用系统高亮，避免仅靠
  颜色表达状态。

## 7. 页面行为

| 页面 | 重新接入的现有功能 |
|---|---|
| 我的桌面 | 选择组件，显示/隐藏，定位，重命名，复制，移除；内容/外观/位置/交互/层级属性；便签编辑/回收；应用失败状态保留 |
| 添加组件 | 便签、待办、日历、时钟、系统监控创建；下一批说明 |
| 外观与布局 | 主题、强调色、选中组件透明度/缩放/对齐、编辑模式、显示/隐藏全部 |
| 扩展管理 | 插件版本/状态/能力，重置故障，打开目录；不加载 DLL |
| 设置 | 语言、周起始日、启动打开、开机启动、快捷键、找回组件、数据目录 |
| 关于与诊断 | 版本、提交、构建、系统、后端、主题、背景状态、数据/配置目录、诊断导出、回收站 |
| 组件编辑器 | 标题栏、工具条、图层树/工具箱/画布/属性；新建、打开、保存、撤销/重做、预览、部署；无脚本 IDE 或在线商店入口 |

## 8. 样张和验收

离屏样张由 `--capture-ui <dir>` 生成，使用实际 D2D 绘制函数，不依赖源码树：

- `manager-<dark|light>-<zh|en>-p0..p5.png`：六个管理页。
- `editor-shell-<dark|light>-<zh|en>.png`：模板编辑器。
- `responsive-<dark|light>-p{0,2,4}-dpi{96,120,144,168,192}.png`：800×560 DIP 的
  紧凑布局和滚动检查。
- `controls-dark.png`、`controls-light.png`：由 `dw_ui_gallery` 生成的控件状态样张。

截图只能证明绘制结果，不替代实际输入、DPI 切换、读屏和性能验收。
