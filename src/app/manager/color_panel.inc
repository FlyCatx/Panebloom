// 管理中心文字色面板。预览颜色随交互变化，确认后才写入当前草稿。
namespace {
ui::Color HueColor(float h,float s,float v){
  auto channel=[=](float offset){
    float t=std::abs(std::fmod(h*6+offset,6.f)-3.f)-1.f;
    return v*(1-s+s*std::clamp(t,0.f,1.f));
  };
  return {channel(0),channel(4),channel(2),1};
}
constexpr int quickColors[]={2,6,10,13,16,20,25,27,3,37,42,47,35,33,31};
ui::Color ColorField(int tab,float x,float y,float level){
  if(tab==0){
    const float dx=2*x-1,dy=2*y-1;
    float distance=std::sqrt(dx*dx+dy*dy);
    if(distance>1)return {0,0,0,0};
    return HueColor(.5f+std::atan2(dy,dx)/6.2831853f,distance,level);
  }
  return HueColor(y,std::min(1.f,2*x),level*std::min(1.f,2-2*x));
}
}
void ManagementWindow::PaintColors(ui::Canvas& canvas){
  const auto& pal=theme().palette;
  const float l=std::max(4.f,std::min(popup_.anchor.right,body_rect().right-8)-328);
  const float height=color_quick_?128.f:355.f;
  const float t=std::max(body_rect().top+4,std::min(popup_.anchor.bottom+4,body_rect().bottom-height-8));
  popup_rect_={l,t,l+328,t+height};
  auto box=[=](float x,float y,float w,float h){return RectF{l+x,t+y,l+x+w,t+y+h};};
  canvas.FillRoundRect(popup_rect_,16,pal.card);
  ui::DrawPopupEdge(canvas, popup_rect_, 16, pal.card, theme().high_contrast, pal.border, true);
  auto style=ui::BodyStyle(tokens());style.size=12;style.align=ui::TextAlign::kCenter;
  auto button=[&](float x,float y,float w,const std::wstring& text,bool active=false){
    auto r=box(x,y,w,26);
    canvas.FillRoundRect(r,8,active?pal.accent:pal.control);
    canvas.DrawText(text,r,style,active?ui::Color{1,1,1,1}:pal.text);
  };
  if(color_quick_){
    for(int i=0;i<16;++i){
      float x=l+31+38*(i%8),y=t+25+36*(i/8);
      if(i==15){
        for(int j=0;j<48;++j){
          float a=j*6.2831853f/48;
          canvas.FillCircle(x+9*std::cos(a),y+9*std::sin(a),4,HueColor(j/48.f,.84f,1));
        }
      }else{
        ui::Color tone{};
        ui::ParseColor(popup_.entries[quickColors[i]].value,&tone);
        canvas.FillCircle(x,y,12,tone);
        if(std::abs(tone.r-picked_.r)+std::abs(tone.g-picked_.g)+std::abs(tone.b-picked_.b)<.01f)
          canvas.StrokeRoundRect({x-15,y-15,x+15,y+15},15,pal.text,1.6f);
      }
    }
    button(12,89,146,i18n::TW(i18n::S::kUiDefaultValue));
    button(170,89,146,i18n::TW(i18n::S::kPickerMoreColors));
    return;
  }
  const wchar_t* tabs[]={i18n::TW(i18n::S::kPickerWheel),L"RGB",L"Windows",i18n::TW(i18n::S::kPickerSpectrum),i18n::TW(i18n::S::kPickerPencils)};
  for(int i=0;i<5;++i)button(10+62.f*i,10,60,tabs[i],color_tab_==i);
  if(color_tab_==2 || color_tab_==4){
    for(int i=0;i<48;++i){
      int row=i/8,col=i%8;
      ui::Color tone{};
      if(color_tab_==2)ui::ParseColor(popup_.entries[4+i].value,&tone);
      else tone=HueColor(col/8.f,.92f-.11f*row,.42f+.115f*row);
      const float x=l+31+38*col,y=t+56+25*row;
      if(color_tab_==2)canvas.FillCircle(x,y,10,tone);
      else {
        canvas.FillRoundRect({x-10,y-4,x+10,y+11},2,tone);
        for(int j=0;j<9;++j)canvas.DrawLine(x-j,y-12+j,x+j,y-12+j,tone,1.2f);
      }
      if(std::abs(tone.r-picked_.r)+std::abs(tone.g-picked_.g)+std::abs(tone.b-picked_.b)<.01f)
        canvas.StrokeRoundRect({x-12,y-12,x+12,y+12},12,pal.text,1.4f);
    }
  }else if(color_tab_==1){
    float channels[]={picked_.r,picked_.g,picked_.b};
    for(int i=0;i<3;++i){
      const float y=62.f+i*45;
      canvas.DrawText(std::wstring(1,L"RGB"[i]),box(9,y-12,25,24),style,pal.text);
      for(int j=0;j<112;++j){
        auto tone=picked_;tone.a=1;
        (i==0?tone.r:i==1?tone.g:tone.b)=j/111.f;
        canvas.FillRect(box(40+2.f*j,y-4,2,8),tone);
      }
      canvas.FillCircle(l+40+224*channels[i],t+y,6,pal.text);
      canvas.DrawText(std::to_wstring(std::lround(channels[i]*255)),box(269,y-12,45,24),style,pal.text);
    }
  }else{
    // 色轮与光谱只生成一次；使用当前绘图目标上传并叠加亮度遮罩。
    static const auto fields=[]{
      std::array<std::vector<uint32_t>,2> images;
      for(int i=0;i<2;++i)for(int y=0;y<144;++y)for(int x=0;x<300;++x){
        const auto c=ColorField(i?3:0,i?x/299.f:(x-78)/143.f,y/143.f,1);
        images[i].push_back(c.a?0xff000000u|(uint32_t(c.r*255)<<16)|(uint32_t(c.g*255)<<8)|uint32_t(c.b*255):0);
      }
      return images;
    }();
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    auto props=D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
    if(SUCCEEDED(canvas.target()->CreateBitmap(D2D1::SizeU(300,144),fields[color_tab_==0?0:1].data(),1200,props,&bitmap)))
      canvas.target()->DrawBitmap(bitmap.Get(),D2D1::RectF(l+14,t+45,l+314,t+189));
    if(color_tab_==0)canvas.FillCircle(l+164,t+117,72,{0,0,0,1-color_level_});
    else canvas.FillRect(box(14,45,300,144),{0,0,0,1-color_level_});
    // 从当前色反算定位点，跨工具切换时保留亮度和透明度。
    const float hi=std::max({picked_.r,picked_.g,picked_.b}),lo=std::min({picked_.r,picked_.g,picked_.b});
    const float delta=hi-lo,sat=hi?delta/hi:0;
    float hue=delta==0?0:hi==picked_.r?(picked_.g-picked_.b)/delta:
      hi==picked_.g?2+(picked_.b-picked_.r)/delta:4+(picked_.r-picked_.g)/delta;
    hue=std::fmod(hue/6+1,1.f);
    float angle=(hue-.5f)*6.2831853f;
    float x=l+(color_tab_==0?164+72*sat*std::cos(angle):14+150*sat);
    float y=t+(color_tab_==0?117+72*sat*std::sin(angle):45+144*hue);
    canvas.StrokeRoundRect({x-6,y-6,x+6,y+6},6,{0,0,0,.55f},3);
    canvas.StrokeRoundRect({x-6,y-6,x+6,y+6},6,{1,1,1,1},1.5f);
  }
  for(int i=0;i<2;++i){
    float y=211.f+27*i,f=i?picked_.a:color_level_;
    canvas.DrawText(i?(i18n::TW(i18n::S::kPickerOpacity)):(i18n::TW(i18n::S::kPickerValue)),box(8,y-12,62,24),style,pal.text);
    canvas.FillRoundRect(box(77,y-3,180,6),3,pal.control);
    canvas.FillRoundRect(box(77,y-3,180*f,6),3,pal.accent);
    canvas.FillCircle(l+77+180*f,t+y,6,pal.text);
    canvas.DrawText(std::to_wstring(std::lround(100*f))+L"%",box(264,y-12,54,24),style,pal.text);
  }
  canvas.FillRoundRect(box(14,260,35,28),6,picked_);
  canvas.DrawText(Utf8ToUtf16(ui::FormatColor(picked_)),box(52,260,100,28),style,pal.text);
  for(size_t j=0;j<recent_colors_.size();++j) canvas.FillCircle(l+165+float(j)*25,t+274,10,recent_colors_[j]);
  button(12,308,65,i18n::TW(i18n::S::kAccentSystem));button(82,308,65,i18n::TW(i18n::S::kPickerPick));
  button(152,308,76,i18n::TW(i18n::S::kPickerHex));button(233,308,82,i18n::TW(i18n::S::kCommonOk),true);
}
void ManagementWindow::PickColorAt(float x,float y,bool drag){
  x-=popup_rect_.left;y-=popup_rect_.top;
  if(color_quick_ && !drag){
    if(y>=82 && x<164){SelectPopupValue("");return;}
    const int index=std::clamp(int((x-12)/38),0,7)+(y>=43?8:0);
    if(y>=82 || index==15){color_quick_=false;Invalidate();return;}
    ui::Color tone{};
    if(ui::ParseColor(popup_.entries[quickColors[index]].value,&tone)){
      tone.a=picked_.a;SelectPopupValue(ui::FormatColor(tone));
    }
    return;
  }
  auto update=[this](ui::Color c){c.a=picked_.a;picked_=c;color_level_=std::max({c.r,c.g,c.b});};
  if(!drag){
    if(y<=39){
      color_tab_=std::clamp(int((x-10)/62),0,4);

      Invalidate();return;
    }
    if(y>=304){
      if(x<80)SelectPopupValue("");
      else if(x<150){
        dropper_.Show(GetModuleHandleW(nullptr),hwnd(),[this](uint32_t rgb){
          if(popup_.owner!=kTextColorEdit)return;
          picked_={float((rgb>>16)&255)/255,float((rgb>>8)&255)/255,float(rgb&255)/255,picked_.a};
          color_level_=std::max({picked_.r,picked_.g,picked_.b});Invalidate();
        });
      }else if(x<231)SelectPopupValue("custom");
      else{
        recent_colors_.insert(recent_colors_.begin(),picked_);
        if(recent_colors_.size()>6)recent_colors_.pop_back();
        SelectPopupValue(ui::FormatColor(picked_));
      }
      return;
    }
    if(y>=256){
      if(x>=152 && size_t((x-152)/25)<recent_colors_.size())picked_=recent_colors_[size_t((x-152)/25)];
      color_level_=std::max({picked_.r,picked_.g,picked_.b});
      Invalidate();return;
    }
    color_drag_=y>=225?3:y>=196?2:1;
    SetCapture(hwnd());
  }
  if(color_drag_==3)picked_.a=std::clamp((x-77)/180,0.f,1.f);
  else if(color_drag_==2){
    const float v=std::clamp((x-77)/180,0.f,1.f),peak=std::max({picked_.r,picked_.g,picked_.b});
    if(peak>0){picked_.r*=v/peak;picked_.g*=v/peak;picked_.b*=v/peak;}
    else picked_.r=picked_.g=picked_.b=v;
    color_level_=v;
  }else if(color_tab_==2 || color_tab_==4){
    int col=std::clamp(int((x-12)/38),0,7),row=std::clamp(int((y-44)/25),0,5);
    ui::Color c{};
    if(color_tab_==2)ui::ParseColor(popup_.entries[4+row*8+col].value,&c);
    else c=HueColor(col/8.f,.92f-.11f*row,.42f+.115f*row);
    update(c);
  }else if(color_tab_==1){
    auto c=picked_;int ch=std::clamp(int((y-40)/45),0,2);
    (ch==0?c.r:ch==1?c.g:c.b)=std::clamp((x-40)/224,0.f,1.f);
    update(c);
  }else{
    if(color_level_==0)color_level_=1;
    auto c=ColorField(color_tab_,color_tab_==0?(x-92)/144:std::clamp((x-14)/300,0.f,1.f),
      std::clamp((y-45)/144,0.f,1.f),color_level_);
    if(c.a){c.a=picked_.a;picked_=c;}
  }
  Invalidate();
}
