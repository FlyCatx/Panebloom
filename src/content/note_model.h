#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "calendar/calendar_model.h"
#include "content/content_store.h"

namespace dw::content {

// 功能：内容文档版本。0.9.6 写 v2（事件与分类），0.9.7 写 v3（文件夹、块、资源）。
inline constexpr int kNoteContentVersion = 3;

// 功能：长度与数量上限。标题和正文投影沿用既有 Store 上限，其余为块结构的上限。
// 说明：全部按 UTF-8 字节计算，与 Store::kMaxNoteBodyBytes 一致；整篇文档还必须
//       落在 Store::kMaxFileBytes 的内容文件预算内。
inline constexpr size_t kMaxNoteTitleBytes = Store::kMaxNoteTitleBytes;
inline constexpr size_t kMaxNotePlainTextBytes = Store::kMaxNoteBodyBytes;
inline constexpr size_t kMaxNoteBlockCount = 4000;
inline constexpr size_t kMaxNoteBlockTextBytes = 16 * 1024;
inline constexpr size_t kMaxNoteDocumentBytes = 1024 * 1024;
inline constexpr size_t kMaxNoteFolderIdBytes = 64;
inline constexpr size_t kMaxNoteFolderNameBytes = 120;
inline constexpr size_t kMaxNoteFolderCount = 256;

// 功能：笔记块类型。结构化块是富文本的唯一来源：任何“导出为纯文本”的结果都只是
//       投影，不得反向覆盖 blocks。kImage/kAttachment 只存资源引用，不存像素。
enum class NoteBlockType {
  kParagraph,     // 普通段落行
  kHeading,       // 标题行（列表与正文都可用的行级标题）
  kBoldLine,      // 整行粗体
  kBulletList,    // 项目符号列表行
  kNumberedList,  // 编号列表行；序号由 UI 按连续段计算，不写入 text
  kCheckItem,     // 检查项；checked 为勾选状态
  kLink,          // 链接行；text 为可读文字，asset_id 为空
  kImage,         // 图片；asset_id 为资源根下的相对路径，text 为替代文字
  kAttachment,    // 附件；asset_id 为资源根下的相对路径，text 为显示名
};

// 功能：一个块。text 是块内纯文本，不含列表符号、勾选框或图片标记，因此
//       摘要、搜索投影与无障碍名称都从同一字段派生。
struct NoteBlock {
  NoteBlockType type = NoteBlockType::kParagraph;
  std::string text;
  bool checked = false;   // 仅 kCheckItem 使用
  std::string asset_id;   // 仅 kImage/kAttachment 使用
};

// 功能：文件夹。回收站不是文件夹，由 Store::trash() 单独承载。
// 说明：created_at/updated_at 为 Unix 毫秒；revision 与 Note 一样用于冲突检测。
struct NoteFolder {
  std::string id;
  std::string name;
  int sort = 0;
  bool pinned = false;
  int64_t created_at = 0;
  int64_t updated_at = 0;
  uint64_t revision = 0;
};

// 功能：一篇 v3 笔记。title 与正文分开保存（03-界面设计 §4.3“第一行标题与正文
//       分开保存”），blocks 是唯一富文本源，plain_text 是可删除重建的搜索投影。
// 说明：revision 不在本结构内重复保存——它由 Store 的 Note 持有，避免同一实体出现
//       两个修订号。folder_id 必须是已存在的文件夹或 FallbackFolderId()。
struct NoteDocument {
  std::string note_id;
  std::string folder_id;
  std::string title;
  bool pinned = false;
  int content_version = kNoteContentVersion;
  std::vector<NoteBlock> blocks;
  std::string plain_text;
  int64_t updated_at = 0;
};

// 功能：按本地自然日差分组。由调用方先剔除已删除项与置顶项，再交给列表使用。
// 取值：0 = 今天，1 = 昨天，2–6 = 过去 7 天，7–29 = 过去 30 天，30 及以上按月。
enum class NoteGroup { kToday, kYesterday, kLast7Days, kLast30Days, kOlderMonth };

// 功能：块类型与 JSON 字符串值的互转。写入内容文件时使用稳定英文值，不用界面文案。
const char* NoteBlockTypeName(NoteBlockType type);
bool ParseNoteBlockType(const std::string& name, NoteBlockType* type);

// 功能：该类型是否只由文本行构成（可交给原生 EDIT 安全地往返）。
// 说明：kLink 与资源块参与富文本结构，编辑它们需要块编辑器，因此不算文本行块。
bool IsTextBlock(NoteBlockType type);

// 功能：显示标题。title 非空时直接使用（去首尾 ASCII 空白）；否则取 plain_text 的
//       第一个非空行，仍为空时返回空串。
// 返回：只读结果，**不回写** title，也不修改 plain_text；调用方自行省略号截断。
// 线程：任意线程；纯函数。
std::string DisplayTitle(const NoteDocument& document);

// 功能：构造可搜索纯文本投影：按块顺序用 '\n' 连接各文本块，跳过图片与附件块。
// 说明：空段落块保留为一个空行，保证段落分隔不丢失。该结果只作搜索与摘要用途，
//       不是富文本源，禁止用它覆盖 blocks。
std::string BuildPlainText(const std::vector<NoteBlock>& blocks);

// 功能：把 plain_text 按 blocks 重新计算写回（编辑后刷新投影）。
// 返回：永远成功；调用方仍需再走 ValidateDocument 才能提交。
void RefreshPlainText(NoteDocument* document);

// 功能：校验一篇文档能否提交。
// 参数：error 可为空；失败时写入带块索引的可读原因（英文，供日志与状态详情）。
// 检查：content_version、note_id/folder_id 长度、标题与投影 UTF-8、块数、单块长度、
//       块类型枚举、文本 NUL、图片/附件引用必须是合法相对资源路径且不含 ".."、
//       链接块必须有文字、整篇 UTF-8 字节预算。
// 返回：通过返回 true；任一不合法返回 false 且不修改 document。
bool ValidateDocument(const NoteDocument& document, std::string* error);

// 功能：校验文件夹字段。空名、超长、非 UTF-8、id 非法或空都拒绝。
bool ValidateFolder(const NoteFolder& folder, std::string* error);

// 功能：按本地自然日差给出分组。updated 晚于 today（时钟回拨或夏令时）按今天处理；
//       非法日期按 kOlderMonth 处理，避免把坏数据放进今天的组。
NoteGroup GroupForDate(const calendar::Date& today, const calendar::Date& updated);

// 功能：分组头稳定键，用于滚动锚点、焦点恢复与验收导出；不随界面语言变化。
// 参数：kOlderMonth 返回 "month:YYYY-MM"（当月第一天），其余返回固定英文键。
std::string GroupKey(NoteGroup group, const calendar::Date& updated);

// 功能：列表排序比较：先按 updated_at 降序，相同时间再按 ID 升序。
// 前提：调用方已剔除已删除项与置顶项（置顶集合由文件夹/调用方单独排序）。
bool NoteSortLess(const NoteDocument& a, const NoteDocument& b);

// 功能：稳定默认文件夹 ID。旧回收站恢复、找不到原文件夹时回落到这里。
std::string FallbackFolderId();

// 功能：列表第二行摘要：跳过标题所使用的首个非空行，把其余非空行用空格连接，
//       按 max_bytes 截断到 UTF-8 边界并追加省略号。
// 参数：max_bytes 为投影字节上限，小于 3 时按 3 处理。
std::string SummaryText(const NoteDocument& document, size_t max_bytes);

// 功能：文档是否只含文本行块（段落、行标题、粗体行、两类列表、检查项）。
// 返回：真表示可以安全地交给原生 EDIT 往返；图片、附件、链接返回假。
bool IsTextOnlyDocument(const NoteDocument& document);

// 功能：文档是否有图片块，供列表右侧 44×44 缩略图位与行内距使用。
bool NoteHasThumbnail(const NoteDocument& document);

// 功能：v1 纯文本 Note 到 v3 文档的迁移转换，保持 ID、标题、正文、时间与归属。
// 参数：note 为 Store 中的既有记录；created_at 不进入 NoteDocument（由文件夹/内容
//       文件保留），这里只搬 updated_at。
// 返回：正文按 '\n' 拆成段落块（行内容原样保留，CRLF 的 '\r' 去掉），plain_text
//       重新生成。失败只在正文超过 64 KiB 或非法 UTF-8 时发生，返回 false。
// 说明：迁移不写回任何地方，调用方决定何时提交 v3 结构。
bool DocumentFromLegacyNote(const Note& note, NoteDocument* document, std::string* error);

// 功能：用编辑后的纯文本重建文本行块，并按行号保留旧块的类型与勾选状态。
// 前提：IsTextOnlyDocument(*document) 必须为真，否则返回 false（禁止压平资源块）。
// 契约：第 i 行沿用旧第 i 块的行样式；行数增加时新增行是段落；行数减少时其后的行
//       按行号接续。因此删除中间行会让后续行沿用它原本的样式索引——这是 0.9.7 已知
//       限制，编辑器接入块级撤销后由块编辑替代。
// 失败：文本超过 kMaxNotePlainTextBytes、非法 UTF-8、含 NUL，或文档非文本行结构。
bool RebuildBlocksFromText(NoteDocument* document, const std::string& text,
                           std::string* error);

// 功能：对若干连续行设置块类型（标题、粗体行、项目/编号列表、检查项、段落）。
// 参数：first_line 从 0 开始；line_count 超出范围时按可用行裁剪。
// 失败：文档非文本行结构、空区间或类型为链接/资源块（那需要资源引用）时返回 false。
// 说明：改为非检查项时清除 checked；改为检查项时保留原有勾选值。
bool SetBlockType(NoteDocument* document, size_t first_line, size_t line_count,
                  NoteBlockType type, std::string* error);

}  // namespace dw::content
