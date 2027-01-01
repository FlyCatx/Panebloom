# PaneBloom 开发导航

从 [main.cpp](../src/app/main.cpp) 进入。宿主 [App](../src/app/app.cpp) 维护 UI 线程、服务生命周期和配置快照。查看单个功能时按下表进入对应目录。

| 修改目标 | 入口 | 在哪里验证 |
|---|---|---|
| 宿主窗口创建、桌面吸附、方案 | [desktop](../src/app/desktop) 中的 window_factory、widget_placement、schemes | input、app |
| 托盘与右键命令、任务路由 | [actions](../src/app/actions) 中的 menus、widget_actions、content_actions 和 system_actions | unit、ui、app |
| 聊天与翻译输入 | [ai](../src/app/ai) 负责窗口和请求衔接，服务和协议在 [src/ai](../src/ai) | unit、app |
| 管理窗口、桌面属性、外观设置 | [manager](../src/app/manager) 中的 management_window、desktop_properties、preferences。绘制与命令共用 management_controls.h | ui、app |
| 编辑器 | [窗口外壳](../src/app/editor) 使用 [模板文档与布局](../src/editor) | unit、app |
| 初始化和实例目录 | [profile](../src/app/profile) | unit |
| 组件场景、地图、功能窗口 | [注册与场景](../src/widget)、[卡片](../src/widget/cards)、[地图](../src/widget/atlas)、[独立窗口](../src/workspace) | unit、ui、gfx |
| 翻译和资源 | [语言表](../resources/language.ini) 与 [稳定键](../src/i18n/string_ids.inc) 成对维护。动态切换语言的控件缓存键，绘制时读取文案 | unit、app |

## 桌面收纳

1. [窗口工厂](../src/app/desktop/window_factory.cpp) 为收纳安装场景回调。窗口拥有回调，回调持有视图。视图在销毁时解除拖放注册。
2. [组件窗口](../src/window/widget_window.cpp) 负责平移整框。[收纳视图](../src/app/organizer/organizer_ui.cpp) 处理拉伸、图标拖放和文件菜单。在目标跨度改变时按文件标识保留当前几何，下一帧从可见状态接续。
3. [几何计算](../src/layout/organizer_layout.h) 只接收客户区尺寸、网格、首行和图标参数。窗口与内容共用动画进度。修改时要一起验证标题、标签、滚动末页与点击位置。
4. [文件托管](../src/content/organizer_store.h) 维护原件、文件标识和恢复记录。手动还原使用不属于合法组件 ID 的临时归属标记，先记意图再移动原件。重启时继续清理未完成的操作。正常退出则保留归属供下次启动重收。归属、顺序或全局下标变化后更新视图索引。

## 依赖方向与测试边界

- 应用层负责组装。布局、内容存储、编辑器模型、更新校验均独立于宿主窗口。基础代码避免包含应用层头文件。
- 在 [CMakeLists.txt](../CMakeLists.txt) 中维护生产和测试目标。测试专用入口编入 dw_acceptance_host，收纳使用数据目录下的 test-desktop。正式程序的 --data-dir 只隔离配置和记录，仍会查询系统桌面。
- 仓库保留测试源码、固定样例、第三方依赖和许可。构建、日志、截图与运行期配置进入 Desktop-widget-local。工作树与产物不相邻时显式传入 -ArtifactsRoot。
- [构建说明](BUILD.md) 记录环境与命令。[历史验收和发行说明](history) 对应当时的实现，当前版本以 [更新日志](../CHANGELOG.md) 和源码为准。
