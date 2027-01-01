// 按卡片大小展示近几小时、今日分组和应用排行。空数据保留空图。
    const auto usage=context.read_usage ? context.read_usage() : UsageSummary{};
    const double uw=frame.width,uh=frame.height;
    const bool big=widget.span_rows>=4,wide=widget.span_columns>=4 && !big;
    const double endX=wide?uw*.61:uw-12;
    const scene::Color ink{.96f,.97f,1,1},muted{.83f,.85f,.91f,.8f};
    const scene::Color colors[]={{0,.58f,1,1},{.02f,.84f,.82f,1},{1,.63f,.1f,1}};
    const i18n::S groups[]={i18n::S::kUsageComm,i18n::S::kUsageWork,i18n::S::kUsageOther};
    auto label=[&](double x,double y,double width,const std::string& text,double size,scene::Color color) {
      AddText(&output,x,y,width,size*1.6,text,size,600,"left",color,frame.family,false);
    };
    AddRoundRect(&output,0,0,uw,uh,frame.radius,{.08f,.09f,.12f,.84f});
    AddCardHit(hits,0,0,uw,uh,"usage.open",i18n::T(i18n::S::kTypeScreenTime));
    label(12,8,endX-10,usage.enabled?UsageTime(usage.total):i18n::T(i18n::S::kTypeScreenTime),uw<190?14:18,ink);
    if(!usage.enabled) {
      label(12,uh*.52,uw-24,i18n::T(i18n::S::kUsageHint),13,colors[0]);
    } else {
      SYSTEMTIME now{};GetLocalTime(&now);
      int count=big?24:wide?15:9,first=std::max(0,int(now.wHour)+1-count);
      double chartH=big?uh*.24:uh-64,step=(endX-30)/count;
      for(int j=0;j<4;++j)
        AddRoundRect(&output,12,40+chartH*j/3,endX-27,1,0,{1,1,1,.13f});
      for(int j=0;j<count;++j) {
        double yy=40+chartH;
        for(int k=0;k<3;++k) {
          double bar=usage.hours[first+j][k]*chartH/3600000.;
          yy-=bar;
          if(bar>.3) AddRoundRect(&output,12+j*step,yy,step*.66,bar,1,colors[k]);
        }
        if(j%(big?6:wide?5:4)==0) label(12+j*step,42+chartH,26,std::to_string(j+first),9,muted);
      }
      label(endX-16,33,20,"60",9,muted); label(endX-16,32+chartH,20,"0",9,muted);
      if(big) for(int k=0;k<3;++k) {
        label(12+k*uw/3,62+chartH,uw/3-10,i18n::T(groups[k]),10,colors[k]);
        label(12+k*uw/3,77+chartH,uw/3-10,UsageTime(usage.categories[k]),10,ink);
      }
      if(big || wide) {
        double top=big?uh*.6:4, cell=big?uw/2:uw-endX,dy=(uh-top-3)/(big?3:4);
        for(int j=0;j<std::min(int(usage.apps.size()),big?6:4);++j) {
          double x=big?cell*(j%2):endX,y=top+(big?j/2:j)*dy;
          const auto& item=usage.apps[j];
          const auto icon=usage.icons.find(item.first);
          if (icon!=usage.icons.end() && icon->second) {
            scene::Command cmd;
            cmd.op=scene::Op::kImage; cmd.image_data=icon->second;
            cmd.x=x+5; cmd.y=y+dy/2-9; cmd.width=cmd.height=18;
            output.commands.push_back(cmd);
          } else {
          AddRoundRect(&output,x+5,y+dy/2-9,18,18,5,colors[j%3]);
          size_t len=1;
          while(len<item.first.size() && (item.first[len]&0xC0)==0x80) ++len;
          label(x+9,y+dy/2-8,13,item.first.substr(0,len),10,ink);
          }
          if(big) label(x+29,y+dy/2-16,cell-34,item.first,11,ink);
          label(x+29,y+dy/2-(big?0:8),cell-32,UsageTime(item.second),10,muted);
        }
      }
    }
