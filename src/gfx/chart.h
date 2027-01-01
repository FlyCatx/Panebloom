#pragma once
#include <d2d1.h>
#include <wrl/client.h>
#include <vector>

namespace dw::gfx {
// 同一条采样折线与基线闭合后只绘制一次，所有采样共享纵向渐变。
inline void FillChart(ID2D1RenderTarget* target, const std::vector<float>& points,
                      float top, float bottom, D2D1_COLOR_F ink) {
  if (points.size() < 4 || bottom <= top || !target) return;
  using Microsoft::WRL::ComPtr;
  ComPtr<ID2D1Factory> factory;
  target->GetFactory(&factory);
  ComPtr<ID2D1PathGeometry> path;
  ComPtr<ID2D1GeometrySink> sink;
  if (FAILED(factory->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return;
  sink->BeginFigure({points.front(),bottom}, D2D1_FIGURE_BEGIN_FILLED);
  for (size_t i=1;i<points.size();i+=2) sink->AddLine({points[i-1],points[i]});
  sink->AddLine({points[points.size()-2],bottom});
  sink->EndFigure(D2D1_FIGURE_END_CLOSED);
  if (FAILED(sink->Close())) return;
  D2D1_GRADIENT_STOP stops[]={{0,ink},{1,{ink.r,ink.g,ink.b,0}}};
  ComPtr<ID2D1GradientStopCollection> collection;
  ComPtr<ID2D1LinearGradientBrush> brush;
  if (SUCCEEDED(target->CreateGradientStopCollection(stops,2,&collection)) &&
      SUCCEEDED(target->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(
          {0,top},{0,bottom}),collection.Get(),&brush)))
    target->FillGeometry(path.Get(),brush.Get());
}
}
