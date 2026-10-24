#pragma once

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>

namespace dw::gfx {

// 功能：用 Windows.Graphics.Capture 抓取一个窗口的合成结果（含 DirectComposition
// 内容和子 HWND），供动态桌面背景和验收截图使用。
// 平台：Win10 1803 及以上；不是最低 1809 系统的唯一来源，调用方必须处理失败。
// 线程：捕获使用 free-threaded 帧池并同步轮询，只允许在拥有目标窗口的 UI 线程调用。
struct CapturedWindowFrame {
  Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
  UINT width = 0;
  UINT height = 0;
};

bool CaptureWindowFrame(HWND hwnd, ID3D11Device* device, CapturedWindowFrame* frame,
                        std::string* error);

// 功能：抓取并把 BGRA 像素复制到 CPU；仅用于诊断/截图，不进入动态背景热路径。
bool CaptureWindowBgra(HWND hwnd, ID3D11Device* device, ID3D11DeviceContext* context,
                       std::vector<uint8_t>* pixels, UINT* width, UINT* height,
                       std::string* error);

// 功能：抓取整个监视器的合成结果（含壁纸与桌面组件），用于无法按窗口抓取的
// DirectComposition 组件验收截图；调用方负责按窗口矩形裁剪。
bool CaptureMonitorBgra(HMONITOR monitor, ID3D11Device* device,
                        ID3D11DeviceContext* context, std::vector<uint8_t>* pixels,
                        UINT* width, UINT* height, std::string* error);

// 功能：把 BGRA 像素编码为 PNG；失败时返回 false。
bool EncodeBgraPng(const std::vector<uint8_t>& pixels, UINT width, UINT height,
                   const std::wstring& path, std::string* error);

}  // namespace dw::gfx
