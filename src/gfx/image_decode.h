#pragma once

#include <windows.h>
#include <d2d1.h>
#include <wincodec.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace dw::gfx {

// 功能：WIC 解码后的 CPU 像素（32bpp PBGRA，自上而下）。
// 生命周期：调用方拥有；跨线程传输前必须与目标线程解码结果分离。
struct DecodedPixels {
  UINT width = 0;
  UINT height = 0;
  UINT pitch = 0;
  std::vector<uint8_t> bgra;
};

// 功能：把图片解码为 GPU 位图。编辑器与逐帧场景绘制共用该解码规则。
// 参数：target 决定位图所属设备；文件必须已通过调用方路径校验。
// 返回：失败时写入 error 并保持输出为空。
bool DecodeImageToBitmap(IWICImagingFactory* wic, ID2D1RenderTarget* target,
                         const std::filesystem::path& path,
                         ID2D1Bitmap** bitmap, std::string* error);

// 功能：把图片解码为 CPU 像素，用于后台壁纸来源任务。
// 参数：max_dimension/max_pixels 是硬上限；超限直接失败，不分配部分缓冲。
bool DecodeImageToBgra(IWICImagingFactory* wic, const std::filesystem::path& path,
                       UINT max_dimension, uint64_t max_pixels, DecodedPixels* pixels,
                       std::string* error);

// 功能：把图片解码为不超过预算的 CPU 像素；超限时用 WIC 缩放器先降采样。
// 用途：壁纸背景只需要模糊后的低频信息，降采样同时限制内存和后续模糊成本。
bool DecodeImageToBgraScaled(IWICImagingFactory* wic, const std::filesystem::path& path,
                             UINT max_dimension, uint64_t max_pixels,
                             DecodedPixels* pixels, std::string* error);

// 功能：按场景的 fit 规则计算图片目标矩形。
// 规则：stretch 填满；contain 等比缩放并居中；none 使用自然尺寸并居中。
// 坐标：全部为 DIP；bitmap 尺寸为像素。宽高非正时返回输入矩形。
D2D1_RECT_F FitImageRect(double x, double y, double width, double height,
                         const std::string& fit, UINT bitmap_width, UINT bitmap_height);

}  // namespace dw::gfx
