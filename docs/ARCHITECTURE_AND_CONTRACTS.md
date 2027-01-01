# 架构与接口契约

## 1. 语言边界

主程序允许 C/C++ 混合：窗口消息、配置、系统数据可选 C；图形、COM 生命周期、资源缓存可选 C++。渲染使用 C++ 不构成违约。Python 不参与实时路径。

公开插件边界保持 C ABI。图形宿主内部即使全用 C++，也不能把 STL、异常或 COM 图形设备直接放入基础插件 ABI。

不需要为了纯 C 手写 D2D/DirectComposition vtable。`gfx_bridge.cpp` 使用 Windows SDK C++ 接口和 WRL ComPtr；其 C 接口只是演示如何把模块封装给 C 调用者，不要求所有内部模块都采用 C 接口。

## 2. 资源与线程

```text
应用
 ├─ WindowManager / 输入 / DPI
 ├─ RenderDevice（共享 D3D11、D2D）
 │   ├─ Surface A（swap chain、target bitmap、DComp visual）
 │   └─ Surface B
 ├─ ResourceManager（CPU 描述 + GPU 代际）
 ├─ PluginSupervisor ── 有界 IPC ── Worker ── C ABI DLL
 ├─ DataService ── 不可变快照
 └─ ScriptService ── 场景更新
```

所有 immediate context/Present 在同一指定渲染线程执行。消息线程与渲染线程首版可合并；拆分后使用有界队列，并避免消息线程和渲染线程互相同步等待。

资源描述在 CPU 侧独立保存。GPU 重建只使 GPU 实体失效，不销毁用户配置。资源句柄采用 ID + generation，拒绝旧代际句柄。

正常渲染不能解析文件、进行 PDH 采样、阻塞 IPC、等待脚本或 GPU 回读。

## 3. 插件 ABI 1.0

现行 ABI 1.0 已冻结。结构、字段顺序和调用约定以 [C ABI 头文件](../include/desktop_widget/plugin/widget_plugin.h) 为准，加载、进程隔离与兼容规则见 [插件 SDK](PLUGIN_SDK.md)。

- 首版只支持 x64，默认结构对齐；不得随意 `#pragma pack(1)`。
- `struct_size` 是字节数；输入必须先验证最小前缀大小，尾部按协商版本读取。
- major 不兼容拒绝。minor 只追加字段，已有字段语义不变。
- `widget_get_plugin` 不得写超过 capacity；失败时不得返回半初始化可调用表。
- 宿主提供的 callback 表在实例生存期间有效；例子选择复制函数表。
- `WFrame`、输入事件、绘制参数只在回调期间借用，不能跨回调持有。
- `plugin_id` 示例为 DLL 静态字符串，到卸载前有效；正式宿主复制并验证其与元数据一致。
- 实例由插件创建并通过插件 destroy 释放。宿主内存必须经匹配的宿主回调释放。
- create 失败清理内部资源并置空 out；destroy 后不允许任何后台回调访问宿主上下文。
- `render` 在 worker 生成场景命令，不等于在主程序的 GPU 每帧路径中执行第三方 DLL。
- fill_rect 的坐标是 DIP；颜色是非预乘 RGBA。宿主负责转换和绘制。
- ABI 只在同一 worker 地址空间有效，指针绝不可经 IPC 传递。

`WPluginAPI` 在基础表尾部追加 `update_data`、`on_event` 和 `configure`。调用方应检查表长度和回调指针，兼容只实现基础表的插件。

## 4. IPC 起始规范

推荐命名管道，异步/可取消，限制访问账户和句柄继承。初始 wire header 为 24 字节：

| 偏移 | 字段 | 编码 |
|---|---|---|
| 0 | magic | uint32 little-endian，固定 0x57444754 |
| 4 | major | uint16 little-endian |
| 6 | minor | uint16 little-endian |
| 8 | message_type | uint32 little-endian |
| 12 | payload_bytes | uint32 little-endian，初始上限 1 MiB |
| 16 | sequence | uint64 little-endian |

不要 `WriteFile(sizeof(CStruct))` 直接发送任意 C 结构；显式序列化每个字段。seq 的 JSON 表示若参与脚本交互使用十进制字符串，避免超过 double 精度。

消息建议：HELLO、CREATE、RESIZE、EVENT、SCENE、ERROR、HEARTBEAT、DESTROY、SHUTDOWN。HELLO 协商版本与能力；每次连接有新 session/generation，旧进程输出不能污染新实例。

初版 payload 可以使用有界 UTF-8 JSON，解析发生在 IPC 工作线程，转换成宿主场景结构后再发布。配置“每次加载解析”不禁止 IPC 消息按消息解析，但禁止在逐帧绘制时解析 JSON。

场景限制建议起点：单消息 1 MiB、每实例 4096 条绘制指令、字符串长度 64 KiB、队列只保留有限未消费更新。均为产品可调策略，应有压力测试。

接收端必须验证：头字段、长度溢出、短读/粘包、未知类型、会话、序号、实例状态、命令数量、坐标有限性、颜色范围、资源句柄与代际、字符串编码、包路径权限。

不能把 worker 内检查视为可信。发生恶意/损坏消息时丢弃、记录并按策略终止 worker。不要在主线程阻塞等待 worker。

## 5. 故障隔离与安全

Job Object 用于生命周期、进程数量/内存等资源策略；不能独自限制全部文件/网络权限。安全沙箱需明确受限 token、AppContainer 或同等机制及宿主代理能力。

启动 worker 时只继承必要 IPC 句柄，不继承任意文件句柄。应用退出关闭 Job，避免残留 worker。超时状态机需要处理“创建/DllMain 阶段卡死”，不仅是 render 超时。

有限重启、指数退避、失败计数和可见停用状态必须实现。命令输出失效时可保留最后有效场景，但应有 stale/error 标记。

## 6. 配置建议

`config/widget.json`：组件实例、插件/组件类型、显示器锚点、DIP 偏移/尺寸、图层、输入模式、主题、刷新策略、插件 settings。

`config/plugin.json`：包 ID、版本、kind、架构入口、ABI 要求、组件类型、settings schema、请求能力。**不允许包自行指定可信/已获权限/在主进程执行。**

`config/theme.json`：颜色、字体、间距、形状。`#RRGGBBAA` 使用非预乘输入。

位置 offset 以锚点为参考：top-right 表示组件右上角对齐工作区右上角，再应用 offset。屏幕消失时回退主屏并保证窗口可见。

overlay 才接受 topmost；desktop 模式遇到冲突值明确拒绝或规范化并日志说明。桌面图层以实际可用后端为准。

文件修改采用临时文件 + 原子替换。候选版本校验完成后在安全边界一次切换，失败不改变运行配置。宿主拖动位置写 runtime-state.json 或通过 revision 仲裁，避免与编辑器争写。

## 7. 早期示例的历史范围

- 图形示例没有资源恢复调度、设备共享、显示器拓扑、文字/图片或绘制命令解释器。
- 插件示例没有真实 IPC、资源额度或权限沙箱。
- 配置示例仅示范尺寸字段，不实现正式 schema，也不是完整不可信输入防护器。
- 早期示例只说明当时的实现范围。新插件应按第 3 节的 ABI 1.0 契约接入。

## 8. 官方参考

- [CreateSwapChainForComposition](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/nf-dxgi1_2-idxgifactory2-createswapchainforcomposition)
- [D2D device/context](https://learn.microsoft.com/en-us/windows/win32/direct2d/devices-and-device-contexts)
- [D2D 与 D3D 互操作](https://learn.microsoft.com/en-us/windows/win32/direct2d/direct2d-and-direct3d-interoperation-overview)
- [WM_NCHITTEST](https://learn.microsoft.com/en-us/windows/win32/inputdev/wm-nchittest)
- [Extended Window Styles](https://learn.microsoft.com/en-us/windows/win32/winmsg/extended-window-styles)
- [Layered Windows](https://learn.microsoft.com/en-us/windows/win32/winmsg/window-features#layered-windows)
- [SetParent](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setparent)
- [QuickJS](https://bellard.org/quickjs/quickjs.html)
- [cJSON v1.7.19](https://github.com/DaveGamble/cJSON/tree/v1.7.19)

依据核对日期：2026-10-21。Windows Shell 的未公开行为必须补目标 build 实测，不能由这些 API 文档推导为兼容保证。

## Efficiency-desktop services

- `src/i18n/localization.*`: stable text IDs, compiled zh-CN/en-US resources,
  placeholder formatting, localized month/weekday/date helpers. Protocol keys,
  widget IDs and user content never pass through this table.
- `src/content/content_store.*`: single-writer notes/lists/tasks/trash store with
  schema_version, revision, expected_revision conflict checks, atomic whole-file
  commit, backup rotation, corrupt-file preservation and unsupported-version
  read-only behavior. The calendar and all todo/note widgets query this one state.
- `src/calendar/calendar_model.*`: pure Gregorian date math and month-grid model
  with injectable "today", week start, adjacent-month cells and task counts. It
  has no HWND, file or task-store dependency.
- `src/config/settings.*`: `settings.json` (locale, week start, startup, hotkey,
  first-run flags), atomic save, future-version read-only, shortcut parser.
- `src/ui/`: typed tokens from `resources/design_tokens.json`, system
  theme resolution, the user bezier geometry cache, D2D/DWrite canvas,
  control state machine, custom window chrome, MSAA provider and the composition
  window host. It owns device-target resources and text/brush/layout caches.
- `src/app/manager/management_window.*`: custom-drawn management center. It is a
  view over `ManagementHost`; it never writes files or loads plugins. Native
  top-level EDIT controls carry text/IME and are synchronized with the custom
  input frames. Property changes only leave through `ManagementHost`.
- `src/app/editor/editor_shell.*`: component/layout editor shell. It has no
  project file, save, publish, code editing or drag/drop layout action; disabled
  tools are labelled as unavailable. It is distinct from `note_editor.*`, which
  remains the note content editor.
- `src/app/editor/note_editor.*`: native multiline EDIT editor with debounced autosave,
  IME composition guard, save-state text, retry and close protection.
- `src/workspace/shared/input_dialog.*`: small modal form for rename/new list/new todo.
- Widget scenes for note/todo/calendar are built by `scene_builder` from the
  immutable in-memory content snapshot. Rendering still never parses files or
  samples system data.