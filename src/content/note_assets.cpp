// StageAsset 暂存并校验附件，CommitAsset 提交，CollectGarbage 清理失去引用的资源。
#include "content/note_assets.h"
#include "content/note_model.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <set>
#include <system_error>

#include "common/path.h"
#include "common/strings.h"

namespace dw::content {
namespace {

// 功能：SHA-256 常量表与实现（FIPS 180-4）。仓库没有通用摘要模块，这里内联一份
//       最小实现；输出与平台摘要一致，接入 BCrypt/CryptoAPI 后可整体替换。
constexpr uint32_t kSha256Round[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

inline uint32_t RotateRight(uint32_t value, int bits) {
  return (value >> bits) | (value << (32 - bits));
}

class Sha256 {
 public:
  Sha256()
      : state_{0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu,
               0x1f83d9abu, 0x5be0cd19u} {}

  void Update(const uint8_t* data, size_t size) {
    if (!data || size == 0) return;
    bits_ += static_cast<uint64_t>(size) * 8ull;
    while (size > 0) {
      const size_t take = std::min(size, sizeof(buffer_) - used_);
      std::memcpy(buffer_ + used_, data, take);
      used_ += take;
      data += take;
      size -= take;
      if (used_ == sizeof(buffer_)) {
        Transform(buffer_);
        used_ = 0;
      }
    }
  }

  std::array<uint8_t, 32> Final() {
    const uint64_t total_bits = bits_;
    buffer_[used_++] = 0x80;
    if (used_ > 56) {
      std::memset(buffer_ + used_, 0, sizeof(buffer_) - used_);
      Transform(buffer_);
      used_ = 0;
    }
    std::memset(buffer_ + used_, 0, 56 - used_);
    for (int i = 0; i < 8; ++i) {
      buffer_[63 - i] = static_cast<uint8_t>((total_bits >> (8 * i)) & 0xFFu);
    }
    Transform(buffer_);
    std::array<uint8_t, 32> digest{};
    for (size_t i = 0; i < 8; ++i) {
      digest[i * 4 + 0] = static_cast<uint8_t>((state_[i] >> 24) & 0xFFu);
      digest[i * 4 + 1] = static_cast<uint8_t>((state_[i] >> 16) & 0xFFu);
      digest[i * 4 + 2] = static_cast<uint8_t>((state_[i] >> 8) & 0xFFu);
      digest[i * 4 + 3] = static_cast<uint8_t>(state_[i] & 0xFFu);
    }
    return digest;
  }

 private:
  void Transform(const uint8_t* block) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
      w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
             (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
             (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
             static_cast<uint32_t>(block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      const uint32_t s0 = RotateRight(w[i - 15], 7) ^ RotateRight(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 = RotateRight(w[i - 2], 17) ^ RotateRight(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
    uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
    for (int i = 0; i < 64; ++i) {
      const uint32_t s1 = RotateRight(e, 6) ^ RotateRight(e, 11) ^ RotateRight(e, 25);
      const uint32_t ch = (e & f) ^ (~e & g);
      const uint32_t temp1 = h + s1 + ch + kSha256Round[i] + w[i];
      const uint32_t s0 = RotateRight(a, 2) ^ RotateRight(a, 13) ^ RotateRight(a, 22);
      const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t temp2 = s0 + maj;
      h = g;
      g = f;
      f = e;
      e = d + temp1;
      d = c;
      c = b;
      b = a;
      a = temp1 + temp2;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
  }

  uint32_t state_[8];
  uint8_t buffer_[64] = {};
  size_t used_ = 0;
  uint64_t bits_ = 0;
};

bool Fail(std::string* error, std::string message) {
  if (error) *error = std::move(message);
  return false;
}

// 功能：对已存在的文件流式计算摘要，避免把 20 MiB 资源整块读进内存。
// 失败：打开失败、读失败返回空串并写 *error。
std::string HashFile(const std::filesystem::path& path, std::string* error) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    Fail(error, "cannot open staged asset for hashing");
    return std::string();
  }
  Sha256 sha;
  std::array<char, 64 * 1024> buffer{};
  while (file) {
    file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    const std::streamsize read = file.gcount();
    if (read > 0) {
      sha.Update(reinterpret_cast<const uint8_t*>(buffer.data()), static_cast<size_t>(read));
    }
  }
  if (file.bad()) {
    Fail(error, "cannot read staged asset for hashing");
    return std::string();
  }
  const std::array<uint8_t, 32> digest = sha.Final();
  return dw::HexEncode(digest.data(), digest.size());
}

// 功能：删除暂存文件，忽略“已不存在”。错误只回写 *error，不影响调用方主流程。
void RemoveStagedFile(const std::filesystem::path& path) {
  std::error_code ec;
  std::filesystem::remove(path, ec);
}

bool IsLowerHex(const std::string& text) {
  if (text.empty()) return false;
  for (char c : text) {
    const bool digit = c >= '0' && c <= '9';
    const bool lower = c >= 'a' && c <= 'f';
    if (!digit && !lower) return false;
  }
  return true;
}

}  // namespace

const char* NoteAssetKindName(NoteAssetKind kind) {
  switch (kind) {
    case NoteAssetKind::kImage: return "image";
    case NoteAssetKind::kFile: return "file";
    case NoteAssetKind::kLink: return "link";
  }
  return "file";
}

bool ParseNoteAssetKind(const std::string& name, NoteAssetKind* kind) {
  if (!kind) return false;
  if (name == "image") {
    *kind = NoteAssetKind::kImage;
    return true;
  }
  if (name == "file") {
    *kind = NoteAssetKind::kFile;
    return true;
  }
  if (name == "link") {
    *kind = NoteAssetKind::kLink;
    return true;
  }
  return false;
}

bool AssetKindHasFile(NoteAssetKind kind) {
  return kind == NoteAssetKind::kImage || kind == NoteAssetKind::kFile;
}

std::string NewAssetId() { return dw::RandomHex(16); }

std::string AssetExtensionFor(const std::filesystem::path& source) {
  std::string extension;
  const std::wstring wide = source.extension().wstring();
  for (wchar_t c : wide) {
    if (c == L'.') continue;
    if (c >= L'A' && c <= L'Z') {
      extension.push_back(static_cast<char>('a' + (c - L'A')));
    } else if ((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9')) {
      extension.push_back(static_cast<char>(c));
    } else {
      return std::string();  // 含非 ASCII 或符号的扩展名不进入资源名
    }
  }
  if (extension.size() > 8) return std::string();
  return extension;
}

std::string AssetRelativePath(const std::string& id, const std::string& extension) {
  if (extension.empty()) return id;
  return id + "." + extension;
}

bool ValidateRelativeAssetPath(const std::string& relative_path, std::string* error) {
  if (relative_path.empty()) return Fail(error, "asset path is empty");
  if (relative_path.size() > kMaxAssetPathBytes) {
    return Fail(error, "asset path is longer than " + std::to_string(kMaxAssetPathBytes) +
                           " bytes");
  }
  // 绝对路径、盘符、UNC、空段、"."、".."、控制字符、保留设备名由共用实现拒绝。
  std::filesystem::path parsed;
  std::string path_error;
  if (!dw::path::SafeRelativePath(relative_path, &parsed, &path_error)) {
    return Fail(error, "asset path rejected: " + path_error);
  }
  // 存储统一使用正斜杠：反斜杠会让 JSON 需要二次转义，也容易和转义序列混淆。
  if (relative_path.find('\\') != std::string::npos) {
    return Fail(error, "asset path must use forward slashes");
  }
  return true;
}

AssetBudget BudgetFor(const std::vector<NoteAsset>& assets) {
  AssetBudget budget;
  std::set<std::string> seen;
  for (const NoteAsset& asset : assets) {
    const std::string key = asset.id.empty() ? asset.relative_path : asset.id;
    if (key.empty()) continue;  // 坏记录不计入预算，由内容校验单独报告
    if (!seen.insert(key).second) continue;
    budget.used_bytes += asset.bytes;
    ++budget.count;
  }
  return budget;
}

bool FitsBudget(const AssetBudget& budget, uint64_t incoming_bytes, std::string* error) {
  if (incoming_bytes == 0) return Fail(error, "asset is empty");
  if (incoming_bytes > kMaxAssetBytes) {
    return Fail(error, "asset is larger than " + std::to_string(kMaxAssetBytes) + " bytes");
  }
  if (budget.count >= kMaxAssetCount) {
    return Fail(error, "asset count limit " + std::to_string(kMaxAssetCount) + " reached");
  }
  if (budget.used_bytes > kMaxAssetTotalBytes ||
      incoming_bytes > kMaxAssetTotalBytes - budget.used_bytes) {
    return Fail(error, "asset total would exceed " + std::to_string(kMaxAssetTotalBytes) +
                           " bytes");
  }
  return true;
}

bool FitsDecodedPixels(uint64_t width, uint64_t height, std::string* error) {
  if (width == 0 || height == 0) return Fail(error, "decoded image has a zero dimension");
  if (width > kMaxAssetDecodedPixels || height > kMaxAssetDecodedPixels ||
      width > kMaxAssetDecodedPixels / height) {
    return Fail(error, "decoded image exceeds " + std::to_string(kMaxAssetDecodedPixels) +
                           " pixels");
  }
  return true;
}

std::string Sha256Hex(const void* data, size_t size) {
  Sha256 sha;
  sha.Update(static_cast<const uint8_t*>(data), size);
  const std::array<uint8_t, 32> digest = sha.Final();
  return dw::HexEncode(digest.data(), digest.size());
}

bool ResolveAssetPath(const std::filesystem::path& assets_root,
                      const std::string& relative_path, std::filesystem::path* absolute_path,
                      std::string* error) {
  if (!absolute_path) return Fail(error, "asset path output is null");
  absolute_path->clear();
  if (assets_root.empty()) return Fail(error, "assets root is empty");
  if (!ValidateRelativeAssetPath(relative_path, error)) return false;
  const std::filesystem::path root = dw::path::GetFullPath(assets_root);
  const std::filesystem::path candidate = root / dw::path::FromUtf8(relative_path);
  if (!dw::path::IsWithin(root, candidate)) {
    return Fail(error, "asset path escapes the assets root");
  }
  *absolute_path = candidate;
  return true;
}

bool StageAsset(const std::filesystem::path& assets_root, const std::filesystem::path& source,
                NoteAssetKind kind, const std::string& note_id, const AssetBudget& budget,
                StagedAsset* staged, std::string* error) {
  if (!staged) return Fail(error, "staged output is null");
  *staged = StagedAsset{};
  if (!AssetKindHasFile(kind)) {
    return Fail(error, "links have no file entity and are stored as note blocks only");
  }
  std::error_code ec;
  if (assets_root.empty() || !std::filesystem::is_directory(assets_root, ec) || ec) {
    return Fail(error, "assets root is not a directory");
  }
  if (source.empty() || !std::filesystem::is_regular_file(source, ec) || ec) {
    return Fail(error, "source is not a regular file");
  }
  const uint64_t bytes = static_cast<uint64_t>(std::filesystem::file_size(source, ec));
  if (ec) return Fail(error, "cannot read source file size: " + ec.message());
  if (!FitsBudget(budget, bytes, error)) return false;

  const std::string extension = AssetExtensionFor(source);
  const std::string id = NewAssetId();
  const std::string relative_path = AssetRelativePath(id, extension);
  std::string path_error;
  if (!ValidateRelativeAssetPath(relative_path, &path_error)) {
    return Fail(error, "generated asset path rejected: " + path_error);
  }

  const std::filesystem::path staging_root =
      assets_root / dw::path::FromUtf8(kAssetStagingDirName);
  std::string directory_error;
  if (!dw::path::EnsureDirectory(staging_root, &directory_error)) {
    return Fail(error, "cannot create staging directory: " + directory_error);
  }
  const std::filesystem::path staged_path = staging_root / dw::path::FromUtf8(id + ".part");
  if (!dw::path::IsWithin(assets_root, staged_path)) {
    return Fail(error, "staging path escapes the assets root");
  }
  std::filesystem::copy_file(source, staged_path, std::filesystem::copy_options::none, ec);
  if (ec) return Fail(error, "cannot copy asset into staging: " + ec.message());

  // 摘要与尺寸都以**已写入的副本**为准，避免源文件在复制期间被替换后记录错值。
  const uint64_t copied = static_cast<uint64_t>(std::filesystem::file_size(staged_path, ec));
  if (ec || copied != bytes) {
    RemoveStagedFile(staged_path);
    return Fail(error, "staged asset size does not match the source");
  }
  const std::string sha256 = HashFile(staged_path, error);
  if (sha256.size() != 64) {
    RemoveStagedFile(staged_path);
    if (error && error->empty()) *error = "cannot hash staged asset";
    return false;
  }

  staged->id = id;
  staged->note_id = note_id;
  staged->kind = kind;
  staged->relative_path = relative_path;
  staged->bytes = bytes;
  staged->sha256 = sha256;
  staged->staged_path = staged_path;
  return true;
}

bool CommitAsset(const std::filesystem::path& assets_root, const StagedAsset& staged,
                 NoteAsset* asset, std::string* error) {
  if (!asset) return Fail(error, "asset output is null");
  *asset = NoteAsset{};
  if (assets_root.empty()) return Fail(error, "assets root is empty");
  if (!ValidateRelativeAssetPath(staged.relative_path, error)) return false;
  if (staged.sha256.size() != 64 || !IsLowerHex(staged.sha256)) {
    return Fail(error, "staged asset digest is not a lowercase hex SHA-256");
  }
  if (staged.bytes == 0 || staged.bytes > kMaxAssetBytes) {
    return Fail(error, "staged asset size is outside the single asset budget");
  }
  if (staged.staged_path.empty()) return Fail(error, "staged asset path is empty");
  std::error_code ec;
  if (!std::filesystem::is_regular_file(staged.staged_path, ec) || ec) {
    return Fail(error, "staged asset file is missing");
  }
  const uint64_t staged_bytes =
      static_cast<uint64_t>(std::filesystem::file_size(staged.staged_path, ec));
  if (ec || staged_bytes != staged.bytes) {
    return Fail(error, "staged asset size changed before commit");
  }
  const std::string digest = HashFile(staged.staged_path, error);
  if (digest != staged.sha256) {
    return Fail(error, "staged asset digest changed before commit");
  }

  const std::filesystem::path destination = assets_root / dw::path::FromUtf8(staged.relative_path);
  if (!dw::path::IsWithin(assets_root, destination)) {
    return Fail(error, "committed asset path escapes the assets root");
  }
  if (std::filesystem::exists(destination, ec)) {
    return Fail(error, "committed asset already exists; resources are never overwritten");
  }
  // 暂存与目标同目录树，rename 在 NTFS 上是原子替换；失败时暂存文件保留供重试。
  // 落位后不再做“尺寸不符”判定：那时文件已经搬走，失败会同时丢掉暂存与目标，
  // 违反“失败时暂存文件保留”的契约。尺寸与摘要已在上面校验过。
  std::filesystem::rename(staged.staged_path, destination, ec);
  if (ec) return Fail(error, "cannot move staged asset into place: " + ec.message());

  asset->id = staged.id;
  asset->note_id = staged.note_id;
  asset->kind = staged.kind;
  asset->relative_path = staged.relative_path;
  asset->bytes = staged.bytes;
  asset->sha256 = staged.sha256;
  asset->created_at = dw::NowUnixMs();
  return true;
}

bool DiscardStagedAsset(const std::filesystem::path& assets_root, const StagedAsset& staged,
                        std::string* error) {
  if (staged.staged_path.empty()) return true;
  if (!dw::path::IsWithin(assets_root, staged.staged_path)) {
    return Fail(error, "staged path is outside the assets root; refusing to delete");
  }
  std::error_code ec;
  std::filesystem::remove(staged.staged_path, ec);
  if (ec) return Fail(error, "cannot remove staged asset: " + ec.message());
  return true;
}

void CollectGarbage(const std::vector<NoteAsset>& assets,
                    const std::vector<NoteDocument>& documents,
                    std::vector<std::string>* orphans) {
  if (!orphans) return;
  orphans->clear();
  std::set<std::string> referenced;
  for (const NoteDocument& document : documents) {
    for (const NoteBlock& block : document.blocks) {
      if (block.type != NoteBlockType::kImage && block.type != NoteBlockType::kAttachment) {
        continue;
      }
      if (!block.asset_id.empty()) referenced.insert(block.asset_id);
    }
  }
  for (const NoteAsset& asset : assets) {
    // 链接没有文件实体，不存在可回收的文件。
    if (!AssetKindHasFile(asset.kind)) continue;
    if (!asset.id.empty() && referenced.count(asset.id) > 0) continue;
    if (!asset.relative_path.empty() && referenced.count(asset.relative_path) > 0) continue;
    const std::string path = asset.relative_path.empty() ? asset.id : asset.relative_path;
    if (!path.empty()) orphans->push_back(path);
  }
  std::sort(orphans->begin(), orphans->end());
  orphans->erase(std::unique(orphans->begin(), orphans->end()), orphans->end());
}

}  // namespace dw::content
