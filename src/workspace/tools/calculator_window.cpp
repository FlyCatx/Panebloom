#include "i18n/localization.h"
#include "workspace/tools/calculator_window.h"
#include "ui/menu.h"
#include "ui/calculator_icon.h"
#include "workspace/shared/workspace_rail.h"
#include "workspace/shared/input_dialog.h"
#include "common/strings.h"

namespace dw::app {
LRESULT CalculatorWindow::OnMessage(UINT msg,WPARAM id,LPARAM){
  if(msg==WM_TIMER && id==15015){
    float t=std::min(1.f,float(GetTickCount64()-started_)/200.f);
    reveal_=from_+((history_?1.f:0.f)-from_)*t*t*(3-2*t);
    if(t>=1){KillTimer(hwnd(),id);started_=0;if(!history_) Fit();}
    Invalidate();
  }
  return 0;
}
void CalculatorWindow::Fit() {
  if(IsZoomed(hwnd()))return;
  RECT rect{};GetWindowRect(hwnd(),&rect);
  MONITORINFO mi{};mi.cbSize=sizeof(mi);
  if(!GetMonitorInfoW(MonitorFromWindow(hwnd(),MONITOR_DEFAULTTONEAREST),&mi))return;
  auto area=mi.rcWork;
  int dpi=int(GetDpiForWindow(hwnd()));
  int width=model.mode==2?660:model.mode==1?890:322;
  int height=model.mode==2?700:model.rpn?670:model.convert?608:550;
  LONG w=std::min(area.right-area.left,LONG(MulDiv(width+(history_?304:0),dpi,96)));
  LONG h=std::min(area.bottom-area.top,LONG(MulDiv(height,dpi,96)));
  SetWindowPos(hwnd(),nullptr,std::clamp(rect.left,area.left,area.right-w),
    std::clamp(rect.top,area.top,area.bottom-h),w,h,SWP_NOACTIVATE|SWP_NOZORDER);
}
bool CalculatorWindow::HeaderControl(float x,float y)const {
  for(auto& k:keys_)if(k.rect.Contains(x,y))return true;
  return false;
}
void CalculatorWindow::OnPaint(ui::Canvas& c) {
  auto& m=model;
  const auto& p=theme().palette;
  float w=body_rect().right,h=body_rect().bottom;
  keys_.clear();
  ui::Color orange{1,.58f,0,1},white{1,1,1,1};
  auto text=[&](std::string s,ui::RectF b,float size,ui::Color ink,ui::TextAlign align=ui::TextAlign::kRight) {
    ui::TextStyle style;style.size=size;style.weight=500;style.align=align;
    c.DrawTextUtf8(s,b,style,ink);
  };
  auto key=[&](std::string code,std::string title,ui::RectF b,int tone=0,float size=14) {
    if(code=="menu"||code=="history"||code=="clear") {
      const auto center=b.Center();
      const float x=center.x,y=center.y;
      if(code=="menu"||!history_||hot_==code) {
        c.FillCircle(x,y,19,ui::Mix(p.window,p.text,.12f));
        c.FillCircle(x,y,18,hot_==code?ui::Mix(p.window,p.text,.16f):ui::Mix(p.window,{0,0,0,1},.15f));
      }
      if(code=="menu")ui::DrawCalculatorIcon(c,{x-14,y-14,x+14,y+14},p.text);
      else if(code=="history")SidebarIcon(c,b,p.text);
      else {
        c.StrokeRoundRect({x-6,y-5,x+6,y+8},2,p.text,1.4f);
        c.DrawLine(x-8,y-7,x+8,y-7,p.text,1.5f);
        c.DrawLine(x-3,y-9,x+3,y-9,p.text,1.5f);
        for(int i=-1;i<=1;++i)c.DrawLine(x+3*i,y-3,x+3*i,y+5,p.text,1);
      }
      keys_.push_back({b,code});return;
    }
    auto fill=tone==3?orange:ui::WithAlpha(p.text,tone==2?.35f:tone==1?.17f:.075f);
    if(hot_==code&&!code.empty())fill=ui::Mix(fill,p.text,.16f);
    float radius=std::min(b.Height(),b.Width())*.5f;
    if(b.top>=100 && !code.starts_with("mode") && b.Width()>=b.Height()-4) {
      // The key caps have semicircular ends even when the window is wide.
      auto cap=[&](float rad,ui::Color color) {
        const auto pt=b.Center();
        const float a=std::min(pt.x,b.left+radius),z=std::max(pt.x,b.right-radius);
        c.FillCircle(a,pt.y,rad,color);
        if(z>a) {
          c.FillCircle(z,pt.y,rad,color);
          c.FillRect({a,pt.y-rad,z,pt.y+rad},color);
        }
      };
      cap(radius,ui::Mix(p.window,p.text,.24f));
      cap(radius-1,ui::WithAlpha(ui::Mix(p.window,fill,fill.a),1));
    } else {
      c.FillRoundRect(b,radius,fill);
      c.StrokeRoundRect(b,radius,ui::WithAlpha(p.text,.115f),1);
    }
    if(code=="BS")ui::DrawBackspace(c,b,p.text);
    else text(title,b,size,code.empty()?ui::WithAlpha(p.text,.3f):tone==3?white:p.text,ui::TextAlign::kCenter);
    if(!code.empty())keys_.push_back({b,code});
  };
  const bool prog=m.mode==2,sci=m.mode==1;
  const float side=(history_||started_)&&w>=(sci?810:530)?std::min(304.f,w-(sci?575.f:285.f)):0.f;
  float l=side+12,r=w-12,span=r-l;
  if(!prog && !m.rpn && !history_)key("history","",{104,6,146,46});
  key("menu","",{w-55,6,w-13,46});
  float top=std::min(h*.45f,prog?254.f:m.rpn?254.f:m.convert?208.f:172.f);
  float bottom=top-7;
  if(prog) {
    if(binary_) {
      float bw=span/32;
      auto n=calc::Integer(m.entry,m.base);
      for(int i=0;i<64;++i) {
        float x=l+(i%32)*bw,y=bottom-54+(i/32)*26;
        bool one=(n>>(63-i))&1;
        ui::RectF b{x,y,x+bw,y+24};
        text(one?"1":"0",b,std::min(14.f,bw),one?orange:p.secondary,ui::TextAlign::kCenter);
        keys_.push_back({b,"bit"+std::to_string(63-i)});
        if(i%4==3)c.DrawLine(x+bw,y+5,x+bw,y+19,ui::WithAlpha(p.text,.18f),1);
      }
      bottom-=56;
    }
    float cell=span/5;
    for(int i=0;i<5;++i) {
      int base=i==2?8:i==3?10:16;
      std::string name=i==0?(unicode_?"Unicode":"ASCII"):i==1?"binary":std::to_string(base)+"进制";
      const char* titles[]={name.c_str(),i18n::T(i18n::S::kCalcBinary),i18n::T(i18n::S::kCalcOctal),i18n::T(i18n::S::kCalcDecimal),i18n::T(i18n::S::kCalcHex)};
      key(name,titles[i],{l+i*cell,bottom-30,l+(i+1)*cell-3,bottom},
        (i==1&&binary_)||(i>=2&&m.base==base)?3:0,12);
    }
    bottom-=34;
    auto v=calc::Integer(m.entry,m.base);
    m.last=m.pending.empty()?(v>=32 && v<=(unicode_?65535u:126u) && !(v>=0xd800&&v<=0xdfff)?
        Utf16ToUtf8(std::wstring(1,wchar_t(v))):"—"):calc::Digits(m.left,m.base)+" "+m.pending;
  } else if(m.rpn) {
    const char* labels[]={"x↔y","R↓","R↑","drop"};
    for(int i=0;i<4;++i)key(labels[i],labels[i],{l+span*i/4,bottom-30,l+span*(i+1)/4-4,bottom});
    bottom-=34;
    float pitch=(bottom-92)/3;
    for(int i=0;i<int(m.stack.size());++i) {
      float y=bottom-40-i*pitch;
      text(calc::Number(m.stack[m.stack.size()-1-i]),{l,y-pitch,r,y},16,p.secondary);
      c.DrawLine(l,y,r,y,ui::WithAlpha(p.text,.15f),1);
    }
  } else if(m.convert) {
    const char* units[]={"°C → °F","m → ft","kg → lb","km → mi"};
    const char* reversed[]={"°F → °C","ft → m","lb → kg","mi → km"};
    key("units",m.reverse?reversed[m.unit]:units[m.unit],{l,bottom-34,l+94,bottom});
    key("swap","⇅",{l+98,bottom-34,l+132,bottom});
    std::string result="—";
    try {result=calc::Number(calc::Convert(m.value(),m.unit,m.reverse));}catch(const std::domain_error&){}
    text(result,{l+134,bottom-39,r,bottom},20,p.secondary);bottom-=41;
  }
  if(!m.rpn||!m.error.empty())text(m.error.empty()?m.last:i18n::T(i18n::S::kCalcInvalidInputOrOperation),{l,std::max(42.f,bottom-79),r,bottom-45},15,m.error.empty()?p.secondary:orange);
  const auto shown=m.entry.size()>30?"…"+m.entry.substr(m.entry.size()-29):m.entry;
  text(shown,{l,bottom-48,r,bottom},std::clamp(span/(.64f*float(shown.size())),13.f,38.f),p.text);
  keys_.push_back({{l,bottom-48,r,bottom},"copy"});
  const char* basic[]={"BS","AC","%","/","7","8","9","*","4","5","6","-","1","2","3","+","±","0",".","="};
  const char* extra[]={"(",")","mc","m+","m-","mr","2nd","x²","x³","^","eˣ","10ˣ",
    "1/x","√","∛","|x|","ln","log","x!",m.second?"asin":"sin",m.second?"acos":"cos",m.second?"atan":"tan","e","EE",
    "Rand","sinh","cosh","tanh","π",m.rad?"Rad":"Deg"};
  const char* bits[]={"BS","RoL","RoR","D","E","F","AC","AND","OR","XOR","A","B","C","/",
    "NOR","<<",">>","7","8","9","*","NOT","flip8","flip16","4","5","6","-",
    "NEG","mod","MSB","1","2","3","+","SHL","SHR","LSB","FF","0","00","="};
  int cols=prog?7:sci?10:4,rows=prog?6:5;
  float dx=(span+7)/cols,dy=(h-top-5)/rows;
  for(int i=0;i<rows;++i)for(int j=0;j<cols;++j) {
    int col=j-(cols-4);
    std::string code=prog?bits[7*i+j]:col<0?extra[6*i+j]:basic[i*4+col];
    std::string title=code=="BS"?"⌫":code=="*"?"×":code=="/"?"÷":code=="-"?"−":code=="^"?"xʸ":code=="="&&m.rpn?"enter":code;
    bool disabled=(prog&&((code=="8"||code=="9")&&m.base==8))||
      (prog&&m.base!=16&&((code.size()==1&&code[0]>='A'&&code[0]<='F')||code=="FF"))||
      (m.rpn&&(code=="("||code==")"||code=="EE"));
    float x=l+j*dx,y=top+i*dy;
    int tone=(col==3&&code!="AC")||(code=="2nd"&&m.second)?3:(!i&&col>=0&&!prog)||code=="AC"?2:col<0?0:1;
    float size=std::min({col<0||title=="enter"?19.f:28.f,dy*.46f,dx*(title.size()>3?.23f:.39f)});
    key(disabled?"":code,title,{x,y,x+dx-7,y+dy-7},tone,size);
  }
  if(history_ || started_) {
    const float end=side?side-2:std::min(w-60,302.f);
    if(!side)keys_.clear();
    const ui::RectF rail{9,9,end,h-9};
    const float progress=started_?reveal_:1.f;
    auto bounds=rail;
    bounds.right=rail.left+std::max(1.f,rail.Width()*progress);
    c.PushRoundClip(bounds,std::min(16.f,bounds.Width()/2));
    PaintRail(c,bounds,theme().dark);
    key("history","",{end-44,7,end-4,45});
    if(m.history.empty()) {
      const float cx=rail.Center().x,cy=rail.Center().y+4;
      auto ink=ui::WithAlpha(p.text,.58f);
      Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> stroke;
      if(SUCCEEDED(c.target()->CreateSolidColorBrush(ink.ToD2D(),&stroke)))
        c.target()->DrawEllipse(D2D1::Ellipse({cx,cy},16,16),stroke.Get(),2.5f);
      c.DrawLine(cx,cy-10,cx,cy,ink,2.3f);
      c.DrawLine(cx-9,cy,cx+1,cy,ink,2.3f);
      text(i18n::T(i18n::S::kCalcNoHistory),{12,cy+20,end-3,cy+57},19,ink,ui::TextAlign::kCenter);
    } else {
      key("clear","",{end-88,7,end-48,45});
      text(i18n::T(i18n::S::kCalcCurrentCalculation),{22,57,end-16,86},13,p.secondary,ui::TextAlign::kLeft);
      c.DrawLine(10,87,end-1,87,ui::WithAlpha(p.text,.13f),1);
    }
    float y=98;
    for(int i=offset_;i<int(m.history.size())&&y+60<h-10;++i,y+=68) {
      auto& item=m.history[i];
      c.FillRoundRect({19,y,end-10,y+62},10,ui::WithAlpha(p.text,.105f));
      text(item.first,{27,y+5,end-17,y+31},13,p.secondary,ui::TextAlign::kLeft);
      text(item.second,{27,y+25,end-17,y+57},17,p.text,ui::TextAlign::kLeft);
      keys_.push_back({{19,y,end-10,y+62},"use"+std::to_string(i)});
    }
    c.PopRoundClip();
  }
  if(menu_) {
    keys_.clear();keys_.push_back({{w-55,6,w-13,46},"menu"});c.FillRoundRect({w-191,46,w-10,251},18,p.window);
    ui::DrawPopupEdge(c,{w-191,46,w-10,251},18,p.window,theme().high_contrast,p.border);
    const char* items[]={i18n::T(i18n::S::kCalcBasic),i18n::T(i18n::S::kCalcScientific),i18n::T(i18n::S::kCalcProgrammer),i18n::T(i18n::S::kCalcConvert),i18n::T(i18n::S::kCalcRpnMode)};
    for(int i=0;i<5;++i)key("mode"+std::to_string(i),items[i],{w-184,53+39.f*i,w-17,88+39.f*i},
        i==m.mode||(i==3&&m.convert)||(i==4&&m.rpn)?3:0);
  }
}
void CalculatorWindow::Press(std::string k) {
  auto& m=model;
  if(k.starts_with("mode")) {
    int i=k.back()-'0';menu_=false;
    const auto previous=m.last;
    m.change(i<3?i:std::min(m.mode,1),i==4?!m.rpn:i<3&&m.rpn,i==3?!m.convert:i<3&&m.convert);
    if(i<2 && !m.rpn && previous.find_first_of("0123456789")!=std::string::npos)m.last=previous;
    if(m.mode==2||m.rpn){history_=false;started_=0;KillTimer(hwnd(),15015);}
    Fit();
  } else if(k=="history"){
    from_=started_?reveal_:(history_?1.f:0.f);
    history_=!history_;
    reveal_=from_;started_=GetTickCount64();
    if(history_)Fit();
    if(!SetTimer(hwnd(),15015,16,nullptr)){started_=0;Fit();}
  }
  else if(k=="menu")menu_=!menu_;
  else if(k=="clear") {
    if(ShowAlert(hwnd(),i18n::TW(i18n::S::kCalcClearTheHistoryOnThisCalculator),i18n::TW(i18n::S::kUiCalcLabel),MB_YESNO|MB_DEFBUTTON2)==IDYES){m.history.clear();offset_=0;}
  } else if(k.starts_with("use")) {
    int index=std::stoi(k.substr(3));
    if(index<int(m.history.size())){m.entry=m.history[index].second;m.last=m.history[index].first;m.fresh=true;}
  } else if(k=="units")m.unit=(m.unit+1)%4;
  else if(k=="swap")m.reverse=!m.reverse;
  else if(k=="binary")binary_=!binary_;
  else if(k=="ASCII"||k=="Unicode")unicode_=!unicode_;
  else if(k=="copy"){if(copy)copy(m.entry);}
  else {m.press(k);offset_=0;}
  Invalidate();
}
bool CalculatorWindow::OnMouseDown(float x,float y,int button) {
  if(button)return false;
  for(const auto& k:keys_)if(k.rect.Contains(x,y)){Press(k.code);return true;}
  if(menu_){menu_=false;Invalidate();return true;}
  return false;
}
void CalculatorWindow::OnMouseMove(float x,float y,bool) {
  std::string hover;
  for(auto& k:keys_)if(k.rect.Contains(x,y))hover=k.code;
  if(hover!=hot_){hot_=hover;Invalidate();}
}
void CalculatorWindow::OnMouseWheel(float,float,int delta) {
  if(history_){offset_=std::clamp(offset_+(delta<0?1:-1),0,std::max(0,int(model.history.size())-1));Invalidate();}
}
bool CalculatorWindow::OnKeyDown(UINT k,UINT,UINT) {
  const bool shift=GetKeyState(VK_SHIFT)<0;
  if(k==VK_ESCAPE){if(menu_)menu_=false;else if(history_)Press("history");else Press("AC");Invalidate();}
  else if(k=='C' && GetKeyState(VK_CONTROL)<0)Press("copy");
  else if(k==VK_BACK)Press("BS");
  else if(k==VK_RETURN||(!shift&&k==VK_OEM_PLUS))Press("=");
  else if(k==VK_ADD||k==VK_OEM_PLUS)Press("+");
  else if(k==VK_SUBTRACT||k==VK_OEM_MINUS)Press("-");
  else if(k==VK_MULTIPLY||(shift&&k=='8'))Press("*");
  else if(k==VK_DIVIDE||k==VK_OEM_2)Press("/");
  else if(k==VK_DECIMAL||k==VK_OEM_PERIOD)Press(".");
  else if(shift&&k=='5')Press("%");
  else if(shift&&(k=='9'||k=='0')&&model.mode!=2&&!model.rpn)Press(k=='9'?"(":")");
  else if(k>=VK_NUMPAD0&&k<=VK_NUMPAD9)Press(std::to_string(k-VK_NUMPAD0));
  else if((k>='0'&&k<='9')||(model.mode==2&&k>='A'&&k<='F'))Press(std::string(1,char(k)));
  else return false;
  return true;
}
}
