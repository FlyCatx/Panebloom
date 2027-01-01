// 只供 UI 线程跨设备导出位图。常规同设备绘制直接使用源位图。
#pragma once
#include <d2d1_1.h>
#include <wrl/client.h>

namespace dw::ui {
inline Microsoft::WRL::ComPtr<ID2D1Bitmap> CopyBitmapToTarget(
    ID2D1DeviceContext* context, ID2D1Bitmap1* source, ID2D1RenderTarget* target) {
  if (!context || !source || !target) return {};
  const auto size = source->GetPixelSize();
  const auto format = source->GetPixelFormat();
  auto props = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, format);
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> staging;
  if (FAILED(context->CreateBitmap(size, nullptr, 0, props, &staging)) ||
      FAILED(staging->CopyFromBitmap(nullptr, source, nullptr))) return {};
  D2D1_MAPPED_RECT read{};
  if (FAILED(staging->Map(D2D1_MAP_OPTIONS_READ, &read))) return {};
  Microsoft::WRL::ComPtr<ID2D1Bitmap> result;
  const HRESULT upload = target->CreateBitmap(size, read.bits, read.pitch,
                                               D2D1::BitmapProperties(format), &result);
  staging->Unmap();
  if (FAILED(upload)) return {};
  return result;
}
}  // namespace dw::ui
