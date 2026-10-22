#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <wrl/client.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace dw::gfx {

class RenderDevice;

// 功能：读取 Windows 桌面壁纸，按显示方式合成到每台监视器，再用 Direct2D
// GaussianBlur 生成可复用的背景纹理。
// 结构：MonitorTexture 保存监视器矩形、来源签名和最终模糊位图；来源查询每五秒
// 最多一次，WIC 解码与模糊只在签名或设备代次变化时执行。
// 线程：只在 UI 线程使用；Initialize 要求调用线程已初始化 COM。
class WallpaperBackdrop {
 public:
  WallpaperBackdrop() = default;
  ~WallpaperBackdrop();
  WallpaperBackdrop(const WallpaperBackdrop&) = delete;
  WallpaperBackdrop& operator=(const WallpaperBackdrop&) = delete;

  void Initialize(RenderDevice* device);
  void Shutdown();
  void OnDeviceChanged();
  void Invalidate() { needs_refresh_ = true; }
  // 低频检查壁纸、显示方式或显示器布局是否变化；不逐帧读文件。
  // 返回 true 表示来源或设备代次发生变化，调用方应请求重绘。
  bool RefreshIfDue();

  struct Slice {
    std::string image;  // 相对资源根的 PNG 路径
    double x = 0;
    double y = 0;
    double width = 0;
    double height = 0;
  };

  // 功能：返回窗口覆盖区域的模糊壁纸切片。图片在壁纸/显示方式/设备变化时
  // 生成并缓存为 PNG，逐帧绘制只读取缓存路径。
  bool GetSlices(const RECT& window_px, float dpi, std::vector<Slice>* slices);

  const char* status_code() const { return status_.c_str(); }
  bool available() const { return status_ == "active"; }

 private:
  struct MonitorDesc {
    RECT rect{};
    UINT dpi = 96;
    std::wstring device_path;
    std::wstring wallpaper;
    int position = 10;  // DESKTOP_WALLPAPER_POSITION_*
    COLORREF background = RGB(0, 0, 0);
    std::wstring key;
  };
  struct MonitorTexture {
    RECT rect{};
    std::wstring key;
    std::string image;
  };

  bool QueryMonitors(std::vector<MonitorDesc>* monitors, std::string* error);
  std::wstring MonitorKey(const MonitorDesc& monitor) const;
  bool BuildTexture(const MonitorDesc& monitor, const MonitorDesc* span_source,
                    MonitorTexture* texture, std::string* error);
  bool EnsureTexture(const MonitorDesc& monitor, MonitorTexture* texture);
  bool EncodePng(const std::vector<uint8_t>& pixels, UINT width, UINT height, UINT pitch,
                 const std::filesystem::path& path, std::string* error);
  RenderDevice* device_ = nullptr;
  std::filesystem::path assets_root_;
  std::string status_ = "disabled";
  std::string last_error_;
  bool initialized_ = false;
  bool needs_refresh_ = true;
  uint64_t device_generation_ = 0;
  uint64_t last_refresh_ms_ = 0;
  std::vector<MonitorDesc> monitors_;
  std::vector<MonitorTexture> textures_;
};

}  // namespace dw::gfx
