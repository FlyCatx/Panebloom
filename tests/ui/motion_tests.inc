// 功能：直接检查预览分层窗口使用的预乘位图，以及移动时的绘制请求。
// 测试在 UI 线程执行，位图不显示到桌面，DC 和工厂随用例释放。
#include "support/test_harness.h"
#include "window/drop_outline.h"
#include "ui/window.h"
#include "workspace/shared/workspace_rail.h"

TEST_CASE(DropOutlineHasPartialCoverage) {
  Microsoft::WRL::ComPtr<ID2D1Factory> factory;
  CHECK(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,factory.GetAddressOf())));
  for (int dpi : {96,120,144,168,192}) {
    const int w=MulDiv(156,dpi,96), h=MulDiv(108,dpi,96);
    const float radius=dw::ui::kWidgetCornerRadius*dpi/96.f;
    dw::window::DropOutlineBitmap bitmap;
    CHECK(bitmap.Render(factory.Get(),w,h,radius,2.f*dpi/96.f));
    auto pixel=[&](int x,int y){return bitmap.pixels()[y*w+x];};
    CHECK_EQ(pixel(w/2,h/2),0u);
    CHECK_EQ(pixel(w/2,0),0xffffffffu);
    CHECK_EQ(pixel(w/2,MulDiv(2,dpi,96)),0u);
    for (bool right : {false,true}) for (bool bottom : {false,true}) {
      auto corner=[&](int x,int y){return pixel(right?w-1-x:x,bottom?h-1-y:y);};
      CHECK_EQ(corner(0,0),0u);
      bool outer=false,inner=false;
      for(int y=0;y<int(radius);++y) {
        bool opaque=false;
        for(int x=0;x<int(radius);++x) {
          DWORD p=corner(x,y), a=p>>24;
          CHECK_EQ(p,0x01010101u*a);
          if(a==255) opaque=true;
          if(a && a<255) {
            if(opaque) inner=true;
            else outer=true;
          }
        }
      }
      CHECK(outer);
      CHECK(inner);
    }
  }
}

// 同一批位移只需要最后一个坐标。静态内容跨越原 250 ms 周期仍复用，真实内容、
// DPI 和退出移动循环均触发重画。用窗口自己的回调记录壁纸采样位置，不读取桌面像素。
TEST_CASE(MoveCoalescesFramesAndRestoresContent) {
  struct Probe final : dw::ui::Window {
    int paints=0, backgrounds=0;
    POINT origin{};
    void OnPaint(dw::ui::Canvas& canvas) override {
      ++paints;
      // 壁纸只供侧栏取样，空白内容不再触发背景绘制。
      dw::app::PaintRail(canvas,{8,8,132,230},false);
    }
  };
  const auto hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
  struct Scope {
    bool owns;
    decltype(dw::ui::Window::wallpaper) saved;
    ~Scope(){dw::ui::Window::wallpaper=saved;if(owns)CoUninitialize();}
  } scope{SUCCEEDED(hr),dw::ui::Window::wallpaper};
  dw::gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  Probe view;
  Probe::Options options;
  options.class_name=L"DesktopWidget.MoveProbe";
  options.width_dip=options.min_width_dip=340;
  options.height_dip=options.min_height_dip=250;
  options.render_device=&device;
  options.tokens_path=test::SourceDir()/L"resources/design_tokens.json";
  Probe::wallpaper=[](ID2D1RenderTarget*,HWND hwnd,float) {
    auto* base=static_cast<dw::ui::Window*>(GetPropW(hwnd,L"DW.Workspace"));
    if(!base)return false;
    auto* probe=static_cast<Probe*>(base);
    probe->MarkWallpaperUsed();
    ++probe->backgrounds;
    probe->origin={};
    ClientToScreen(hwnd,&probe->origin);
    return true;
  };
  CHECK(view.Create(nullptr,options,&error));
  if(view.theme().high_contrast)return;
  HWND hwnd=view.hwnd();
  SendMessageW(hwnd,WM_ENTERSIZEMOVE,0,0);
  view.Invalidate();
  UpdateWindow(hwnd);
  const int initial=view.paints, frames=view.backgrounds;
  CHECK(frames>0);
  Sleep(280);
  for(int i=0;i<12;++i) SendMessageW(hwnd,WM_MOVE,0,MAKELPARAM(i,-i));
  UpdateWindow(hwnd);
  CHECK_EQ(view.backgrounds,frames+1);
  CHECK_EQ(view.paints,initial);
  view.Invalidate();
  UpdateWindow(hwnd);
  CHECK_EQ(view.paints,initial+1);
  SendMessageW(hwnd,WM_DPICHANGED,MAKELONG(144,144),0);
  UpdateWindow(hwnd);
  CHECK(view.paints>initial+1);
  const int before_rebuild=view.paints;
  CHECK(device.Rebuild(&error));
  InvalidateRect(hwnd,nullptr,FALSE);
  UpdateWindow(hwnd);
  CHECK(view.paints>before_rebuild);
  const int cached=view.paints;
  RECT bounds{};
  CHECK(GetWindowRect(hwnd,&bounds));
  CHECK(SetWindowPos(hwnd,nullptr,bounds.left+7,bounds.top+5,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE));
  SendMessageW(hwnd,WM_EXITSIZEMOVE,0,0);
  UpdateWindow(hwnd);
  POINT origin{};
  CHECK(ClientToScreen(hwnd,&origin));
  CHECK_EQ(view.origin.x,origin.x);
  CHECK_EQ(view.origin.y,origin.y);
  CHECK(view.paints>cached);
}
