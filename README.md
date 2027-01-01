<p align="center"><img src="resources/PaneBloom.svg" width="96" alt="PaneBloom Logo"></p>

# PaneBloom 桌面组件

PaneBloom（原 Desktop Widget）是 Windows 桌面组件与工作区工具。可以把常用信息和操作摆在桌面上，按屏幕、尺寸和显示风格管理组件。

**当前源码版本**：1.0.0 build035 · [更新日志](CHANGELOG.md) · [已发布版本](https://github.com/FlyCatx/Panebloom/releases)

## 功能

- **桌面组件**：时钟、天气、系统监控、相册、媒体、地图和股票等组件，支持多屏网格、尺寸预览和外观设置。
- **独立工作区**：从托盘打开日历、待办、备忘录和时钟。支持待办改期、备忘录附件、世界时钟、闹钟和专注计时。
- **桌面收纳**：整理桌面文件，可调整收纳框行列。收纳会移动原件，操作前请阅读[升级与恢复](docs/UPGRADE.md)。
- **个性化**：组件、菜单和弹窗可按适用范围选择液态玻璃、高斯模糊或实色。支持简体中文和英文。
- **在线服务**：地图、天气、行情等功能使用外部数据源，AI 聊天需要模型服务配置。屏幕使用时间需手动开启，记录保存在本机。

## build035 更新

改善弹窗圆角和拖动时的玻璃表现，右键菜单打开期间会随壁纸更新。安装程序会查找已有安装目录。组件编辑器入口暂时显示开发中。

## 界面预览

以下截图来自 build033，展示组件库和外观设置。当前版本的界面改进见更新日志。

![PaneBloom 组件库](docs/previews/widget-library.png)

<details>
<summary>查看深色外观与玻璃设置</summary>

![PaneBloom 深色外观设置](docs/previews/appearance.png)

</details>

## 开始使用

1. 在 [Releases](https://github.com/FlyCatx/Panebloom/releases) 查看可下载版本。不同版本的主程序文件名以对应发行说明为准。
2. 本源码版本运行入口为 `panebloom.exe`。启动后通过托盘打开管理中心，在组件库选择尺寸并添加到桌面。
3. 从旧版升级前备份数据目录。迁移、回退及桌面收纳恢复步骤见[升级与恢复](docs/UPGRADE.md)。

## 开发

- [构建指南](docs/BUILD.md) · [测试说明](docs/TESTING.md) · [源码导航](docs/SOURCE_MAP.md)
- [架构与接口](docs/ARCHITECTURE_AND_CONTRACTS.md) · [插件 SDK](docs/PLUGIN_SDK.md)
- [项目许可证](LICENSE) · [第三方声明](THIRD_PARTY_NOTICES.md)

## 特别致谢

**№じ 尐乄鈊~→☆**、**zzzyy678**、**木華子的猫猫**