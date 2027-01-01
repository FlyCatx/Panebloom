# 1.0.0 build008 交付记录

依据已归档的 metadata.json 与 ctest.log，运行 20261219-150640-b3431a。
2026-12-19T15:10:18.9029597+08:00，提交 6ebde04338a45555a31c93297f5b28d8a99417cb，工作树干净。
Windows 10 19045 x64 Release，VS 18.13.12503.80，MSVC 14.52.37025，SDK 10.0.26100.0，CMake 4.3.1-msvc1，Git 2.56.0.windows.4，.NET SDK 10.0.402，PowerShell 7.7.0。

unit 168、supervisor 8、gfx 15、input 2、ui 13、app 10，共 216 项通过。
CTest、暂存验证、暂存冒烟、解包冒烟退出码均为 0，无源码路径泄漏。
此前 fd4393c 的前台探针最后一次左键计数未增长，原因未确定，未计入本次通过数。

DesktopWidget-1.0.0-build008-win64.zip
SHA-256 AB367F78924B496F4699B264A096D9CE707A625D1DF6B7BE035BF95943F21AC0

混合 DPI 触控、真实驱动移除、屏幕阅读器、输入法候选、Windows 11 24H2 与 Windows 10 1809 未验证。
数据升级和功能限制见 [发行说明](RELEASE_NOTES_1.0.0-build008.md)。
