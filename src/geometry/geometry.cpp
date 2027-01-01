/*
 * 功能：实现用户约定的三次贝塞尔圆角矩形及按尺寸/半径缓存。
 * 主要函数：CreateBezierRoundedRect、GeometryCache::Get。
 * 生命周期：调用方拥有输出几何；缓存必须短于 D2D factory。
 */
#include "geometry/geometry.h"

#include <d2d1helper.h>

#include <algorithm>
#include <cmath>
#include <objidl.h>
#define GDIPVER 0x0110
#include <gdiplus.h>

namespace dw::ui {
namespace {

// 从右上角开始，四个角各由起点、两个控制点和终点组成。
struct Corners {
  D2D1_POINT_2F p[16];
  Corners(float l,float t,float r,float b,float radius) {
    const float a=std::clamp(radius,0.f,std::min(r-l,b-t)*.5f);
    const float h=a*.675f,e=h*.000155f;
    const D2D1_POINT_2F points[]={
      {r-a,t},{r-a+h,t+e},{r-e,t+a-h},{r,t+a},
      {r,b-a},{r-e,b-a+h},{r-a+h,b-e},{r-a,b},
      {l+a,b},{l+a-h,b-e},{l+e,b-a+h},{l,b-a},
      {l,t+a},{l+e,t+a-h},{l+a-h,t+e},{l+a,t}};
    std::copy_n(points,16,p);
  }
};

bool BoxPath(HDC dc,int l,int t,int r,int b,int dx,int dy) {
  if (!dc || r<=l || b<=t || !BeginPath(dc)) return false;
  const Corners curve(float(l),float(t),float(r),float(b),std::min(dx,dy)*.5f);
  POINT p[16]{};
  for (int i=0;i<16;++i) p[i]={std::lround(curve.p[i].x),std::lround(curve.p[i].y)};
  MoveToEx(dc,p[15].x,p[15].y,nullptr);
  for (int i=0;i<16;i+=4) {
    LineTo(dc,p[i].x,p[i].y);
    PolyBezierTo(dc,p+i+1,3);
  }
  CloseFigure(dc);
  return EndPath(dc)!=FALSE;
}

}  // namespace

// UI 线程仅在尺寸或 DPI 变化时重建掩码。四角共用一条曲线，避免 GDI 对
// 控制点取整后切掉 D2D 的半透明边缘。原生不透明窗口按像素中心选取区域。
HRGN BezierRegion(int l,int t,int r,int b,int dx,int dy,bool preserve_coverage) {
  if (l>=r || t>=b) return nullptr;
  const int width=r-l,height=b-t;
  const float radius=.5f*std::min({width,height,dx,dy});
  if (radius<=0) return CreateRectRgn(l,t,r,b);
  const int limit=static_cast<int>(std::ceil(radius));
  HRGN mask=CreateRectRgn(l,t,r,b);
  if (!mask) return nullptr;
  HRGN cut=CreateRectRgn(0,0,0,0);
  if (!cut) { DeleteObject(mask); return nullptr; }
  const float offset=preserve_coverage ? 1.125f : .5f;
  int x=limit;
  for (int y=0;y<limit && x>0;++y) {
    while (x>0 && ContainsRoundedRect(float(width),float(height),radius,
                                       x-1+offset,y+offset)) --x;
    if (!x) break;
    for (int top : {t+y,b-y-1}) {
      for (int left : {l,r-x}) {
        if (!SetRectRgn(cut,left,top,left+x,top+1) ||
            CombineRgn(mask,mask,cut,RGN_DIFF)==ERROR) {
          DeleteObject(cut);
          DeleteObject(mask);
          return nullptr;
        }
      }
    }
  }
  DeleteObject(cut);
  return mask;
}

// 原生控件的 DC 已包含背景，按覆盖率混合边缘，描边完全落在控件内部。
static bool PaintShape(HDC dc,int l,int t,int r,int b,float radius,bool oval) {
  struct Runtime {
    ULONG_PTR token=0;
    Runtime(){Gdiplus::GdiplusStartupInput input; Gdiplus::GdiplusStartup(&token,&input,nullptr);}
    ~Runtime(){if(token) Gdiplus::GdiplusShutdown(token);}
  };
  static Runtime runtime;
  if(!dc || !runtime.token || r<=l || b<=t) return false;
  auto pen=GetCurrentObject(dc,OBJ_PEN),brush=GetCurrentObject(dc,OBJ_BRUSH);
  LOGPEN lp{}; LOGBRUSH lb{};
  GetObjectW(pen,sizeof(lp),&lp); GetObjectW(brush,sizeof(lb),&lb);
  if(pen==GetStockObject(DC_PEN)) lp.lopnColor=GetDCPenColor(dc);
  if(brush==GetStockObject(DC_BRUSH)) lb.lbColor=GetDCBrushColor(dc);
  auto color=[](COLORREF c){return Gdiplus::Color(255,GetRValue(c),GetGValue(c),GetBValue(c));};
  const float width=lp.lopnStyle==PS_NULL?0.f:float(std::max(1L,lp.lopnWidth.x));
  const float d=width*.5f;
  if(r-l<=width || b-t<=width) return false;
  Gdiplus::Graphics g(dc);
  if (g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias8x8)!=Gdiplus::Ok) {
    g.GetLastStatus();
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  }
  g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
  Gdiplus::GraphicsPath path;
  if(oval) path.AddEllipse(l+d,t+d,r-l-width,b-t-width);
  else {
    Corners corners(l+d,t+d,r-d,b-d,radius-d);
    for(int i=0;i<16;i+=4) {
      const auto* p=corners.p+i;
      path.AddBezier(p[0].x,p[0].y,p[1].x,p[1].y,p[2].x,p[2].y,p[3].x,p[3].y);
    }
    path.CloseFigure();
  }
  if(lb.lbStyle!=BS_NULL) {Gdiplus::SolidBrush fill(color(lb.lbColor));g.FillPath(&fill,&path);}
  if(width>0) {Gdiplus::Pen stroke(color(lp.lopnColor),width);g.DrawPath(&stroke,&path);}
  return g.GetLastStatus()==Gdiplus::Ok;
}
void DrawEllipse(HDC dc,int l,int t,int r,int b) {
  if(!PaintShape(dc,l,t,r,b,0,true)) Ellipse(dc,l,t,r,b);
}
void DrawBezierBox(HDC dc,int l,int t,int r,int b,int dx,int dy) {
  if (!PaintShape(dc,l,t,r,b,std::min(dx,dy)*.5f,false) &&
      BoxPath(dc,l,t,r-1,b-1,dx,dy)) StrokeAndFillPath(dc);
}

HRESULT CreateBezierRoundedRect(ID2D1Factory* factory, const D2D1_RECT_F& bounds, float radius,
                                ID2D1PathGeometry** out_geometry) noexcept {
  if (!out_geometry) return E_POINTER;
  *out_geometry = nullptr;
  if (!factory) return E_POINTER;
  const float width = bounds.right - bounds.left;
  const float height = bounds.bottom - bounds.top;
  if (!std::isfinite(bounds.left) || !std::isfinite(bounds.top) ||
      !std::isfinite(bounds.right) || !std::isfinite(bounds.bottom) ||
      !std::isfinite(width) || !std::isfinite(height) || !std::isfinite(radius) ||
      width <= 0.0f || height <= 0.0f || radius < 0.0f) {
    return E_INVALIDARG;
  }
  const float limit = (width < height ? width : height) * 0.5f;
  const float r = std::min(radius, limit);
  const Corners curve(bounds.left,bounds.top,bounds.right,bounds.bottom,r);

  ID2D1PathGeometry* geometry = nullptr;
  HRESULT hr = factory->CreatePathGeometry(&geometry);
  if (FAILED(hr)) return hr;
  ID2D1GeometrySink* sink = nullptr;
  hr = geometry->Open(&sink);
  if (FAILED(hr)) {
    geometry->Release();
    return hr;
  }
  sink->SetFillMode(D2D1_FILL_MODE_WINDING);
  sink->BeginFigure(D2D1::Point2F(bounds.left + r, bounds.top),
                    D2D1_FIGURE_BEGIN_FILLED);
  if (r == 0.0f) {
    sink->AddLine(D2D1::Point2F(bounds.right, bounds.top));
    sink->AddLine(D2D1::Point2F(bounds.right, bounds.bottom));
    sink->AddLine(D2D1::Point2F(bounds.left, bounds.bottom));
  } else {
    for (int i=0;i<16;i+=4) {
      sink->AddLine(curve.p[i]);
      sink->AddBezier(D2D1::BezierSegment(curve.p[i+1],curve.p[i+2],curve.p[i+3]));
    }
  }
  sink->EndFigure(D2D1_FIGURE_END_CLOSED);
  // AddLine/AddBezier 不返回 HRESULT，写入错误通过 Close 汇总。
  hr = sink->Close();
  sink->Release();
  if (FAILED(hr)) {
    geometry->Release();
    return hr;
  }
  *out_geometry = geometry;
  return S_OK;
}

bool ContainsRoundedRect(float width, float height, float radius, float x, float y) {
  if (!std::isfinite(width) || !std::isfinite(height) || width <= 0.0f || height <= 0.0f ||
      !std::isfinite(x) || !std::isfinite(y)) {
    return false;
  }
  if (x < 0.0f || y < 0.0f || x >= width || y >= height) return false;
  const float limit = std::min(width, height) * 0.5f;
  const float r = std::clamp(std::isfinite(radius) ? radius : 0.0f, 0.0f, limit);
  if (r <= 0.0f) return true;
  const float u=std::min(x,width-x),v=std::min(y,height-y);
  if (u>=r || v>=r) return true;
  const Corners curve(0,0,width,height,r);
  auto at=[&](float t) {
    const float s=1-t;
    return s*s*s*r+3*s*s*t*curve.p[13].y+3*s*t*t*curve.p[14].y;
  };
  float lo=0,hi=1;
  for (int i=0;i<16;++i) {
    const float mid=(lo+hi)*.5f;
    if (at(mid)>v) lo=mid; else hi=mid;
  }
  return u>=at(1-lo);
}

// 原生表单最终以预乘 BGRA 提交。仅在半径变化时计算一个角的覆盖率，
// 内外点直接取整，穿过曲线的像素按 8×8 子像素积分，四角镜像复用。
void CornerMask::Apply(uint32_t* pixels, int width, int height, int diameter) {
  if (!pixels || width <= 0 || height <= 0) return;
  diameter = std::clamp(diameter, 0, std::min(width, height));
  const int side = (diameter + 1) / 2;
  if (diameter_ != diameter) {
    diameter_ = diameter;
    coverage_.resize(side * side);
    const float radius = diameter * .5f;
    auto inside = [&](float x, float y) {
      return ContainsRoundedRect(float(diameter), float(diameter), radius, x, y);
    };
    for (int y = 0; y < side; ++y) {
      for (int x = 0; x < side; ++x) {
        int count = inside(float(x), float(y)) ? 64 : 0;
        if (!count && inside(x + 1.f, y + 1.f)) {
          for (int v = 0; v < 8; ++v)
            for (int u = 0; u < 8; ++u)
              count += inside(x + (u + .5f) / 8, y + (v + .5f) / 8);
        }
        coverage_[y * side + x] = static_cast<uint8_t>((count * 255 + 32) / 64);
      }
    }
  }
  // GDI 不保证保留文字和 BitBlt 区域的 alpha。
  for (size_t i = 0; i < size_t(width) * height; ++i) pixels[i] |= 0xff000000u;
  for (int y = 0; y < side; ++y) {
    for (int x = 0; x < side; ++x) {
      const unsigned a = coverage_[y * side + x];
      if (a == 255) continue;
      for (int row : {y, height - 1 - y}) {
        for (int col : {x, width - 1 - x}) {
          auto& pixel = pixels[size_t(row) * width + col];
          auto channel = [&](int shift) { return ((((pixel >> shift) & 255) * a + 127) / 255) << shift; };
          pixel = (a << 24) | channel(16) | channel(8) | channel(0);
        }
      }
    }
  }
}

Microsoft::WRL::ComPtr<ID2D1PathGeometry> GeometryCache::Get(float width, float height,
                                                             float radius) {
  if (!factory_ || !std::isfinite(width) || !std::isfinite(height) ||
      !std::isfinite(radius) || width <= 0.0f || height <= 0.0f || radius < 0.0f) {
    return nullptr;
  }
  // 分数 DPI 下相邻轮廓可能相差不足 0.25 DIP。复用精确尺寸，避免
  // 先绘制的卡片改变后续按钮的填充、裁切或描边位置。
  const auto key = std::make_tuple(width, height, radius);
  auto it = geometries_.find(key);
  if (it != geometries_.end()) return it->second;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> geometry;
  const HRESULT hr = CreateBezierRoundedRect(
      factory_, D2D1::RectF(0.0f, 0.0f, width, height), radius, &geometry);
  if (FAILED(hr)) return nullptr;
  if (geometries_.size() > 512) geometries_.clear();
  geometries_[key] = geometry;
  return geometry;
}

}  // namespace dw::ui
