#pragma once
#include <windows.h>
#include <string>

namespace dw::app {
// 仅输出 RichEdit 支持的安全文本子集，不导入外部对象或资源。
std::string MarkdownRtf(const std::string& text, COLORREF color);
}  // namespace dw::app
