# PaneBloom 1.0.0-build035

从安装版更新时，应用内更新沿用当前目录。手动运行安装程序前请先退出旧版。安装程序会查找当前用户的已有安装，多份安装默认选择最近更新安装标记的目录。可点击“浏览”改选其他目录。命令行指定的 `/DIR` 优先。便携版仍使用原有更新方式。

卸载时如有未保存的更改，请按提示选择保存或放弃。取消退出将中止卸载。移除登录服务可能需要管理员确认。卸载保留个人数据。

# PaneBloom 1.0.0-build034

从 build033 升级时先退出旧程序，沿用原安装目录或便携版数据目录。组件库的预览尺寸只影响新添加的组件。现有桌面组件的位置、尺寸和收纳记录格式保持不变。

# PaneBloom 1.0.0-build033

从 build032 升级时请先退出旧程序。安装版使用原目录，便携版保留同一份数据目录。不同目录的实例不会自动共享布局或托管文件。升级前保留数据备份，不要让两个实例同时管理同一批文件。

本版沿用网格配置与收纳记录格式。手动还原时会先记录还原意图，文件移动成功后清理记录。若提示还原尚未完成，请解除文件占用并检查数据目录写入权限，然后用相同的数据目录重启并检查桌面。遇到同名文件会追加数字后缀。不要单独删除或覆盖 organizer 目录中的记录。

[查看版本更新日志](../CHANGELOG.md) · [查看构建与数据目录](BUILD.md)

# PaneBloom 1.0.0-build027

组件液态玻璃恢复 Build020 材质，保留当前分屏动态壁纸刷新。原有组件参数保持不变。
程序界面采用高斯模糊。弹窗液态玻璃暂不可用，旧的自动和液态选项按高斯模糊处理，实色设置保留。
弹窗首次显示前采样所在显示器，在内存中保留缩小的高斯背景。拖动时按新位置刷新，并叠加动态壁纸新帧，不连续捕获其他应用。实色模式关闭弹窗采样。

# PaneBloom 1.0.0-build026

使用独立目录安装，或退出原实例后在原目录升级。旧的“着色”组件样式已移除，原值按默认样式处理。已保存的模糊强度保持不变，重置后为 18 DIP。
应用弹窗的玻璃和模糊背景会在弹出前临时采样当前显示器，不写入文件。需要关闭采样时可将弹窗材质改为实色。

# PaneBloom 1.0.0-build025

安装版支持中文和英文。同一目录升级前请退出旧版。便携版解压到独立可写目录，配置在程序旁的 data 下。
由旧版迁移时，请先确认收纳文件已还原到桌面，再选择“导入旧数据…”。旧收纳记录保存在 previous-organizer.tsv，文件需重新收纳。
服务方式需要管理员确认。请先在旧实例中关闭自启动，再在本版中开启，避免同时登录启动两版。
更新与发行说明见 https://github.com/FlyCatx/Panebloom/releases 。

# PaneBloom 1.0.0-build021 Lite

请解压到可写的新目录，保留 offline 文件夹。内置 80,000 条英汉词典，无需 Python。翻译组件的设置中可管理中英、英法、英德双向 Bergamot 包。首次安装会下载共享 Node.js 运行时，卸载单个语言包会保留共享运行时。下载时需要网络，离线翻译仅在本地处理。每个版本的模型保存在本版 offline 目录。

在组件库的系统分类添加「桌面收纳」。右键组件尺寸，调节行、列后应用。拖动四边或角可按网格缩放，锁定后不能调整。单行隐藏标题，右键仍可重命名。拖动标题或格间空白移动，拖图标排序、移至另一收纳或拖回桌面。双击打开文件，右键图标可还原，滚轮翻行。

收纳会移动当前用户桌面上同一卷的本地文件、目录或快捷方式，原路径在收纳中不可用。请勿收纳依赖固定路径的程序目录。公共桌面、虚拟图标及重解析点不参与托管。隐藏组件保留托管。移除或正常退出会还原，重名时添加数字后缀。重新启动按文件编号重收。异常中断后请使用同一数据目录启动。若文件被占用，请解除占用后再退出。数据目录中的 organizer 子目录保存原件及 items.tsv 恢复记录，不要手动删除。

# PaneBloom 1.0.0-build016

系统监控右上角可展开，右键 CPU 图切换总体与逻辑处理器，GPU 页提供 60 秒引擎曲线。数据取决于设备驱动。右键小组件可重启或退出。创意工坊暂未开放，历史布局保留。点击 2048 后用 WASD 或方向键移动，扫雷中键切换旗帜。请将本版完整解压到新目录，避免混用旧翻译模型。

从计算器卡片点“展开”，或使用 --calculator 打开独立窗口。右上菜单提供基础、科学、程序员、转换和 RPN。点击显示值或按 Ctrl+C 复制。历史在本次运行中按窗口保存。程序员使用 64 位无符号整数，运算按 64 位回绕。转换支持温度、长度、质量和距离，点击单位切换。

双击系统监控卡片，进入“任务管理器”。管理中心 → 外观 → 系统监控 · 任务管理器样式，可切换活动监视器和经典侧栏。首次安装默认活动监视器，已有设置默认经典侧栏。Ctrl+F 搜索，双击查看详情。结束任务可能丢失未保存的数据。未授权进程可能不在列表中。能耗和网络展示设备级摘要，进程表保留 CPU 参考。进程 I/O 包含非磁盘操作。

升级前退出旧程序，保留旧便携目录及数据备份。新版本请解压到独立目录，完整保留 offline。回退时退出新版并恢复备份，避免并行写入。移动确认框时使用上一次父窗快照的低分辨率模糊预览，松手后恢复完整材质。

# PaneBloom 1.0.0-build013

本版优化课程表拖动、节次校验、目录与附件选择、未保存提示和显示器名称。断开屏幕的布局仍保留，重新连接后可继续使用。切换翻译方式后请应用设置，旧译文会清空，输入内容保留。

股票行情受数据源延迟影响，休市和失败时会降低刷新频率。启用屏幕使用时间后，本次运行中识别到的本地应用会尝试加载图标，读取失败时保留默认标识。图标仅在内存缓存。

解压完整目录，保留 offline 及其中的许可证和语言包。关闭旧版本后再启动新版。课程和提醒仍在原日历库中。课程附件为本地路径引用。导出 .ics 只包含当前学期，不含附件。删除课表后可在最近删除中逐条恢复课程到默认日历。
开机自动启动默认使用当前用户注册表。登录任务以当前用户运行。服务方式需管理员将程序完整安装到受保护的 Program Files\PaneBloom 目录，再以管理员身份设置。更换程序位置前先关闭旧版开机启动。
网格在同一会话下锁定首次有效工作区。修改分辨率或 DPI 会刷新，永久更改 Dock 留边后请重新启动。
build021 的翻译引擎和语言包见上方说明。

# PaneBloom 1.0.0 build011 · 升级和恢复

退出旧版托盘程序，完整解压 ZIP 到新目录。保留旧目录和备份。启动 panebloom.exe，检查原有布局、笔记、附件和待办。原快捷方式仍指向旧目录，请更新目标路径。已启用开机启动且检测到旧发行目录时，确认后更新同一个 DesktopWidget 启动项。未知命令请在系统中自行核实。

默认数据目录为 %LOCALAPPDATA%\PaneBloom。首次启动若新目录不存在，程序将从 %LOCALAPPDATA%\DesktopWidget 复制数据，保留旧目录。若两个目录都已存在，程序使用新目录，不会合并或覆盖。指定 --data-dir 可跳过自动迁移。升级前退出程序并复制整个目录，包含 config、content、附件和 settings.json。不要在两个版本中同时修改同一份数据。当前仍使用 v3 内容格式。

配置无法读取时先退出并另存损坏文件。将 backups 下最近可用的 widget-*.json 复制为 config\widget.json，再运行 panebloom.exe --validate --config "配置目录完整路径" --schemas "程序目录\schemas" 检查。失败时尝试更早的副本。设置损坏时从备份单独恢复 settings.json。保存失败先检查空间和权限，保留当前草稿并重试。

需要回退时先备份当前目录，退出新版，运行原 build010。若需要恢复升级前的状态，请使用整份升级前的数据副本，另行保留升级后的新增内容。检查快捷方式与开机启动路径。

## Upgrade and recovery

Quit the old tray app and back up the entire %LOCALAPPDATA%\DesktopWidget folder. Extract the ZIP separately and run panebloom.exe. Update shortcuts. Confirm the startup repair only if you recognize the old installation. When %LOCALAPPDATA%\PaneBloom does not exist, the app copies the legacy data into it and keeps the old folder for rollback. Existing folders are not merged. An explicit --data-dir skips migration.

Before recovery, quit and preserve a copy of the current data. Restore config\widget.json from a validated backups\widget-*.json copy, or settings.json from your backup. Check disk space and permissions before retrying a failed save. For rollback, quit PaneBloom and start build010. Keep new data separately before restoring an older snapshot. Check startup and shortcut targets.
