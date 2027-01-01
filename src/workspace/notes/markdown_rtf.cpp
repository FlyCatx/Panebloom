// 对话和本地文件共用 Markdown 转义规则，不依赖窗口状态。
#include "workspace/notes/markdown_rtf.h"
#include "common/strings.h"
#include <sstream>

namespace dw::app {
// 仅解释标题、引用、列表、粗体与代码。外部文本无法注入 RTF 指令或对象。
std::string MarkdownRtf(const std::string& text, COLORREF color) {
  std::string out = R"({\rtf1\ansi\deff0{\fonttbl{\f0 Segoe UI;}{\f1 Consolas;}}{\colortbl ;\red)" +
                    std::to_string(GetRValue(color)) + "\\green" +
                    std::to_string(GetGValue(color)) + "\\blue" + std::to_string(GetBValue(color)) +
                    ";}\\uc1\\cf1 ";
  std::wistringstream lines(Utf8ToUtf16(text));
  std::wstring line;
  bool fenced = false;
  while (std::getline(lines, line)) {
    if (line.starts_with(L"\x60\x60\x60")) {
      fenced = !fenced;
      continue;
    }
    out += "{\\pard\\sa100\\fs23 ";
    if (fenced)
      out += "\\f1\\fs21\\li180 ";
    else {
      auto n = line.find_first_not_of(L'#');
      if (n >= 1 && n <= 6 && line[n] == L' ') {
        out += "\\b\\fs" + std::to_string(40 - 3 * n) + " ";
        line.erase(0, n + 1);
      } else if (line.starts_with(L"- ") || line.starts_with(L"* "))
        line.replace(0, 2, L"•  ");
      else if (line.starts_with(L"> ")) {
        out += "\\i\\li240 ";
        line.erase(0, 2);
      }
    }
    bool strong = false, mono = false;
    for (size_t i = 0; i < line.size(); ++i) {
      wchar_t c = line[i];
      if (!fenced && c == 96) {
        mono = !mono;
        out += mono ? "{\\f1 " : "}";
        continue;
      }
      if (!fenced && !mono && c == '*' && i + 1 < line.size() && line[i + 1] == '*') {
        ++i;
        strong = !strong;
        out += strong ? "\\b " : "\\b0 ";
        continue;
      }
      if (c == '\\' || c == '{' || c == '}') out += '\\';
      if (c >= 128)
        out += "\\u" + std::to_string(static_cast<short>(c)) + "?";
      else if (c == '\t')
        out += "\\tab ";
      else if (c >= 32)
        out += char(c);
    }
    if (mono) out += "}";
    out += "\\par}";
  }
  return out + "}";
}
}  // namespace dw::app
