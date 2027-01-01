// Included inside dw::app. The view owns only identities, never live process handles.
void MonitorWindow::PaintTasks(ui::Canvas& c) {
  const auto& p=theme().palette;
  const float l=activity_?16.f:240.f,r=body_rect().right-16,h=body_rect().bottom,w=r-l;
  taskHits_.clear();
  auto label=[&](std::string s,ui::RectF b,float size,bool bold=false,bool right=false,bool muted=false) {
    ui::TextStyle t;t.size=size;t.weight=bold?600:400;
    t.align=right?ui::TextAlign::kRight:ui::TextAlign::kLeft;
    c.DrawTextUtf8(s,b,t,muted?p.secondary:p.text);
  };
  auto button=[&](float x,float y,float width,std::string name,int action,bool active=false,bool disabled=false) {
    ui::RectF b{x,y,x+width,y+32};
    c.FillRoundRect(b,16,active?ui::WithAlpha(p.accent,.24f):p.hover);
    ui::TextStyle t;t.size=13;t.align=ui::TextAlign::kCenter;t.weight=active?600:500;
    c.DrawTextUtf8(name,b,t,disabled?p.secondary:p.text);
    if(!disabled) taskHits_.push_back({b,action,{}});
  };
  bool selected=false;
  using Row=data::ProcessRow;
  std::vector<const Row*> rows;
  const auto needle=ToLowerAscii(filter_);
  if(sample_) for(const auto& row:sample_->processes) {
    if(mine_ && !row.mine) continue;
    if(!needle.empty() && ToLowerAscii(row.name).find(needle)==std::string::npos &&
       std::to_string(row.pid).find(needle)==std::string::npos) continue;
    rows.push_back(&row);
    if(Identity{row.pid,row.created}==selection_) selected=true;
  }
  if(!selected) selection_={};
  const char* names[]={"CPU",i18n::T(i18n::S::kMonitorWindowMemory),i18n::T(i18n::S::kProcessEnergy),i18n::T(i18n::S::kProcessDisk),i18n::T(i18n::S::kProcessNetwork)};
  const bool compact=activity_&&w>=836;
  const float table=compact?84.f:164.f;
  if(compact) {
    button(98,10,32,"‹",6);
    label(i18n::T(i18n::S::kProcessActivityMonitor),{140,6,246,27},15,true);
    label(mine_?i18n::T(i18n::S::kProcessMine):i18n::T(i18n::S::kProcessVisible),{140,25,243,46},11,false,false,true);
    taskHits_.push_back({{139,24,242,46},5,{}});
    button(247,10,42,i18n::T(i18n::S::kProcessInfo),8,false,!selected);
    button(293,10,46,i18n::T(i18n::S::kListEnd),9,false,!selected);
    c.FillRoundRect({354,8,629,44},18,p.hover);
    for(int i=0;i<5;++i) {
      ui::RectF b{357+54.f*i,11,410+54.f*i,41};
      if(metric_==i)c.FillRoundRect(b,15,ui::WithAlpha(p.text,.10f));
      ui::TextStyle t;t.align=ui::TextAlign::kCenter;t.size=13;t.weight=metric_==i?600:400;
      c.DrawTextUtf8(names[i],b,t,p.text);
      taskHits_.push_back({b,i,{}});
    }
    button(642,10,r-642,filter_.empty()?i18n::T(i18n::S::kProcessSearchNamePid):filter_,7,!filter_.empty());
  } else {
    if(activity_) button(l,48,76,i18n::T(i18n::S::kProcessBack),6);
    const float title=activity_?l+90:l;
    label(activity_?i18n::T(i18n::S::kProcessActivityMonitor):i18n::T(i18n::S::kMonitorTaskManager),{title,43,title+126,82},19,true);
    button(title+130,48,112,mine_?i18n::T(i18n::S::kProcessMine):i18n::T(i18n::S::kProcessVisible),5);
    button(r-158,48,62,i18n::T(i18n::S::kProcessInfo),8,false,!selected);
    button(r-90,48,90,i18n::T(i18n::S::kProcessEndTask),9,false,!selected);
    float width=std::min(82.f,(w-142)/5);
    for(int i=0;i<5;++i) button(l+i*width,92,width-3,names[i],i,i==metric_);
    button(l+5*width+4,92,w-5*width-4,filter_.empty()?i18n::T(i18n::S::kProcessSearchNamePid):filter_,7,!filter_.empty());
  }
  const bool memory=metric_==1,io=metric_==3;
  auto value=[&](const Row& row,int col)->double {
    if(col==4)return row.pid;
    if(col==3)return row.threads;
    if(memory)return col==1?row.working:row.private_bytes;
    if(io)return col==1?row.read:row.written;
    return col==1?row.cpu:double(row.ticks)/1e7;
  };
  std::sort(rows.begin(),rows.end(),[&](auto* a,auto* b) {
    if(column_==0 && a->name!=b->name) return descending_?a->name>b->name:a->name<b->name;
    if(column_!=0) {
      double x=value(*a,column_),y=value(*b,column_);
      if(x!=y) return x<0?false:y<0?true:descending_?x>y:x<y;
    }
    return a->pid<b->pid;
  });
  const char* headers[]={i18n::T(i18n::S::kProcessProcessName),memory?i18n::T(i18n::S::kUiWorkingSet):io?i18n::T(i18n::S::kProcessIORead):"% CPU",
      memory?i18n::T(i18n::S::kProcessPrivateBytes):io?i18n::T(i18n::S::kProcessIOWrite):i18n::T(i18n::S::kProcessCpuSec),i18n::T(i18n::S::kProcessThreads),"PID"};
  const float edge[]={l,l+w*.33f,l+w*.54f,l+w*.75f,l+w*.87f,r};
  for(int k=0;k<5;++k) {
    ui::RectF b{edge[k]+6,table-34,edge[k+1]-6,table};
    label(std::string(headers[k])+(column_==k?(descending_?" ↓":" ↑"):""),b,12,true,k!=0);
    taskHits_.push_back({b,10+k,{}});
  }
  c.DrawLine(l,table-1,r,table-1,ui::WithAlpha(p.text,.13f),1);
  const int count=std::max(1,int((h-table-124)/29));
  scroll_=std::clamp(scroll_,0,std::max(0,int(rows.size())-count));
  if(rows.empty()) label(!sample_||!sample_->enumerated?i18n::T(i18n::S::kProcessWaitingForAProcessSnapshotOr):i18n::T(i18n::S::kProcessNoMatchingProcesses),
      {l+10,table+6,r,table+44},14);
  for(int i=scroll_;i<std::min(int(rows.size()),scroll_+count);++i) {
    const auto& row=*rows[i];Identity id{row.pid,row.created};
    float y=table+29.f*(i-scroll_);
    ui::RectF b{l,y,r,y+29};
    if(selection_==id || i%2) c.FillRoundRect(b,7,ui::WithAlpha(selection_==id?p.accent:p.text,selection_==id?.25f:.045f));
    taskHits_.push_back({b,20,id});
    label(row.name,{l+8,y,edge[1]-3,y+29},13);
    for(int k=1;k<5;++k) {
      const double v=value(row,k);
      auto s=v<0?std::string("—"):k>=3?std::to_string(int(v)):
        (memory||io)?Number(v/1048576.)+" MiB":Number(v);
      label(s,{edge[k]+2,y,edge[k+1]-6,y+29},12,false,true);
    }
  }
  if(int(rows.size())>count) {
    float track=count*29.f;
    float y=table+track*scroll_/float(rows.size());
    c.FillRoundRect({r+4,y,r+9,y+track*count/float(rows.size())},2,p.secondary);
  }
  c.StrokeRoundRect({l,h-112,r,h-14},12,ui::WithAlpha(p.text,.17f),1);
  const K keys[]={K::kCpuUsage,K::kMemoryUsage,K::kBatteryPercent,K::kDiskRead,K::kNetRx};
  const char* captions[]={i18n::T(i18n::S::kProcessSystemCpu),i18n::T(i18n::S::kProcessPhysicalMemoryUsed),i18n::T(i18n::S::kProcessBatteryRemaining),i18n::T(i18n::S::kProcessDiskReadWrite),i18n::T(i18n::S::kProcessNetworkReceiveSend)};
  const auto key=keys[metric_];
  auto current=[&](K k) {
    auto v=sample_?sample_->Get(k):nullptr;
    return v&&v->valid?Value(v->value,k):"—";
  };
  label(captions[metric_],{l+14,h-108,r,h-80},13,true);
  label(current(key)+(metric_>=3?" / "+current(metric_==3?K::kDiskWrite:K::kNetTx):""),
        {l+14,h-80,l+w*.57f,h-49},15,true);
  const char* notes[]={i18n::T(i18n::S::kProcessProcessCpuIsAShareOf),i18n::T(i18n::S::kProcessWorkingSetIncludesSharedMemory),i18n::T(i18n::S::kProcessEnergyDataUnavailableShowingCpuData),
      i18n::T(i18n::S::kProcessProcessIOIncludesNonDisk),i18n::T(i18n::S::kProcessNetworkDataUnavailableShowingCpuData)};
  label(std::to_string(rows.size())+i18n::T(i18n::S::kProcessItems)+notes[metric_],{l+14,h-49,r-8,h-17},12,false,false,true);
  if(!sample_)return;
  const auto& hist=sample_->history;
  double peak=metric_>=3?1.:100.;
  for(auto k:{key,K::kDiskWrite,K::kNetTx}) {
    if(k!=key && !(metric_==3 && k==K::kDiskWrite) && !(metric_==4 && k==K::kNetTx))continue;
    if(hist.contains(k)) for(double n:hist.at(k)) peak=std::max(peak,n);
  }
  auto plot=[&](K k,ui::Color color){
    if(!hist.contains(k))return;
    const auto& points=hist.at(k);
    float dx=w*.36f/31;
    for(size_t i=1;i<points.size();++i) {
      float x=r-14-dx*float(points.size()-1-i);
      c.DrawLine(x-dx,h-54-44*float(points[i-1]/peak),x,h-54-44*float(points[i]/peak),color,1.7f);
    }
  };
  plot(key,{0,.67f,.95f,1});
  if(metric_>=3) plot(metric_==3?K::kDiskWrite:K::kNetTx,{1,.32f,.27f,1});
}

void MonitorWindow::OnMouseDoubleClick(float x,float y) {
  if(page_==9) for(auto hit:taskHits_) if(hit.action==20 && hit.rect.Contains(x,y)) {
    selection_=hit.identity;TaskAction(8,{});return;
  }
}
void MonitorWindow::TaskAction(int action,Identity id) {
  if(action<5) {metric_=action;column_=1;descending_=true;scroll_=0;}
  else if(action==5) {mine_=!mine_;scroll_=0;}
  else if(action==6) {page_=0;scroll_=0;Sync(locked_);Query();return;}
  else if(action==7) {
    std::vector<InputField> fields={{i18n::TW(i18n::S::kProcessProcessNameOrPid),Utf8ToUtf16(filter_),false,{}}};
    if(ShowInputDialog(hwnd(),i18n::TW(i18n::S::kProcessSearchProcesses),&fields)) {
      filter_=Utf16ToUtf8(fields.front().value.substr(0,128));scroll_=0;
    }
  } else if(action==20) selection_=id;
  else if(action>=10) {descending_=column_==action-10?!descending_:action!=10;column_=action-10;scroll_=0;}
  else if(selection_.first && sample_) {
    auto snap=sample_;
    for(const auto& row:snap->processes) if(Identity{row.pid,row.created}==selection_) {
      auto name=Utf8ToUtf16(row.name)+L"  ·  PID "+std::to_wstring(row.pid);
      if(action==8) {
        auto message=name+i18n::TW(i18n::S::kProcessThreadCount)+std::to_wstring(row.threads)+i18n::TW(i18n::S::kProcessCpuTime)+Utf8ToUtf16(Number(double(row.ticks)/1e7))+i18n::TW(i18n::S::kProcessSeconds);
        ShowAlert(hwnd(),message.c_str(),i18n::TW(i18n::S::kProcessProcessDetails),MB_OK);
      } else if(!row.mine || row.pid==GetCurrentProcessId() || row.pid<=4) {
        ShowAlert(hwnd(),i18n::TW(i18n::S::kProcessOnlyYourOwnRegularProcessesCan),i18n::TW(i18n::S::kProcessActionRestricted),MB_OK);
      } else if(ShowAlert(hwnd(),(i18n::TW(i18n::S::kProcessEndPrefix)+name+i18n::TW(i18n::S::kProcessUnsavedChangesMayBeLost)).c_str(),i18n::TW(i18n::S::kProcessEndTask),MB_YESNO|MB_DEFBUTTON2)==IDYES) {
        HANDLE proc=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|PROCESS_TERMINATE,FALSE,row.pid);
        BOOL critical=TRUE;FILETIME start{},exitTime{},kernel{},user{};
        bool ok=proc && IsProcessCritical(proc,&critical) && !critical &&
          GetProcessTimes(proc,&start,&exitTime,&kernel,&user) &&
          ((uint64_t(start.dwHighDateTime)<<32)|start.dwLowDateTime)==row.created && TerminateProcess(proc,1);
        if(proc)CloseHandle(proc);
        if(!ok) ShowAlert(hwnd(),i18n::TW(i18n::S::kProcessTheProcessChangedExitedOrAccess),i18n::TW(i18n::S::kProcessTaskNotEnded),MB_OK);
      }
      break;
    }
  }
  Invalidate();
}
