#pragma once

#include <windows.h>
#include <d3d11.h>
#include <windows.graphics.capture.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <span>

namespace dw::gfx {

// 功能：动态壁纸宿主窗口的描述。动态壁纸程序（如 Wallpaper Engine）把壁纸
// 渲染进桌面外壳下的一个窗口；capture 是可用于 Windows.Graphics.Capture 的
// 顶层窗口，content 是实际渲染窗口。
struct WallpaperHost {
  HWND capture = nullptr;
  HWND content = nullptr;
  RECT rect{};
  std::wstring class_name;
  std::wstring title;
  uint32_t process_id = 0;
};

// 功能：枚举动态壁纸宿主候选。与图标共用根窗口时只接受已校验进程的
// 渲染子窗，capture 限定可采样的最外层。找不到时返回空列表。
// 线程：任意线程，但只在 UI 线程调用以保持结果与桌面层级一致。
std::vector<WallpaperHost> FindWallpaperHosts();

// 在后台工作线程读取已确认的 Wallpaper Engine 渲染 HWND，并返回降采样像素。
struct PrintedWallpaperFrame {
  const uint8_t* pixels = nullptr;
  uint64_t fingerprint = 0;
  UINT width = 0;
  UINT height = 0;
  ID3D11Texture2D* surface = nullptr;
};
bool IsWallpaperEngineRenderer(const WallpaperHost& host);
// 每个宿主独享一条后台线程。Poll 返回的视图仅在下次 Request 前有效。
class WallpaperPrintStream {
 public:
  WallpaperPrintStream(HWND content, ID3D11Device* device, std::function<void()> notify);
  ~WallpaperPrintStream();
  WallpaperPrintStream(const WallpaperPrintStream&) = delete;
  WallpaperPrintStream& operator=(const WallpaperPrintStream&) = delete;
  bool Poll(PrintedWallpaperFrame* frame);
  void Request();
 private:
  struct State;
  std::shared_ptr<State> state_;
};

// 功能：该宿主可尝试捕获的窗口链：内容窗口及其每一级父窗口（去重，直至顶层）。
// Windows.Graphics.Capture 对子窗口和部分外壳窗口可能拒绝，调用方按顺序尝试。
std::vector<HWND> WallpaperCaptureCandidates(const WallpaperHost& host);

// 功能：查询系统是否支持 Windows.Graphics.Capture。返回 false 表示查询失败
// （旧系统没有该静态接口），此时调用方仍可尝试抓取；supported 只在成功时写入。
bool QueryGraphicsCaptureSupported(bool* supported);

// 功能：持有一次 Windows.Graphics.Capture 会话，持续把壁纸宿主窗口的合成
// 结果复制到本类拥有的 D3D11 纹理。同一时刻最多一个抓取会话；帧池回传的
// 纹理在下一次 Poll 前复制走，避免帧池回收后继续访问。
// 线程：Open/Poll/Close 必须在同一个拥有 ID3D11Device 的线程调用。
class WallpaperFrameCapturer {
 public:
  WallpaperFrameCapturer();
  ~WallpaperFrameCapturer();
  WallpaperFrameCapturer(const WallpaperFrameCapturer&) = delete;
  WallpaperFrameCapturer& operator=(const WallpaperFrameCapturer&) = delete;

  bool Open(HWND window, ID3D11Device* device, std::string* error);
  void Close();
  bool opened() const { return session_ != nullptr; }
  HWND window() const { return window_; }
  // 功能：取最新一帧并复制到内部纹理。没有新帧时 updated=false。
  // 返回 false 表示会话失效（宿主销毁、尺寸变化、设备错误），调用方应关闭后重开。
  bool Poll(ID3D11DeviceContext* context, ID3D11Texture2D** texture, UINT* width,
            UINT* height, bool* updated, std::string* error);
  uint64_t frame_count() const { return frame_count_; }

 private:
  HWND window_ = nullptr;
  UINT width_ = 0;
  UINT height_ = 0;
  uint64_t frame_count_ = 0;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> copy_;
  Microsoft::WRL::ComPtr<ABI::Windows::Graphics::Capture::IDirect3D11CaptureFramePool> pool_;
  Microsoft::WRL::ComPtr<ABI::Windows::Graphics::Capture::IGraphicsCaptureSession> session_;
};

// 功能：把一帧 BGRA 纹理按块平均降采样到 CPU 像素，供 C# 玻璃材质采样。
// 结构：复用一块 staging 纹理，避免每帧重新分配整屏 GPU 资源。
// 线程：必须与创建纹理的设备上下文同线程调用；Map 是同步读回。
class WallpaperFrameDownsampler {
 public:
  WallpaperFrameDownsampler() = default;
  ~WallpaperFrameDownsampler() = default;
  WallpaperFrameDownsampler(const WallpaperFrameDownsampler&) = delete;
  WallpaperFrameDownsampler& operator=(const WallpaperFrameDownsampler&) = delete;

  // 功能：读回纹理并降采样，输出 pitch 为 width*4 的 BGRA 像素。
  bool Capture(ID3D11Device* device, ID3D11DeviceContext* context,
               ID3D11Texture2D* texture, UINT max_width, UINT max_height,
               std::vector<uint8_t>* pixels, UINT* width, UINT* height,
               std::string* error);

 private:
  Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;
  UINT staging_width_ = 0;
  UINT staging_height_ = 0;
};

// 功能：对一帧像素做轻量内容指纹（固定网格采样）。用于区分“动态壁纸产生
// 了新画面”和“同一帧被重复回传”，避免静止画面持续重绘。
uint64_t FrameFingerprint(std::span<const uint8_t> pixels, UINT width, UINT height,
                          UINT pitch);

}  // namespace dw::gfx
