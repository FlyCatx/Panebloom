#include "content/note_model.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "common/strings.h"
#include "content/note_assets.h"

namespace dw::content {
namespace {

// 功能：公历日期换算为 1970-01-01 起的天数（Howard Hinnant 的 days_from_civil）。
// 参数：调用方保证 year/month/day 已通过 Date::valid()。
// 返回：可为负的天数；不做时区换算，纯日历算术。
int64_t DaysFromCivil(int year, unsigned month, unsigned day) {
  year -= month <= 2 ? 1 : 0;
  const int era = (year >= 0 ? year : year - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(year - era * 400);
  const int shifted_month = static_cast<int>(month) + (month > 2 ? -3 : 9);
  const unsigned doy =
      (153u * static_cast<unsigned>(shifted_month) + 2u) / 5u + day - 1u;
  const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

// 功能：日期对应的天序号；非法日期返回 false，便于分组时区分坏数据。
bool DayNumber(const calendar::Date& date, int64_t* days) {
  if (!days || !date.valid()) return false;
  *days = DaysFromCivil(date.year, static_cast<unsigned>(date.month),
                        static_cast<unsigned>(date.day));
  return true;
}

// 功能：按 '\n' 拆行并去掉行尾 '\r'。空文本返回一行空串，保证块数至少为 1 的语义
//       在调用方一致（空笔记 = 一个空段落）。
std::vector<std::string> SplitLines(const std::string& text) {
  std::vector<std::string> lines;
  std::string current;
  for (char c : text) {
    if (c == '\n') {
      if (!current.empty() && current.back() == '\r') current.pop_back();
      lines.push_back(current);
      current.clear();
    } else {
      current.push_back(c);
    }
  }
  if (!current.empty() && current.back() == '\r') current.pop_back();
  lines.push_back(current);
  return lines;
}

// 功能：把 UTF-8 文本截断到不超过 max_bytes 的最后一个完整码位。
// 返回：截断后的字节数（== text.size() 表示未截断）。
size_t Utf8PrefixLength(const std::string& text, size_t max_bytes) {
  if (text.size() <= max_bytes) return text.size();
  size_t cut = max_bytes;
  // 回退到码位起始字节，避免把 3/4 字节序列切成半个字符。
  while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0u) == 0x80u) --cut;
  return cut;
}

bool Fail(std::string* error, std::string message) {
  if (error) *error = std::move(message);
  return false;
}

bool IsKnownBlockType(NoteBlockType type) {
  switch (type) {
    case NoteBlockType::kParagraph:
    case NoteBlockType::kHeading:
    case NoteBlockType::kBoldLine:
    case NoteBlockType::kBulletList:
    case NoteBlockType::kNumberedList:
    case NoteBlockType::kCheckItem:
    case NoteBlockType::kLink:
    case NoteBlockType::kImage:
    case NoteBlockType::kAttachment:
      return true;
  }
  return false;
}

}  // namespace

const char* NoteBlockTypeName(NoteBlockType type) {
  switch (type) {
    case NoteBlockType::kParagraph: return "paragraph";
    case NoteBlockType::kHeading: return "heading";
    case NoteBlockType::kBoldLine: return "bold";
    case NoteBlockType::kBulletList: return "bullet";
    case NoteBlockType::kNumberedList: return "numbered";
    case NoteBlockType::kCheckItem: return "check";
    case NoteBlockType::kLink: return "link";
    case NoteBlockType::kImage: return "image";
    case NoteBlockType::kAttachment: return "attachment";
  }
  return "paragraph";
}

bool ParseNoteBlockType(const std::string& name, NoteBlockType* type) {
  if (!type) return false;
  static const NoteBlockType kAll[] = {
      NoteBlockType::kParagraph, NoteBlockType::kHeading,  NoteBlockType::kBoldLine,
      NoteBlockType::kBulletList, NoteBlockType::kNumberedList, NoteBlockType::kCheckItem,
      NoteBlockType::kLink,      NoteBlockType::kImage,   NoteBlockType::kAttachment};
  for (NoteBlockType candidate : kAll) {
    if (name == NoteBlockTypeName(candidate)) {
      *type = candidate;
      return true;
    }
  }
  return false;
}

bool IsTextBlock(NoteBlockType type) {
  switch (type) {
    case NoteBlockType::kParagraph:
    case NoteBlockType::kHeading:
    case NoteBlockType::kBoldLine:
    case NoteBlockType::kBulletList:
    case NoteBlockType::kNumberedList:
    case NoteBlockType::kCheckItem:
      return true;
    case NoteBlockType::kLink:
    case NoteBlockType::kImage:
    case NoteBlockType::kAttachment:
      return false;
  }
  return false;
}

std::string DisplayTitle(const NoteDocument& document) {
  const std::string stored = dw::TrimAscii(document.title);
  if (!stored.empty()) return stored;
  // 标题为空时取首个非空行；这里只读，不回写 title，也不改动任何块。
  for (const std::string& line : SplitLines(document.plain_text)) {
    const std::string trimmed = dw::TrimAscii(line);
    if (!trimmed.empty()) return trimmed;
  }
  return std::string();
}

std::string BuildPlainText(const std::vector<NoteBlock>& blocks) {
  std::string text;
  bool first = true;
  for (const NoteBlock& block : blocks) {
    // 图片与附件没有可搜索文字，直接跳过；替代文字不进入投影，避免把文件名当正文。
    if (block.type == NoteBlockType::kImage || block.type == NoteBlockType::kAttachment) continue;
    if (!first) text.push_back('\n');
    text += block.text;
    first = false;
  }
  return text;
}

void RefreshPlainText(NoteDocument* document) {
  if (!document) return;
  document->plain_text = BuildPlainText(document->blocks);
}

bool ValidateDocument(const NoteDocument& document, std::string* error) {
  if (document.content_version != kNoteContentVersion) {
    return Fail(error, "note content_version must be " + std::to_string(kNoteContentVersion) +
                           ", got " + std::to_string(document.content_version));
  }
  if (document.note_id.empty()) return Fail(error, "note id is empty");
  if (document.note_id.size() > kMaxNoteFolderIdBytes) {
    return Fail(error, "note id is longer than " + std::to_string(kMaxNoteFolderIdBytes) +
                           " bytes");
  }
  if (!dw::IsValidUtf8(document.note_id)) return Fail(error, "note id is not valid UTF-8");
  if (document.folder_id.empty()) return Fail(error, "note folder id is empty");
  if (document.folder_id.size() > kMaxNoteFolderIdBytes) {
    return Fail(error, "note folder id is longer than " + std::to_string(kMaxNoteFolderIdBytes) +
                           " bytes");
  }
  if (!dw::IsValidUtf8(document.folder_id)) {
    return Fail(error, "note folder id is not valid UTF-8");
  }
  if (!dw::IsValidUtf8(document.title)) return Fail(error, "note title is not valid UTF-8");
  if (document.title.size() > kMaxNoteTitleBytes) {
    return Fail(error, "note title is longer than " + std::to_string(kMaxNoteTitleBytes) +
                           " bytes");
  }
  if (!dw::IsValidUtf8(document.plain_text)) {
    return Fail(error, "note plain text is not valid UTF-8");
  }
  if (document.plain_text.size() > kMaxNotePlainTextBytes) {
    return Fail(error, "note plain text is longer than " +
                           std::to_string(kMaxNotePlainTextBytes) + " bytes");
  }
  if (document.blocks.size() > kMaxNoteBlockCount) {
    return Fail(error, "note has " + std::to_string(document.blocks.size()) +
                           " blocks, limit is " + std::to_string(kMaxNoteBlockCount));
  }

  size_t total_bytes = document.title.size() + document.plain_text.size();
  for (size_t index = 0; index < document.blocks.size(); ++index) {
    const NoteBlock& block = document.blocks[index];
    const std::string where = "block " + std::to_string(index);
    if (!IsKnownBlockType(block.type)) {
      return Fail(error, where + " has an unknown block type value");
    }
    if (!dw::IsValidUtf8(block.text)) return Fail(error, where + " text is not valid UTF-8");
    if (block.text.size() > kMaxNoteBlockTextBytes) {
      return Fail(error, where + " text is longer than " +
                             std::to_string(kMaxNoteBlockTextBytes) + " bytes");
    }
    total_bytes += block.text.size() + block.asset_id.size();
    if (block.type == NoteBlockType::kImage || block.type == NoteBlockType::kAttachment) {
      if (block.asset_id.empty()) return Fail(error, where + " has no asset reference");
      std::string path_error;
      // 块内引用就是资源根下的相对路径；绝对路径、盘符和 ".." 在这里被拒绝。
      if (!ValidateRelativeAssetPath(block.asset_id, &path_error)) {
        return Fail(error, where + " asset reference rejected: " + path_error);
      }
    } else if (!block.asset_id.empty()) {
      return Fail(error, where + " carries an asset reference but is not a resource block");
    }
    if (block.type == NoteBlockType::kLink && block.text.empty()) {
      return Fail(error, where + " is a link without text");
    }
    if (block.type != NoteBlockType::kCheckItem && block.checked) {
      return Fail(error, where + " is checked but is not a check item");
    }
  }
  if (total_bytes > kMaxNoteDocumentBytes) {
    return Fail(error, "note document is larger than " + std::to_string(kMaxNoteDocumentBytes) +
                           " bytes");
  }
  return true;
}

bool ValidateFolder(const NoteFolder& folder, std::string* error) {
  if (folder.id.empty()) return Fail(error, "folder id is empty");
  if (folder.id.size() > kMaxNoteFolderIdBytes) {
    return Fail(error, "folder id is longer than " + std::to_string(kMaxNoteFolderIdBytes) +
                           " bytes");
  }
  if (!dw::IsValidUtf8(folder.id)) return Fail(error, "folder id is not valid UTF-8");
  if (!dw::IsValidUtf8(folder.name)) return Fail(error, "folder name is not valid UTF-8");
  if (dw::TrimAscii(folder.name).empty()) return Fail(error, "folder name is empty");
  if (folder.name.size() > kMaxNoteFolderNameBytes) {
    return Fail(error, "folder name is longer than " + std::to_string(kMaxNoteFolderNameBytes) +
                           " bytes");
  }
  return true;
}

NoteGroup GroupForDate(const calendar::Date& today, const calendar::Date& updated) {
  int64_t today_days = 0;
  int64_t updated_days = 0;
  if (!DayNumber(today, &today_days) || !DayNumber(updated, &updated_days)) {
    return NoteGroup::kOlderMonth;
  }
  const int64_t diff = updated_days - today_days;
  if (diff >= 0) return NoteGroup::kToday;  // 时钟回拨或未来时间不单独成组
  if (diff == -1) return NoteGroup::kYesterday;
  if (diff >= -6) return NoteGroup::kLast7Days;
  if (diff >= -29) return NoteGroup::kLast30Days;
  return NoteGroup::kOlderMonth;
}

std::string GroupKey(NoteGroup group, const calendar::Date& updated) {
  switch (group) {
    case NoteGroup::kToday: return "today";
    case NoteGroup::kYesterday: return "yesterday";
    case NoteGroup::kLast7Days: return "last7";
    case NoteGroup::kLast30Days: return "last30";
    case NoteGroup::kOlderMonth: {
      if (!updated.valid()) return "month:0000-00";
      // 月份键用当月第一天，跨年时天然带年份，界面直接读键的后 7 个字符。
      return "month:" + calendar::FormatDate(calendar::FirstOfMonth(updated.year, updated.month));
    }
  }
  return "older";
}

bool NoteSortLess(const NoteDocument& a, const NoteDocument& b) {
  if (a.updated_at != b.updated_at) return a.updated_at > b.updated_at;
  return a.note_id < b.note_id;
}

std::string FallbackFolderId() {
  // 固定值而不是随机值：旧数据、回收站恢复和缺少原文件夹的项都要能落到同一处。
  return "folder.default";
}

std::string SummaryText(const NoteDocument& document, size_t max_bytes) {
  const size_t limit = std::max<size_t>(max_bytes, 3);
  std::string summary;
  bool skipped_title_line = false;
  for (const std::string& line : SplitLines(document.plain_text)) {
    const std::string trimmed = dw::TrimAscii(line);
    if (trimmed.empty()) continue;
    if (!skipped_title_line) {
      // 第一行是标题的来源，不重复出现在摘要里。
      skipped_title_line = true;
      continue;
    }
    if (!summary.empty()) summary.push_back(' ');
    summary += trimmed;
    if (summary.size() >= limit * 2) break;  // 早停，避免为长正文拼接整篇文本
  }
  if (summary.size() <= limit) return summary;
  const size_t cut = Utf8PrefixLength(summary, limit);
  std::string truncated = summary.substr(0, cut);
  truncated += "\xE2\x80\xA6";  // U+2026，横省略号
  return truncated;
}

bool IsTextOnlyDocument(const NoteDocument& document) {
  for (const NoteBlock& block : document.blocks) {
    if (!IsTextBlock(block.type)) return false;
    if (!block.asset_id.empty()) return false;
  }
  return true;
}

bool NoteHasThumbnail(const NoteDocument& document) {
  for (const NoteBlock& block : document.blocks) {
    if (block.type == NoteBlockType::kImage) return true;
  }
  return false;
}

bool DocumentFromLegacyNote(const Note& note, NoteDocument* document, std::string* error) {
  if (!document) return Fail(error, "document output is null");
  if (!dw::IsValidUtf8(note.body)) return Fail(error, "legacy note body is not valid UTF-8");
  if (note.body.size() > kMaxNotePlainTextBytes) {
    return Fail(error, "legacy note body is longer than " +
                           std::to_string(kMaxNotePlainTextBytes) + " bytes");
  }
  NoteDocument result;
  result.note_id = note.id;
  result.folder_id = note.folder_id.empty() ? FallbackFolderId() : note.folder_id;
  result.title = note.title;
  result.pinned = note.pinned;
  result.content_version = kNoteContentVersion;
  result.updated_at = note.updated_at;
  // v1 正文没有样式信息，逐行转段落块；空行保留为空段落，段落边界不丢。
  for (const std::string& line : SplitLines(note.body)) {
    NoteBlock block;
    block.type = NoteBlockType::kParagraph;
    block.text = line;
    if (result.blocks.size() < note.line_styles.size()) {
      const char style = note.line_styles[result.blocks.size()];
      block.checked = style == 'x';
      block.type = block.checked ? NoteBlockType::kCheckItem : static_cast<NoteBlockType>(style - '0');
    }
    result.blocks.push_back(std::move(block));
  }
  RefreshPlainText(&result);
  if (!ValidateDocument(result, error)) return false;
  *document = std::move(result);
  return true;
}

bool RebuildBlocksFromText(NoteDocument* document, const std::string& text,
                           std::string* error) {
  if (!document) return Fail(error, "document is null");
  if (!IsTextOnlyDocument(*document)) {
    return Fail(error, "document contains blocks that the plain line editor cannot round-trip");
  }
  if (!dw::IsValidUtf8(text)) return Fail(error, "edited text is not valid UTF-8");
  if (text.size() > kMaxNotePlainTextBytes) {
    return Fail(error, "edited text is longer than " + std::to_string(kMaxNotePlainTextBytes) +
                           " bytes");
  }
  const std::vector<std::string> lines = SplitLines(text);
  std::vector<NoteBlock> blocks;
  blocks.reserve(lines.size());
  for (size_t index = 0; index < lines.size(); ++index) {
    NoteBlock block;
    if (index < document->blocks.size()) {
      block.type = document->blocks[index].type;
      block.checked = document->blocks[index].checked;
    } else {
      block.type = NoteBlockType::kParagraph;
    }
    block.text = lines[index];
    if (block.type != NoteBlockType::kCheckItem) block.checked = false;
    blocks.push_back(std::move(block));
  }
  document->blocks = std::move(blocks);
  RefreshPlainText(document);
  return ValidateDocument(*document, error);
}

bool SetBlockType(NoteDocument* document, size_t first_line, size_t line_count,
                  NoteBlockType type, std::string* error) {
  if (!document) return Fail(error, "document is null");
  if (!IsTextOnlyDocument(*document)) {
    return Fail(error, "block formatting needs the block editor for this document");
  }
  if (!IsTextBlock(type)) {
    return Fail(error, std::string("block type ") + NoteBlockTypeName(type) +
                           " requires a link or asset reference and cannot be applied by line");
  }
  if (document->blocks.empty() || first_line >= document->blocks.size()) {
    return Fail(error, "no lines selected for block formatting");
  }
  const size_t available = document->blocks.size() - first_line;
  const size_t count = std::min(line_count, available);
  if (count == 0) return Fail(error, "no lines selected for block formatting");
  for (size_t offset = 0; offset < count; ++offset) {
    NoteBlock& block = document->blocks[first_line + offset];
    block.type = type;
    if (type != NoteBlockType::kCheckItem) block.checked = false;
  }
  RefreshPlainText(document);
  return ValidateDocument(*document, error);
}

}  // namespace dw::content
