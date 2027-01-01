#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace dw::content { struct NoteDocument; }

namespace dw::content {

// 功能：资源类别。链接没有文件实体，不参与暂存、字节预算或孤儿回收。
enum class NoteAssetKind { kImage, kFile, kLink };

// 功能：预算上限。字节按十进制 MiB 计算（1 MiB = 1024×1024 字节）。
// 说明：解码像素上限按“宽 × 高”判断，先于任何像素缓冲分配；超限直接报错，
//       不做降采样伪装成功（需要缩略图时由调用方先降采样再入账）。
inline constexpr uint64_t kMaxAssetBytes = 20ull * 1024ull * 1024ull;
inline constexpr uint64_t kMaxAssetTotalBytes = 256ull * 1024ull * 1024ull;
inline constexpr uint64_t kMaxAssetDecodedPixels = 24ull * 1000ull * 1000ull;
// 功能：单个资源相对路径的 UTF-8 字节上限。低于 dw::path::SafeRelativePath 的
//       240 字符上限，为资源根前缀与临时后缀留出余量。
inline constexpr size_t kMaxAssetPathBytes = 200;
// 功能：资源条数与 ID 上限。ID 也是相对路径，因此与块内引用同形。
inline constexpr size_t kMaxAssetCount = 4096;
inline constexpr size_t kMaxAssetIdBytes = 64;
// 功能：暂存子目录名。位于 assets_root 下，与已提交资源同级，保证 rename 同卷。
inline constexpr const char* kAssetStagingDirName = "staging";

// 功能：一条受管资源记录。它进入内容文件，不包含绝对路径。
// 说明：id 形如 "<32 位小写十六进制>.<扩展名>"，本身就是一个合法的相对路径；
//       relative_path 是相对 assets_root 的存储位置，当前两者相同，保留两个字段是
//       为了将来分目录存放时不必改块内引用（块内 asset_id 存 id）。
struct NoteAsset {
  std::string id;
  std::string note_id;
  NoteAssetKind kind = NoteAssetKind::kFile;
  std::string relative_path;
  uint64_t bytes = 0;
  std::string sha256;  // 小写十六进制，64 字符
  int64_t created_at = 0;
  std::string name;
};

// 功能：当前资源占用快照。由 BudgetFor 从已提交记录汇总，不读磁盘。
struct AssetBudget {
  uint64_t used_bytes = 0;
  size_t count = 0;
};

// 功能：暂存事务句柄。只在 StageAsset 与 CommitAsset/DiscardStagedAsset 之间传递；
//       不写入内容文件，进程退出后遗留的 *.part 由下一次导入前的清理覆盖。
struct StagedAsset {
  std::string id;
  std::string note_id;
  NoteAssetKind kind = NoteAssetKind::kFile;
  std::string relative_path;
  uint64_t bytes = 0;
  std::string sha256;
  std::filesystem::path staged_path;  // assets_root/staging/<id>.part
};

const char* NoteAssetKindName(NoteAssetKind kind);
bool ParseNoteAssetKind(const std::string& name, NoteAssetKind* kind);

// 功能：该类别是否带文件实体。链接返回 false，不能进入暂存与预算流程。
bool AssetKindHasFile(NoteAssetKind kind);

// 功能：生成新的资源 ID（随机 16 字节 → 32 位小写十六进制，不带扩展名）。
// 线程：内部使用 dw::RandomHex，可在任意线程调用；唯一性由 128 位随机值保证。
std::string NewAssetId();

// 功能：从源文件名提取扩展名，转小写并只保留 [a-z0-9]，最长 8 字符。
// 返回：不可用时返回空串（资源 ID 将不带扩展名）。
std::string AssetExtensionFor(const std::filesystem::path& source);

// 功能：由 ID 与扩展名拼相对路径（"<id>" 或 "<id>.<ext>"），始终使用正斜杠。
std::string AssetRelativePath(const std::string& id, const std::string& extension);

// 功能：校验资源相对路径。
// 参数：relative_path 必须是 UTF-8，且相对 assets_root。
// 拒绝：空串、超长、非法 UTF-8、绝对路径、盘符、UNC、反斜杠、空段、"."、".."、
//       控制字符、保留 DOS 设备名、以及任何通配符或被 SafeRelativePath 拒绝的形式。
// 返回：通过返回 true；失败返回 false 并写 *error（英文，供日志与状态详情）。
bool ValidateRelativeAssetPath(const std::string& relative_path, std::string* error);

// 功能：从已提交资源记录汇总字节数与条数。同一 ID 重复出现只计一次，避免内容文件
//       损坏时把预算算大。
AssetBudget BudgetFor(const std::vector<NoteAsset>& assets);

// 功能：判断再导入 incoming_bytes 是否仍在单件与总量预算内。
// 失败：单件超 kMaxAssetBytes、总量超 kMaxAssetTotalBytes、条数超 kMaxAssetCount 或
//       传入字节为 0（空文件无法重新打开）都返回 false 并写 *error。
bool FitsBudget(const AssetBudget& budget, uint64_t incoming_bytes, std::string* error);

// 功能：判断解码尺寸是否在 2400 万像素以内；用于入账前检查，避免先分配后失败。
bool FitsDecodedPixels(uint64_t width, uint64_t height, std::string* error);

// 功能：计算内存数据的 SHA-256，输出 64 位小写十六进制。
// 用途：资源摘要、导入校验与诊断；摘要不进日志正文，只记录 16 字符前缀。
std::string Sha256Hex(const void* data, size_t size);

// 功能：第一阶段导入：验证源文件 → 复制到 staging → 对**已写入的副本**计算摘要。
// 参数：assets_root 必须已存在且是目录（宿主负责创建）；source 为用户选择的绝对
//       路径；note_id 记录归属；budget 为当前占用快照。
// 返回：成功时填充 *staged，源文件保持不变；失败时不留下任何暂存文件。
// 失败：根目录不存在/不是目录、源不是普通文件、空文件、超过单件或总量预算、
//       根目录被重解析点带出、复制或读取失败。
// 线程：可阻塞，不得在绘制回调中调用。
bool StageAsset(const std::filesystem::path& assets_root, const std::filesystem::path& source,
                NoteAssetKind kind, const std::string& note_id, const AssetBudget& budget,
                StagedAsset* staged, std::string* error);

// 功能：第二阶段提交：校验暂存文件未变 → 目标不存在 → 同一目录内原子 rename 转正。
// 返回：成功时填充 *asset（created_at 取当前 Unix 毫秒），暂存文件消失。
// 失败：暂存文件缺失/尺寸不符/摘要不符、目标已存在（绝不覆盖）、跨卷或权限
//       错误；失败时暂存文件保留，调用方可重试或调用 DiscardStagedAsset 清理。
// 说明：真正的“提交笔记引用”由调用方在本次成功后写入块；顺序必须是先转正后引用，
//       失败时保留原文并清掉暂存，不能出现引用指向不存在的文件。
bool CommitAsset(const std::filesystem::path& assets_root, const StagedAsset& staged,
                 NoteAsset* asset, std::string* error);

// 功能：放弃暂存：删除 staging/<id>.part（不存在视为成功）。不改动已提交资源。
bool DiscardStagedAsset(const std::filesystem::path& assets_root, const StagedAsset& staged,
                        std::string* error);

// 功能：收集没有被任何笔记块引用、也没有被回收站/保留草稿引用的资源。
// 参数：documents 必须包含全部活文档，以及回收站和保留草稿转换出的文档（否则会把
//       可恢复项误报为孤儿）；orphans 收到相对路径，按字典序去重。
// 说明：只报告不删除。真正的清除必须由用户在“最近删除”中确认，并先核对引用计数。
//       链接与图片/附件都按块内 asset_id 匹配 id 或 relative_path。
void CollectGarbage(const std::vector<NoteAsset>& assets,
                    const std::vector<NoteDocument>& documents,
                    std::vector<std::string>* orphans);

// 功能：把相对路径解析为磁盘路径，并确认结果仍在 assets_root 之内。
// 返回：路径已通过校验且未越界时返回 true；否则写 *error 并清空 *absolute_path。
// 说明：用于读取/打开资源前的一次性校验；不创建目录、不访问文件内容。
bool ResolveAssetPath(const std::filesystem::path& assets_root,
                      const std::string& relative_path, std::filesystem::path* absolute_path,
                      std::string* error);

}  // namespace dw::content
