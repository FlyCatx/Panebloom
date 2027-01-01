#pragma once
// 工作区通用侧栏、胶囊工具组与图标。只借用画布，不保留窗口状态。
#include <d2d1_1.h>
#include "ui/canvas.h"
#include "ui/workspace_tokens.h"

namespace dw::app {
inline void PaintRail(ui::Canvas& canvas, ui::RectF rail, const ui::WorkspaceTokens::Palette& ws) {
  if (rail.Width()<=0) return;
  rail.top=rail.left;
  const float radius=std::min(16.f,rail.Width()*.5f);
  const bool light=ws.rail_top.r>.5f;
  const auto middle=light ? ui::Color{.965f,.976f,.982f,1} : ui::Color{.12f,.15f,.17f,1};
  for (int i=4;i>=1;--i) {
    auto shade=rail;
    shade.right+=i*2.f;
    canvas.FillRoundRect(shade,radius,{0,0,0,.012f});
  }
  const auto glass=light?ui::Color{.98f,.99f,1,.76f}:ui::Color{.065f,.078f,.10f,.78f};
  Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc;
  if (canvas.deferred_rail && SUCCEEDED(canvas.target()->QueryInterface(IID_PPV_ARGS(&dc)))) {
    // 在移动前景位图内替换页面已画的实色底板，让下层壁纸透过侧栏，保留外部裁剪。
    const auto previous=dc->GetPrimitiveBlend();
    dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
    canvas.FillRoundRect(rail,radius,glass);
    dc->SetPrimitiveBlend(previous);
    *canvas.deferred_rail={rail,radius};
  } else {
    canvas.PushRoundClip(rail,radius);
    if (canvas.draw_wallpaper && canvas.draw_wallpaper(canvas.target(),canvas.window,canvas.window_dpi)) {
      canvas.FillRect(rail,glass);
    } else for (int i=0;i<48;++i) {
      const float f=(i+.5f)/48;
      const auto tint=f<.5f?ui::Mix(ws.rail_top,middle,f*2):ui::Mix(middle,ws.rail_bottom,2*f-1);
      canvas.FillRect({rail.left,rail.top+rail.Height()*i/48,rail.right,
                       rail.top+rail.Height()*(i+1)/48+1},tint);
    }
    canvas.PopRoundClip();
  }
  canvas.StrokeRoundRect(rail,radius,light?ui::Color{0,0,0,.09f}:ui::Color{1,1,1,.13f},1);
}
inline void PaintRail(ui::Canvas& canvas,ui::RectF rail,bool dark) {
  static const auto ws=ui::WorkspaceTokens::Defaults();
  PaintRail(canvas,rail,ui::WorkspacePalette(ws,dark));
}
inline void ToolSurface(ui::Canvas& c,ui::RectF r,bool dark) {
  if (r.Width()<=0 || r.Height()<=0) return;
  auto shadow=r; shadow.top+=2; shadow.bottom+=3;
  c.FillRoundRect(shadow,r.Height()/2,{0,0,0,dark?.11f:.035f});
  c.FillRoundRect(r,r.Height()/2,dark?ui::Color{.19f,.2f,.21f,1}:ui::Color{1,1,1,1});
  c.StrokeRoundRect(r,r.Height()/2,dark?ui::Color{1,1,1,.09f}:ui::Color{0,0,0,.05f},1);
}
inline void ToolIcon(ui::Canvas& c,ui::RectF r,wchar_t ch,ui::Color ink,float size=17) {
  ui::TextStyle s;
  s.family="Segoe MDL2 Assets"; s.size=size; s.align=ui::TextAlign::kCenter;
  c.DrawText(std::wstring(1,ch),r,s,ink);
}
inline void CloseButton(ui::Canvas& canvas, ui::RectF box, ui::Color background, ui::Color ink) {
  const float radius = std::min(box.Width(), box.Height()) / 2;
  canvas.FillCircle((box.left + box.right) / 2, (box.top + box.bottom) / 2, radius, background);
  canvas.DrawCloseMark(box.Inset(radius * .22f), ink, 1.55f);
}
inline void SidebarIcon(ui::Canvas& c,ui::RectF box,ui::Color ink) {
  const float x=(box.left+box.right)/2,y=(box.top+box.bottom)/2;
  c.StrokeRoundRect({x-9,y-7,x+9,y+7},3,ink,1.25f);
  c.DrawLine(x-2,y-7,x-2,y+7,ink,1);
  for(int i=-1;i<=1;++i) c.FillCircle(x-5.5f,y+3.f*i,.8f,ink);
}
// 原生单行编辑框在没有 v6 公共控件时也显示占位文字。
inline void EditHint(HWND field,const wchar_t* hint,HDC target) {
  if(!hint || !*hint || GetWindowTextLengthW(field)) return;
  HDC dc=target?target:GetDC(field);
  if(!dc) return;
  int saved=SaveDC(dc);
  RECT r{};GetClientRect(field,&r);r.left+=2;
  SelectObject(dc,reinterpret_cast<HFONT>(SendMessageW(field,WM_GETFONT,0,0)));
  SetBkMode(dc,TRANSPARENT);
  SetTextColor(dc,RGB(139,139,145));
  DrawTextW(dc,hint,-1,&r,DT_LEFT|DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX);
  RestoreDC(dc,saved);
  if(!target) ReleaseDC(field,dc);
}
}  // namespace dw::app
