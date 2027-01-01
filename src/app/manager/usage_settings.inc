// 设置页与卡片使用同一个本机统计快照。按日期浏览周趋势和每小时分类。
      usage_rows_.clear();
      const auto summary=ReadUsage(usage_day_);
      const auto& pal=theme().palette;
      float x=viewport.left+15,r=viewport.right-15,y=viewport.top-scroll_[9];
      auto label=[&](const std::wstring& name,float l,float t,float width,float size,ui::Color color) {
        auto style=ui::BodyStyle(tokens());style.size=size;style.weight=600;style.ellipsis=true;
        canvas.DrawText(name,{l,t,l+width,t+size*1.65f},style,color);
      };
      DrawCard(canvas,{x-15,y,r+15,y+52});
      DrawToggleRow(canvas,21270,{x-8,y+4,r+8,y+48},WF(S::kUsageOn),L"",summary.enabled);
      y+=64;
      DrawCard(canvas,{x-15,y,r+15,y+316});
      label(WF(S::kUsageWeek),x,y+10,160,12,pal.secondary);
      label(Utf8ToUtf16(UsageTime(summary.total)),x,y+28,235,21,pal.text);
      label(Utf8ToUtf16(summary.date),r-261,y+16,112,13,pal.text);
      for(int j=0;j<3;++j) {
        float l=r-149+j*52;
        DrawActionButton(canvas,21271+j,{l,y+12,l+48,y+40},j==0?L"‹":j==1?WF(S::kUsageToday):L"›",
                         ui::ButtonKind::kSecondary,(j==0 && usage_day_==6)||(j==2 && !usage_day_));
      }
      const ui::Color shades[]={{.04f,.56f,1,1},{.05f,.76f,.8f,1},{1,.58f,.08f,1}};
      const S groups[]={S::kUsageComm,S::kUsageWork,S::kUsageOther};
      float width=r-x-40;
      for(int j=0;j<=4;++j) {
        canvas.DrawLine(x,y+72+j*16,x+width,y+72+j*16,pal.divider,1);
        canvas.DrawLine(x,y+174+j*16,x+width,y+174+j*16,pal.divider,1);
        label(std::to_wstring(24-j*6)+L"h",x+width+5,y+64+j*16,36,10,pal.secondary);
        label(std::to_wstring(60-j*15)+L"m",x+width+5,y+166+j*16,36,10,pal.secondary);
      }
      for(int j=0;j<7;++j) {
        float l=x+j*width/7,bar=64.f*summary.week[j]/86400000.f;
        if(bar>0) canvas.FillRoundRect({l,y+136-bar,l+width/12,y+136},2,j==6-usage_day_?shades[0]:pal.disabled);
        label(Utf8ToUtf16(FormatLocalDateTimeMs(NowUnixMs()-(6-j)*86400000LL,false).substr(5,5)),l,y+138,55,10,pal.secondary);
      }
      for(int j=0;j<24;++j) {
        float l=x+j*width/24,base=y+238;
        for(int k=0;k<3;++k) {
          float bar=64.f*summary.hours[j][k]/3600000.f;
          if(bar>0) canvas.FillRect({l,base-bar,l+width/33,base},shades[k]);
          base-=bar;
        }
        if(j%6==0) label(std::to_wstring(j)+L"h",l,y+239,48,10,pal.secondary);
      }
      for(int j=0;j<3;++j) {
        label(WF(groups[j]),x+j*width/3,y+263,width/3,12,shades[j]);
        label(Utf8ToUtf16(UsageTime(summary.categories[j])),x+j*width/3,y+283,width/3,12,pal.text);
      }
      y+=328;
      DrawCard(canvas,{x-15,y,r+15,y+54+36*float(summary.apps.size())});
      label(WF(summary.apps.empty()?S::kNoUsage:S::kUsageApps),x,y+11,230,14,pal.text);
      y+=44;
      for(const auto& item:summary.apps) {
        canvas.DrawLine(x,y,r,y,pal.divider,1);
        if (y+36>=viewport.top && y<=viewport.bottom) {
          usage_rows_.push_back({{x,std::max(y,viewport.top),r-148,std::min(y+36,viewport.bottom)},item.first});
          const auto icon=summary.icons.find(item.first);
          if (icon==summary.icons.end() || !icon->second || !canvas.DrawUsageIcon(*icon->second,{x+1,y+6,x+25,y+30}))
            canvas.DrawGlyph(0xECAA,{x,y+5,x+26,y+31},15,pal.accent);
        }
        label(Utf8ToUtf16(item.first),x+34,y+7,width-164,13,pal.text);
        label(Utf8ToUtf16(UsageTime(item.second)),r-148,y+7,148,13,pal.secondary);
        y+=36;
      }
      content_height=y+20-viewport.top+scroll_[9];
