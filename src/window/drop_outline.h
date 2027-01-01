// 拖动落位预览。Render 生成预乘 BGRA 轮廓，Show 将其交给分层窗口缓存。
// 仅限 UI 线程。DIB、DC 在上传后释放，Hide 销毁分层窗口及系统缓存。
#pragma once
#include <windows.h>
#include <d2d1helper.h>
#include <shellscalingapi.h>
#include <algorithm>

#include "geometry/geometry.h"

namespace dw::window {

class DropOutlineBitmap {
  HDC dc_=nullptr;
  HBITMAP bitmap_=nullptr;
  HGDIOBJ previous_=nullptr;
  void* bits_=nullptr;
 public:
  DropOutlineBitmap()=default;
  DropOutlineBitmap(const DropOutlineBitmap&)=delete;
  DropOutlineBitmap& operator=(const DropOutlineBitmap&)=delete;
  ~DropOutlineBitmap(){
    if(previous_) SelectObject(dc_,previous_);
    if(bitmap_) DeleteObject(bitmap_);
    if(dc_) DeleteDC(dc_);
  }
  const DWORD* pixels() const { return static_cast<DWORD*>(bits_); }
  HDC dc() const { return dc_; }

  // 借用组件工厂，以物理像素绘制一次。奇偶填充同时保留内外边缘的部分覆盖像素。
  // 无法建立完整空心轮廓或 D2D 目标时返回 false，不上传半成品。
  bool Render(ID2D1Factory* factory,int w,int h,float radius,float stroke) {
    if(!factory || dc_ || stroke<=0 || std::min(w,h)<=2*stroke || int64_t(w)*h>16777216) return false;
    dc_=CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB};
    bitmap_=CreateDIBSection(dc_,&info,DIB_RGB_COLORS,&bits_,nullptr,0);
    if(!dc_||!bitmap_||!(previous_=SelectObject(dc_,bitmap_)))return false;

    using Microsoft::WRL::ComPtr;
    ComPtr<ID2D1PathGeometry> outer,inner;
    ComPtr<ID2D1GeometryGroup> ring;
    ComPtr<ID2D1DCRenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> brush;
    const RECT bounds{0,0,w,h};
    const auto props=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
    radius=std::min(radius,std::min(w,h)*.5f);
    if(FAILED(ui::CreateBezierRoundedRect(factory,D2D1::RectF(0,0,float(w),float(h)),radius,&outer)) ||
       FAILED(ui::CreateBezierRoundedRect(factory,D2D1::RectF(stroke,stroke,w-stroke,h-stroke),
                                          std::max(0.f,radius-stroke),&inner))) return false;
    ID2D1Geometry* paths[]={outer.Get(),inner.Get()};
    if(FAILED(factory->CreateGeometryGroup(D2D1_FILL_MODE_ALTERNATE,paths,2,&ring)) ||
       FAILED(factory->CreateDCRenderTarget(&props,&target)) ||
       FAILED(target->BindDC(dc_,&bounds)) ||
       FAILED(target->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White),&brush))) return false;
    target->BeginDraw();
    target->Clear(D2D1::ColorF(0,0.f));
    target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    target->FillGeometry(ring.Get(),brush.Get());
    if(FAILED(target->EndDraw()))return false;
    GdiFlush();
    return true;
  }
};

class DropOutline {
  HWND border_=nullptr;
  RECT last_{};
  struct Style {
    int w,h;
    UINT dpi;
    float radius,stroke;
    bool light;
    bool operator==(const Style&) const = default;
  } style_{};
 public:
  ~DropOutline(){Hide();}
  void Hide(){
    if(border_ && IsWindow(border_)) DestroyWindow(border_);
    border_=nullptr;
    last_={};
    style_={};
  }

  // 使用候选屏幕的缩放率。仅位置改变时复用系统持有的分层位图，不再裁整数区域。
  void Show(HWND owner,RECT rect,float radius_dip,bool light,ID2D1Factory* factory){
    HWND parent=GetParent(owner);
    const int w=rect.right-rect.left,h=rect.bottom-rect.top;
    if(!parent || w<=0 || h<=0){Hide();return;}
    if(border_ && GetParent(border_)!=parent) Hide();
    UINT dpi=0,dy=0;
    if(FAILED(GetDpiForMonitor(MonitorFromRect(&rect,MONITOR_DEFAULTTONEAREST),
                              MDT_EFFECTIVE_DPI,&dpi,&dy)) || !dpi) dpi=GetDpiForWindow(owner);
    const float scale=dpi?dpi/96.f:1.f;
    const Style style{w,h,dpi,radius_dip*scale,2.f*scale,light};
    if(border_ && style_==style && EqualRect(&rect,&last_))return;
    if(!border_)border_=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE,
      L"STATIC",L"",WS_CHILD|WS_DISABLED,0,0,0,0,parent,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!border_)return;
    if(style_!=style){
      DropOutlineBitmap bitmap;
      SIZE size{w,h};
      POINT src{};
      BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
      if(!bitmap.Render(factory,w,h,style.radius,style.stroke) ||
         !UpdateLayeredWindow(border_,nullptr,nullptr,&size,bitmap.dc(),&src,0,&blend,ULW_ALPHA)){
        Hide();
        return;
      }
      style_=style;
    }
    POINT origin{rect.left,rect.top};
    if(!ScreenToClient(parent,&origin) ||
       !SetWindowPos(border_,HWND_BOTTOM,origin.x,origin.y,w,h,
                     SWP_NOACTIVATE|SWP_SHOWWINDOW|SWP_NOCOPYBITS)){Hide();return;}
    last_=rect;
  }
};
}  // namespace dw::window
