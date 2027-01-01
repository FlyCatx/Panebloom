#pragma once
#include "ui/canvas.h"

namespace dw::ui {
// A display and three columns of keys. Draw in DIP so the toolbar and library
// do not depend on symbol fonts installed by the operating system.
inline void DrawCalculatorIcon(Canvas& c,RectF box,Color ink) {
  const auto mid=box.Center();
  const float x=mid.x,y=mid.y,s=std::min(box.Width(),box.Height())/32;
  c.StrokeRoundRect({x-7*s,y-10*s,x+7*s,y+10*s},3*s,ink,1.6f*s);
  c.FillRoundRect({x-5*s,y-8*s,x+5*s,y-3*s},s,ink);
  for(int i=-1;i<=1;++i)for(int j=0;j<3;++j)
    c.FillCircle(x+4*i*s,y+(j*3.7f-.4f)*s,1.32f*s,ink);
}

inline void DrawBackspace(Canvas& c,RectF box,Color ink) {
  auto mid=box.Center();
  const float s=std::min(1.f,std::min(box.Width(),box.Height())/54);
  auto line=[&](float x,float y,float xx,float yy) {
    c.DrawLine(mid.x+s*x,mid.y+s*y,mid.x+s*xx,mid.y+s*yy,ink,2*s);
    c.FillCircle(mid.x+s*x,mid.y+s*y,s,ink);
    c.FillCircle(mid.x+s*xx,mid.y+s*yy,s,ink);
  };
  line(-12,0,-4,-9);line(-4,-9,10,-9);line(10,-9,10,9);
  line(10,9,-4,9);line(-4,9,-12,0);
  line(-1,-3.5f,6,3.5f);line(-1,3.5f,6,-3.5f);
}
}
