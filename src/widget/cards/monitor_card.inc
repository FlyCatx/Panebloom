// 监控卡片只读取已采集的不可变快照。紧凑、横向及大尺寸共用指标与历史数据。
    using K=data::Key;
    const auto* sample=context.data_snapshot;
    const Frame frame=MakeFrame(widget,theme);
    const double w=frame.width,h=frame.height;
    const bool compact=widget.span_columns<4,big=!compact && widget.span_rows>=4;
    const bool zh=i18n::CurrentLocale()==i18n::Locale::kZhCN;
    const auto ink=PrimaryText(widget,theme),dim=MutedText(widget,theme),accent=Accent(theme);
    auto track=dim;track.a*=.22f;
    if(widget.panel) AddRoundRect(&output,0,0,w,h,frame.radius,PanelColor(widget,theme));
    auto label=[&](double x,double y,double dx,double dy,const std::string& value,double size,scene::Color color,const char* align="left"){
      AddText(&output,x,y,dx,dy,value,size,600,align,color,frame.family,false);
    };
    auto read=[&](K key){
      auto value=sample?sample->Get(key):nullptr;
      if(!value || !value->valid)return std::string("--");
      if(key==K::kNetRx || key==K::kNetTx || key==K::kDiskRead || key==K::kDiskWrite){
        double rate=value->value;
        if(rate<0 || !std::isfinite(rate))return std::string("--");
        const char* units[]={"B/s","KB/s","MB/s","GB/s","TB/s"};
        int unit=0;
        while(rate>=1024 && unit<4){rate/=1024;++unit;}
        return Format(rate>=100 || unit==0?"%.0f%s":"%.1f%s",rate,units[unit]);
      }
      return FormatDataValue(*value,key);
    };
    auto graph=[&](K key,double x,double y,double dx,double dy,scene::Color color){
      if(!sample || !sample->history.contains(key))return;
      const auto& points=sample->history.at(key);
      if(points.size()<2)return;
      double peak=key==K::kGpu || key==K::kCpuUsage || key==K::kMemoryUsage?100.:std::max(1.,*std::max_element(points.begin(),points.end()));
      double step=dx/double(points.size()-1);
      for(size_t j=1;j<points.size();++j)
        widget::AddLine(&output,x+(j-1)*step,y+dy*(1-points[j-1]/peak),x+j*step,y+dy*(1-points[j]/peak),1.35,color);
    };
    auto ring=[&](double x,double y,double radius,double percent){
      for(int j=0;j<2;++j){
        AddCircle(&output,x,y,radius,j?accent:track);
        output.commands.back().ring_fraction=j?std::clamp(percent/100.,0.,1.):1.;
        output.commands.back().line_width=3;
      }
    };
    // 顺序来自当前实例，双向速率共用一行。
    std::vector<K> keys;
    const auto& specRows=widget.rows.empty()?widget.MonitorDefaults():widget.rows;
    for(const auto& name:specRows){
      K k{};
      if(data::ParseKey(name,&k))keys.push_back(k);
    }
    if(keys.empty())keys.push_back(K::kCpuUsage);
    auto nameOf=[&](K key)->std::string{
      if(key==K::kGpu)return "GPU";
      if(key==K::kNetRx)return zh?"网络":"Net";
      if(key==K::kDiskRead)return zh?"磁盘":"Disk";
      if(key==K::kMemoryUsage)return zh?"内存":"RAM";
      return DataLabel(key);
    };
    auto temp=[&](K k)->std::string{
      if(k!=K::kCpuUsage && k!=K::kGpu)return {};
      double t=sample?(k==K::kGpu?sample->gpu_celsius:sample->cpu_celsius):-1;
      return t<0?"— °C":Format("%.0f °C",t);
    };
    auto percent=[&](K k){
      auto v=sample?sample->Get(k):nullptr;
      return v && v->valid && v->unit=="%"?v->value:0.;
    };
    const auto active=keys[widget.monitor_page%keys.size()];
    label(11,5,w-44,19,compact?nameOf(active):widget.text.empty()?"PaneBloom":widget.text,11,ink);
    label(w-32,4,24,22,big||compact?"⇄":"↻",16,accent,"center");
    AddCardHit(hits,w-34,2,28,25,"monitor.refresh",big?(zh?"切换排行":"Next ranking"):
        compact?(zh?"切换指标":"Next metric"):i18n::T(i18n::S::kUiRefresh));
    if(compact){
      const bool dual=active==K::kNetRx || active==K::kDiskRead;
      const auto other=active==K::kNetRx?K::kNetTx:K::kDiskWrite;
      if(dual){
        label(11,h*.23,w-22,h*.19,(active==K::kNetRx?"↓ ":"R ")+read(active),13,ink);
        label(11,h*.42,w-22,h*.19,(active==K::kNetRx?"↑ ":"W ")+read(other),13,dim);
        graph(other,11,h*.65,w-22,h*.23,dim);
      }else{
        const bool gauge=active==K::kCpuUsage || active==K::kGpu || active==K::kMemoryUsage || active==K::kBatteryPercent;
        label(10,h*.22,gauge?w*.50:w-20,h*.32,read(active),gauge?std::min(24.,w*.17):14,ink);
        if(gauge)ring(w*.75,h*.40,w*.154,percent(active));
        label(11,h*.51,w-22,h*.14,temp(active),10,dim);
      }
      graph(active,11,h*.65,w-22,h*.23,accent);
    }else{
      const size_t rings=big?std::min<size_t>(3,keys.size()):0;
      for(size_t j=0;j<rings;++j){
        auto k=keys[j];
        double x=w*(j+.5)/rings,y=h*.204;
        bool gauge=k==K::kCpuUsage || k==K::kGpu || k==K::kMemoryUsage || k==K::kBatteryPercent;
        if(gauge)ring(x,y,std::min(w,h)*.102,percent(k));
        const double half=std::min(36.,w/(2*rings)-1);
        label(x-half,y-16,half*2,14,nameOf(k),9,dim,"center");
        label(x-half,y-2,half*2,17,read(k),gauge?12:9,ink,"center");
        label(x-half,y+h*.104,half*2,13,temp(k),9,dim,"center");
      }
      const double stride=(big?h*.19:h-31)/std::max<size_t>(1,keys.size()-rings);
      for(size_t j=rings;j<keys.size();++j){
        double y=(big?h*.366:25)+(j-rings)*stride;
        const auto k=keys[j];
        if(!big && keys.size()==1){
          AddCardHit(hits,10,y,w-20,stride,"metric:"+std::string(data::KeyName(k)),nameOf(k));
          if(sample && sample->history.contains(k)){
            const auto& points=sample->history.at(k);
            if(points.size()>1 && sample->Get(k) && sample->Get(k)->unit=="%")
              label(12,y+stride*.7,w*.6,16,Format("%+.1f pp",points.back()-points.front()),10,dim);
          }
        }
        const bool net=k==K::kNetRx,disk=k==K::kDiskRead;
        widget::AddLine(&output,11,y,w-11,y,.7,track);
        const double startX=std::min(48.,w*.18),cell=w*.27;
        const double textSize=std::min(10.,cell/6.65);
        label(11,y,startX-11,stride,nameOf(k),10,dim);
        label(startX,y,cell,stride,(net?"↓":disk?"R ":"")+read(k),net||disk?textSize:10,ink);
        if(net||disk){
          const auto other=net?K::kNetTx:K::kDiskWrite;
          label(startX+cell,y,cell,stride,(net?"↑":"W ")+read(other),textSize,dim);
          graph(other,w*.73,y+4,w*.27-12,std::max(1.,stride-8),dim);
        }else label(startX+cell,y,cell,stride,temp(k),10,dim);
        graph(k,w*.73,y+4,w*.27-12,std::max(1.,stride-8),accent);
      }
      if(big){
        const K ranks[]={K::kCpuUsage,K::kGpu,K::kDiskRead,K::kMemoryUsage,K::kNetRx};
        const K mode=ranks[widget.monitor_page%5];
        label(12,h*.56,w-24,h*.07,(zh?"热门应用 · ":"Top apps · ")+nameOf(mode),10,dim);
        std::map<std::string,double> totals;
        if(sample)for(const auto& proc:sample->processes){
          double value=proc.cpu;
          if(mode==K::kGpu)value=sample->gpu_by_pid.contains(proc.pid)?sample->gpu_by_pid.at(proc.pid):-1.;
          if(mode==K::kMemoryUsage)value=proc.working;
          if(mode==K::kDiskRead)value=proc.disk_rate;
          if(mode==K::kNetRx)value=proc.network_rate;
          if(value>=0)totals[proc.name]+=value;
        }
        std::vector<std::pair<std::string,double>> top(totals.begin(),totals.end());
        const auto count=std::min<size_t>(5,top.size());
        std::partial_sort(top.begin(),top.begin()+count,top.end(),[](const auto& l,const auto& r){return l.second>r.second;});
        if(!count)label(12,h*.65,w-24,18,zh?"暂无可用数据":"Unavailable",11,dim);
        for(size_t j=0;j<count;++j){
          double y=h*(.63+j*.065),value=top[j].second;
          label(12,y,w*.37,h*.065,top[j].first,10,ink);
          AddRoundRect(&output,w*.43,y+h*.03,w*.23,4,2,track);
          if(value>0)AddRoundRect(&output,w*.43,y+h*.03,w*.23*value/std::max(1.,top.front().second),4,2,accent);
          const auto number=mode==K::kMemoryUsage?HumanBytes(value):
              mode==K::kDiskRead || mode==K::kNetRx?HumanRate(value):Format("%.1f%%",std::min(100.,value));
          label(w*.67,y,w*.33-12,h*.065,number,9,ink,"right");
        }
      }
    }
