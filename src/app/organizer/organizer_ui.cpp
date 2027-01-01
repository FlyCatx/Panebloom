#include "ui/menu.h"
#include "i18n/localization.h"
// 桌面收纳视图。窗口子类接收文件和边框手势，场景只读内存中的图标。
#include "app/organizer/organizer_ui.h"
#include "content/organizer_store.h"
#include "layout/organizer_layout.h"
#include "app/desktop/layout_service.h"
#include "app/app.h"
#include "workspace/shared/input_dialog.h"
#include "widget/widget_settings.h"
#include <shellapi.h>
#include <windowsx.h>
#include <commctrl.h>
#include <map>
namespace dw::organizer {
inline std::wstring Title(const config::Widget& card){
  auto title=widget::Settings(card).GetString("title","",96);
  return title.empty()?i18n::TW(i18n::S::kTypeOrganizer):Utf8ToUtf16(title);
}
void Rename(app::App& host,config::Widget card){
  std::vector<app::InputField> fields{{i18n::TW(i18n::S::kBoxName),Title(card),false,{}}};
  std::string error;
  if(app::ShowInputDialog(nullptr,i18n::TW(i18n::S::kBoxTitle), &fields)&&!fields.front().value.empty() &&
     (!widget::SetFieldValue(&card,widget::Fields(card.type).front(),Utf16ToUtf8(fields.front().value),&error)||
      !host.ApplyWidget(card,&error)))app::ShowAlert(nullptr,Utf8ToUtf16(error).c_str(),i18n::TW(i18n::S::kTypeOrganizer),MB_OK);
}
// 只在添加和打开收纳时获取系统图标。
inline std::shared_ptr<scene::HostImage> Icon(const fs::path& file){
  SHFILEINFOW info{};
  if(!SHGetFileInfoW(file.c_str(),0,&info,sizeof(info),SHGFI_ICON|SHGFI_LARGEICON)||!info.hIcon)return {};
  BITMAPINFO bmi{};auto& h=bmi.bmiHeader;
  h.biSize=sizeof(h);h.biWidth=48;h.biHeight=-48;h.biPlanes=1;h.biBitCount=32;
  void* pixels=nullptr;
  auto dc=CreateCompatibleDC(nullptr);
  auto bmp=CreateDIBSection(dc,&bmi,DIB_RGB_COLORS,&pixels,nullptr,0);
  std::shared_ptr<scene::HostImage> result;
  if(bmp&&pixels){
    auto old=SelectObject(dc,bmp);
    memset(pixels,0,48*48*4);
    if(DrawIconEx(dc,0,0,info.hIcon,48,48,0,nullptr,DI_NORMAL)){
      GdiFlush();
      static uint64_t serial=0x6100000000000000ull;
      result=std::make_shared<scene::HostImage>();
      result->width=result->height=48;result->pitch=192;result->id=++serial;
      auto data=static_cast<uint8_t*>(pixels);result->bgra.assign(data,data+48*192);
      // 离焦时沿用原始像素范围和 Alpha，避免效果链额外引入一次 DPI 缩放。
      auto mono=std::make_shared<scene::HostImage>(*result);
      mono->id=++serial;
      for(size_t i=0;i<mono->bgra.size();i+=4){
        auto* px=mono->bgra.data()+i;
        const auto gray=static_cast<uint8_t>((19*px[0]+183*px[1]+54*px[2]+128)>>8);
        px[0]=px[1]=px[2]=gray;
      }
      result->muted_tile=std::move(mono);
    }
    SelectObject(dc,old);
  }
  DeleteObject(bmp);DeleteDC(dc);DestroyIcon(info.hIcon);return result;
}
// Explorer 优先向 OLE 目标投递。复制文件列表后交给窗口处理，源端不执行删除。
class FilesTarget final:public IDropTarget {
  LONG refs_=1;
  HWND hwnd_;
  DWORD allowed_=0;
  FORMATETC format_{CF_HDROP,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
 public:
  explicit FilesTarget(HWND hwnd):hwnd_(hwnd){}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** value)override{
    if(!value)return E_POINTER;
    *value=nullptr;
    if(iid!=IID_IUnknown&&iid!=IID_IDropTarget)return E_NOINTERFACE;
    *value=static_cast<IDropTarget*>(this);AddRef();return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef()override{return ULONG(InterlockedIncrement(&refs_));}
  ULONG STDMETHODCALLTYPE Release()override{
    auto left=InterlockedDecrement(&refs_);if(!left)delete this;return ULONG(left);
  }
  HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* obj,DWORD,POINTL,DWORD* effect)override{
    allowed_=obj->QueryGetData(&format_)==S_OK?(*effect&DROPEFFECT_COPY):0;
    *effect=allowed_;return S_OK;
  }
  HRESULT STDMETHODCALLTYPE DragOver(DWORD,POINTL,DWORD* effect)override{*effect=allowed_;return S_OK;}
  HRESULT STDMETHODCALLTYPE DragLeave()override{allowed_=0;return S_OK;}
  HRESULT STDMETHODCALLTYPE Drop(IDataObject* obj,DWORD,POINTL,DWORD* effect)override{
    *effect=DROPEFFECT_NONE;STGMEDIUM medium{};
    if(!allowed_||FAILED(obj->GetData(&format_,&medium)))return S_OK;
    if(medium.tymed==TYMED_HGLOBAL&&GlobalSize(medium.hGlobal)<=4*1024*1024){
      auto clone=OleDuplicateData(medium.hGlobal,CF_HDROP,GMEM_MOVEABLE);
      if(clone){
        if(PostMessageW(hwnd_,WM_DROPFILES,reinterpret_cast<WPARAM>(clone),0))*effect=DROPEFFECT_COPY;
        else GlobalFree(clone);
      }
    }
    ReleaseStgMedium(&medium);return S_OK;
  }
};
struct View{
  app::App& host;
  window::WidgetWindow& window;
  inline static std::map<HWND,View*> views;
  std::map<std::string,std::shared_ptr<scene::HostImage>> icons;
  std::vector<int> order;
  // 只在改变目标格时记录起点。连续反向时从上一次实际显示的位置接续。
  std::map<std::string,layout::RectD> origins;
  double progress=1, start_header=0;
  int initial_scroll=0;
  int scroll=0,edge=0,pressed=-1;
  POINT start{};
  ULONGLONG clicked=0;
  int previous=-3;
  std::string pressed_token;
  RECT original{},tween_start{},goal{};
  ULONGLONG transition=0;
  static constexpr UINT_PTR kTween=0x7152;
  layout::Metrics grid;
  layout::Placement resized{};
  window::MonitorInfo monitor{};
  HWND Hwnd()const{return window.hwnd();}
  const config::Widget& Card()const{return window.config();}
  View(app::App& app,window::WidgetWindow& w):host(app),window(w){
    views[Hwnd()]=this;
    SetWindowSubclass(Hwnd(),Proc,1,reinterpret_cast<DWORD_PTR>(this));
    auto* target=new FilesTarget(Hwnd());
    if(FAILED(RegisterDragDrop(Hwnd(),target)))DragAcceptFiles(Hwnd(),TRUE);
    target->Release();
    Refresh();
  }
  void Refresh(){
    decltype(icons) fresh;
    previous=-3;
    order=store.Indices(Card().id);
    for(int index:order){
      const auto& e=store.entries[size_t(index)];
      fresh[e.token]=icons.contains(e.token)?icons.at(e.token):Icon(store.Held(e));
    }
    icons.swap(fresh);window.RequestRender(0);
  }
  static void RefreshAll(){for(auto& item:views)item.second->Refresh();}
  int Count()const{return int(order.size());}
  int Index(int pos)const{return pos>=0 && pos<Count()?order[size_t(pos)]:-1;}
  // 跨屏预览仍由原交换链绘制，始终使用该交换链实际采用的 DPI。
  LayoutFrame Geometry()const{
    const auto& c=Card();
    RECT bounds{};
    if(edge)bounds=goal;else GetClientRect(Hwnd(),&bounds);
    const double scale=96./window.render_dpi();
    const double zoom=app::layout_service::WidgetScale();
    const auto* screen=host.Config().FindScreen(c.screen_id);
    const double gap=screen && screen->mode!="auto"?std::min(64.,screen->region.gap*zoom):8.*zoom;
    const double pitch=(c.width+gap)/c.span_columns;
    const double size=std::clamp(pitch-std::max(gap,14.+gap*.5)-24.,8.,48.);
    const int cols=edge?resized.span.columns:c.span_columns;
    const int rows=edge?resized.span.rows:c.span_rows;
    int firstRow=edge?initial_scroll*c.span_columns/cols:scroll;
    return BuildLayout((bounds.right-bounds.left)*scale,(bounds.bottom-bounds.top)*scale,
                       cols,rows,firstRow,Count(),size);
  }
  layout::RectD Position(const LayoutFrame& frame,int slot,const std::string& token)const{
    auto target=frame.Image(slot);
    if(!transition)return target;
    auto it=origins.find(token);
    return it==origins.end()?target:InterpolateRect(it->second,target,progress);
  }
  int Hit(POINT p)const{
    ScreenToClient(Hwnd(),&p);
    const double scale=96./window.render_dpi();
    auto frame=Geometry();
    if(transition){
      // 调整过程中不允许落到尚未到达该点的文件上。
      for(int i=0;i<frame.rows*frame.columns;++i){
        int at=Index(frame.first+i);
        if(at<0)break;
        auto r=Position(frame,i,store.entries[size_t(at)].token);
        if(p.x*scale>=r.x && p.x*scale<r.x+r.width &&
           p.y*scale>=r.y && p.y*scale<r.y+r.height+19)return at;
      }
      return -1;
    }
    int slot=frame.Hit(p.x*scale,p.y*scale);
    return slot<0?slot:Index(slot);
  }
  void Draw(scene::Scene& out,bool light){
    const auto& c=Card();
    const auto frame=Geometry();
    RECT bounds{}; GetClientRect(Hwnd(),&bounds);
    const double scale=96./window.render_dpi();
    double width=bounds.right*scale,height=bounds.bottom*scale;
    // 底板来自已提交的组件配置。先同步到当前客户区，让屏幕绘制和场景回读共用同一尺寸。
    if(!out.commands.empty()){
      auto& base=out.commands.front();
      if(base.x==0 && base.y==0 && base.width>0 && base.height>0){
        base.width=width; base.height=height;
      }
    }
    double top=transition?std::lerp(start_header,frame.top,progress):frame.top;
    const double size=frame.icon;
    auto ink=widget::RGBA(light?0x172438FF:0xF5F8FFFF);
    if(top>0){
      auto before=out.commands.size();
      widget::AddText(&out,14,5,width-26,22,Utf16ToUtf8(Title(c))+"   "+std::to_string(Count()),13,600,ink,"left",false);
      if(out.commands.size()>before)out.commands.back().opacity=top/28.;
    }
    if(!Count())widget::AddText(&out,6,top,width-12,height-top,i18n::T(i18n::S::kBoxEmpty),12,450,ink,"center");
    for(int i=0;i<frame.rows*frame.columns;i++){
      int at=Index(frame.first+i);if(at<0)break;
      const auto& e=store.entries[size_t(at)];
      const auto cell=frame.Cell(i);
      auto pos=Position(frame,i,e.token);
      double iy=pos.y,w=cell.width,x=pos.x+(size-w)/2;
      if(pressed==at)widget::AddRoundRect(&out,x+4,cell.y+1,w-8,cell.height-2,9,widget::RGBA(0x7FBFFF44));
      scene::Command icon;
      icon.op=scene::Op::kImage;icon.width=icon.height=size;icon.x=pos.x;icon.y=iy;
      if(icons.contains(e.token))icon.image_data=icons.at(e.token);
      if(icon.image_data)out.commands.push_back(icon);
      else widget::AddRoundRect(&out,icon.x,iy,size,size,6,widget::RGBA(0x649BDEFF));
      auto label=e.name.extension()==L".lnk"?e.name.stem():e.name;
      widget::AddText(&out,x+4,iy+size+1,w-8,18,Utf16ToUtf8(label.wstring()),11,450,ink,"center",false);
    }
    if(frame.max_scroll){
      double track=height-top-20,thumb=track*frame.rows/(frame.max_scroll+frame.rows);
      widget::AddRoundRect(&out,width-7,top+10+(track-thumb)*(frame.first/frame.columns)/frame.max_scroll,3,thumb,1.5,widget::RGBA(0x98B3D9BF));
    }
  }
  int Edge(POINT p)const{
    if(!Card().draggable)return 0;
    RECT r{};GetWindowRect(Hwnd(),&r);
    int d=MulDiv(7,int(GetDpiForWindow(Hwnd())),96),corner=d*3;
    int horizontal=p.x<r.left+corner?1:p.x>=r.right-corner?2:0;
    int vertical=p.y<r.top+corner?4:p.y>=r.bottom-corner?8:0;
    if(horizontal&&vertical)return horizontal|vertical;
    return p.x<r.left+d?1:p.x>=r.right-d?2:p.y<r.top+d?4:p.y>=r.bottom-d?8:0;
  }
  static void Cursor(int side){
    SetCursor(LoadCursorW(nullptr,side==5||side==10?IDC_SIZENWSE:side==6||side==9?IDC_SIZENESW:
      side<4?IDC_SIZEWE:IDC_SIZENS));
  }
  void Resize(POINT p){
    auto& c=Card();
    double pitch=grid.pitch*monitor.dpi/96.;
    if(pitch<=0)return;
    int dx=int(std::round((p.x-start.x)/pitch)),dy=int(std::round((p.y-start.y)/pitch));
    auto fit=layout::Placement{c.grid_column,c.grid_row,{c.span_columns,c.span_rows}};
    if(edge&1){fit.column+=dx;fit.span.columns-=dx;}
    if(edge&2)fit.span.columns+=dx;
    if(edge&4){fit.row+=dy;fit.span.rows-=dy;}
    if(edge&8)fit.span.rows+=dy;
    if(!layout::CanPlace(grid,app::layout_service::OccupantsFor(host.Config(),c.screen_id,c.region_id),c.id,fit))return;
    auto rect=layout::CellRect(grid,fit);
    auto next=window::DipToPhysicalRect(rect.x,rect.y,rect.width,rect.height,monitor);
    if(EqualRect(&next,&goal))return;
    const auto current=Geometry();
    start_header=transition?std::lerp(start_header,current.top,progress):current.top;
    std::map<std::string,layout::RectD> visible;
    for(int i=0;i<current.columns*current.rows;++i){
      int at=Index(current.first+i);
      if(at<0)break;
      const auto& key=store.entries[size_t(at)].token;
      visible.emplace(key,Position(current,i,key));
    }
    origins.swap(visible);
    resized=fit;
    GetWindowRect(Hwnd(),&tween_start);
    goal=next;
    transition=GetTickCount64();
    // 先提交首个动画帧，后续帧按实际经过时间推进，避免消息繁忙时首帧迟到。
    SetTimer(Hwnd(),kTween,15,nullptr);
    Animate();
  }
  // 每次跨过半格从当前可见位置重新起步，三次缓出，不写入中间布局。
  void Animate(){
    if(!edge||!transition){KillTimer(Hwnd(),kTween);return;}
    double t=std::min(1.,double(GetTickCount64()-transition+8)/153.);
    const double ease=1.-(1.-t)*(1.-t)*(1.-t);
    progress=ease;
    auto lerp=[ease](LONG x,LONG y){return std::lround(x+(y-x)*ease);};
    RECT frame{lerp(tween_start.left,goal.left),lerp(tween_start.top,goal.top),
               lerp(tween_start.right,goal.right),lerp(tween_start.bottom,goal.bottom)};
    // 在当前动画帧内提交新尺寸下的图标，避免桌面暂时拉伸上一帧。
    window.SetRect(frame,monitor.dpi,false);
    window.RenderNow();
    if(t>=1.){origins.clear();transition=0;KillTimer(Hwnd(),kTween);}
  }
  void MoveItem(int from,POINT p){
    if(from<0||size_t(from)>=store.entries.size())return;
    HWND dest=WindowFromPoint(p);
    auto& items=store.entries;
    if(!views.contains(dest)){
      wchar_t cls[64]{};GetClassNameW(dest,cls,64);
      if(wcscmp(cls,L"SysListView32")&&wcscmp(cls,L"SHELLDLL_DefView"))return;
      if(GetParent(dest)!=GetParent(Hwnd())&&dest!=GetParent(Hwnd()))return;
      Return(from);return;
    }
    View& target=*views.at(dest);
    int to=target.Hit(p);
    if(to==from)return;
    auto copy=items;
    Entry item=items[size_t(from)];item.box=target.Card().id;
    items.erase(items.begin()+from);
    if(to>=0&&from<to&&this!=&target)--to;
    items.insert(to<0?items.end():items.begin()+to,item);
    if(!store.Save()){items.swap(copy);MessageBeep(MB_ICONWARNING);}
    RefreshAll();
  }
  void Return(int index){
    bool ok=store.RestoreOne(size_t(index));
    RefreshAll();
    if(!ok)app::ShowAlert(nullptr,i18n::TW(i18n::S::kBoxRestorePending),
                          i18n::TW(i18n::S::kTypeOrganizer),MB_OK);
  }
  void Open(int index){
    auto file=store.Held(store.entries[size_t(index)]);
    ShellExecuteW(Hwnd(),L"open",file.c_str(),nullptr,file.parent_path().c_str(),SW_SHOWNORMAL);
  }
  // 所有鼠标坐标按屏幕像素处理，捕获取消时仅撤销预览。
  static LRESULT CALLBACK Proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data){
    auto& v=*reinterpret_cast<View*>(data);
    POINT p{};
    if(msg==WM_LBUTTONDOWN||msg==WM_LBUTTONUP||msg==WM_RBUTTONUP||msg==WM_MOUSEMOVE){
      p={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
      ClientToScreen(hwnd,&p);
    }else if(msg==WM_SETCURSOR||(msg==WM_TIMER&&wp==0x7151))GetCursorPos(&p);
    if(msg==WM_DESTROY)RevokeDragDrop(hwnd);
    if(msg==WM_TIMER&&wp==kTween){v.Animate();return 0;}
    if(msg==WM_TIMER&&wp==0x7151){
      if(GetAsyncKeyState(VK_ESCAPE)&0x8000)SendMessageW(hwnd,WM_CANCELMODE,0,0);
      else if(!(GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON)?VK_RBUTTON:VK_LBUTTON)&0x8000))
      {
        ScreenToClient(hwnd,&p);
        SendMessageW(hwnd,WM_LBUTTONUP,0,MAKELPARAM(p.x,p.y));
      }
      else if(v.edge){Cursor(v.edge);v.Resize(p);}
      else SetCursor(LoadCursorW(nullptr,IDC_SIZEALL));
      return 0;
    }
    if(msg==WM_NCDESTROY){
      views.erase(hwnd);RemoveWindowSubclass(hwnd,Proc,1);
    }else if(msg==WM_DROPFILES){
      auto drop=reinterpret_cast<HDROP>(wp);
      UINT count=DragQueryFileW(drop,0xffffffff,nullptr,0);bool ok=true;
      for(UINT i=0;i<count;i++){
        std::wstring name(DragQueryFileW(drop,i,nullptr,0)+1,0);
        DragQueryFileW(drop,i,name.data(),UINT(name.size()));name.pop_back();
        if(!store.Add(v.Card().id,name))ok=false;
      }
      DragFinish(drop);v.Refresh();
      if(!ok)app::ShowAlert(nullptr,i18n::TW(i18n::S::kBoxBusy),i18n::TW(i18n::S::kTypeOrganizer),MB_OK);
      return 0;
    }else if(msg==WM_MOUSEWHEEL){
      if(v.edge || v.pressed>=0)return 0;
      auto current=v.Geometry();
      v.scroll=std::clamp(current.first/current.columns+(GET_WHEEL_DELTA_WPARAM(wp)>0?-1:1),0,current.max_scroll);
      v.window.RequestRender(0);return 0;
    }else if(msg==WM_SETCURSOR){
      if(int side=v.edge?v.edge:v.Edge(p)){Cursor(side);return TRUE;}
      if(v.Hit(p)>=0){SetCursor(LoadCursorW(nullptr,IDC_HAND));return TRUE;}
    }else if(msg==WM_LBUTTONDOWN){
      v.start=p;
      const bool physical=(GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON)?VK_RBUTTON:VK_LBUTTON)&0x8000)!=0;
      if(int side=v.Edge(p)){
        auto screens=window::EnumerateMonitors();
        auto& c=v.Card();
        auto m=app::layout_service::MonitorForScreen(v.host.Config(),c.screen_id,screens);
        if(m&&app::layout_service::MetricsForScreen(v.host.Config(),c.screen_id,screens,&v.grid)){
          GetWindowRect(hwnd,&v.original);v.goal=v.original;v.transition=0;
          v.initial_scroll=v.Geometry().first/c.span_columns;
          v.edge=side;v.monitor=*m;v.resized={c.grid_column,c.grid_row,{c.span_columns,c.span_rows}};
          if(physical)SetTimer(hwnd,0x7151,16,nullptr);else SetCapture(hwnd);
          Cursor(side);v.Resize(p);
        }
        return 0;
      }
      int index=v.Hit(p);
      auto now=GetTickCount64();
      if(index!=-1&&index==v.previous&&now-v.clicked<=GetDoubleClickTime()){
        v.previous=-3;
        if(index==-2)Rename(v.host,v.Card());else v.Open(index);
        return 0;
      }
      v.clicked=now;v.previous=index;
      if(index>=0){v.pressed_token=store.entries[size_t(index)].token;v.pressed=index;if(physical)SetTimer(hwnd,0x7151,16,nullptr);else SetCapture(hwnd);v.window.RequestRender(0);return 0;}
    }else if(msg==WM_MOUSEMOVE&&v.edge){
      // 捕获切换和窗口尺寸变化会产生无按键的悬停消息，不能用它重设手势目标。
      if(wp&MK_LBUTTON){Cursor(v.edge);v.Resize(p);}
      return 0;
    }else if(msg==WM_MOUSEMOVE&&v.pressed>=0){
      SetCursor(LoadCursorW(nullptr,IDC_SIZEALL));return 0;
    }else if(msg==WM_LBUTTONUP&&(v.edge||v.pressed>=0)){
      int index=v.pressed,side=v.edge;
      if(side){
        v.Resize(p);
        v.scroll=v.Geometry().first/v.resized.span.columns;
      }
      v.edge=0;v.pressed=-1;KillTimer(hwnd,kTween);v.transition=0;v.origins.clear();KillTimer(hwnd,0x7151);if(GetCapture()==hwnd)ReleaseCapture();
      if(side){
        std::string error;auto c=v.Card();
        if(EqualRect(&v.goal,&v.original)){
          v.window.SetRect(v.original,v.monitor.dpi,true);
        }else if(!v.host.SetWidgetPlacement(c.id,c.screen_id,c.region_id,v.resized,&error)){
          v.scroll=v.initial_scroll;
          v.window.SetRect(v.original,v.monitor.dpi,true);
          app::ShowAlert(nullptr,Utf8ToUtf16(error).c_str(),i18n::TW(i18n::S::kTypeOrganizer),MB_OK);
        }
      }else if(abs(p.x-v.start.x)>4||abs(p.y-v.start.y)>4){
        v.previous=-3;
        if(size_t(index)<store.entries.size() && store.entries[size_t(index)].token==v.pressed_token)
          v.MoveItem(index,p);
      }
      v.window.RequestRender(0);return 0;
    }else if(msg==WM_CANCELMODE||msg==WM_CAPTURECHANGED){
      const bool captured=v.edge||v.pressed>=0;
      if(v.edge)v.window.SetRect(v.original,v.monitor.dpi,true);
      v.edge=0;v.pressed=-1;KillTimer(hwnd,kTween);v.transition=0;v.origins.clear();KillTimer(hwnd,0x7151);
      if(captured&&msg==WM_CANCELMODE&&GetCapture()==hwnd)ReleaseCapture();
      v.window.RequestRender(0);
    }else if(msg==WM_RBUTTONUP){
      if(v.edge||v.pressed>=0)return 0;
      int index=v.Hit(p);
      if(index>=0){
        const auto token=store.entries[size_t(index)].token;
        int action=ui::PopupMenu().ShowContext(hwnd,p,{
            {i18n::TW(i18n::S::kBoxOpen),L"",1},
            {i18n::TW(i18n::S::kBoxRestore),L"",2},
            {i18n::TW(i18n::S::kBoxMenu),L"",3}},true);
        if(size_t(index)>=store.entries.size() || store.entries[size_t(index)].token!=token)return 0;
        if(action==1)v.Open(index);
        if(action==2)v.Return(index);
        if(action!=3)return 0;
      }
    }
    return DefSubclassProc(hwnd,msg,wp,lp);
  }
};

// 归属变化会移动其他收纳项的全局下标，先重建索引再允许消息循环重入。
void RefreshViews(){View::RefreshAll();}

// 场景回调独占视图，窗口销毁时先注销拖放再释放缓存。
void Attach(app::App& host,window::WidgetWindow& window, window::WidgetWindow::SceneProvider base){
  auto view=std::make_shared<View>(host,window);
  window.SetSceneProvider([view,base=std::move(base)](std::vector<widget::HitRegion>* hits,int64_t* refresh){
    auto scene=base(hits,refresh);
    view->Draw(scene,view->window.light_mode());
    return scene;
  });
}
}
