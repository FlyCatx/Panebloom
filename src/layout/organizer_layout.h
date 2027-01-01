// 收纳网格的几何计算。坐标均相对客户区，以 DIP 表示。
#pragma once
#include "layout/grid.h"
#include <algorithm>
#include <cmath>
namespace dw::organizer {
struct LayoutFrame {
  double width, height, top, icon;
  int columns, rows, first, max_scroll;
  layout::RectD Cell(int slot) const {
    const double w=width/columns, h=(height-top)/rows;
    return {w*(slot%columns),top+h*(slot/columns),w,h};
  }
  // 预留格间空隙供整框移动，标题和图标分别处理双击。
  int Hit(double x,double y) const {
    if(x<0 || y<0 || x>=width || y>=height)return -1;
    if(y<top)return -2;
    const double col=x*columns/width;
    if(std::abs(col-std::floor(col)-.5)>.41)return -1;
    return first+int((y-top)*rows/(height-top))*columns+int(col);
  }
  layout::RectD Image(int slot) const {
    auto c=Cell(slot);
    return {c.x+(c.width-icon)/2,c.y+(c.height-icon-19)/2,icon,icon};
  }
};
inline LayoutFrame BuildLayout(double width,double height,int columns,int rows,
                               int scroll,int count,double icon){
  int limit=std::max(0,(count+columns-1)/columns-rows);
  return {width,height,rows>1?28.:0.,icon,columns,rows,
          std::clamp(scroll,0,limit)*columns,limit};
}
// 使用与窗口一致的缓出进度，避免将尚未到达的行数套在中间帧高度上。
inline layout::RectD InterpolateRect(layout::RectD from, layout::RectD to, double eased) {
  auto at=[eased](double a,double b){return std::lerp(a,b,eased);};
  return {at(from.x,to.x),at(from.y,to.y),at(from.width,to.width),at(from.height,to.height)};
}
}
