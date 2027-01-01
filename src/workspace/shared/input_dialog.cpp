// 模态表单、原生输入控件和背景材质。RunSheet 管理消息循环，CaptureSheetMonitor 准备整屏高斯背景。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#include "ui/tokens.h"
#include "ui/theme.h"
#include "common/path.h"
#include "ui/motion.h"
#include "workspace/shared/input_dialog.h"
#include "geometry/geometry.h"
#include "gfx/render_device.h"
#include "gfx/wallpaper.h"
#include <d2d1effects.h>
#include <dxgi1_2.h>
#include "ui/ui_standard.h"
#include "ui/window.h"

#include <dwmapi.h>
#include <commctrl.h>
#include <shlobj.h>
#include <windowsx.h>

#include <algorithm>
#include <cwchar>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <vector>

#include "common/strings.h"
#include "i18n/localization.h"
#include "ui/menu.h"

namespace dw::app {
// 仅借用 UI 线程设备。弹窗不持有或改变桌面组件的采集会话。
static gfx::RenderDevice* sheetDevice=nullptr;
static DWORD sheetThread=0;
static gfx::WallpaperBackdrop* sheetWallpaper=nullptr;
static std::string sheetMaterial;
static bool sheetLight=false;
void SetSheetPreferences(const std::string& material,bool light) {
  sheetMaterial=ui::SystemHighContrastEnabled() ? "solid" : material;
  sheetLight=light;
}
void SetSheetDevice(gfx::RenderDevice* device, gfx::WallpaperBackdrop* wallpaper) {
  sheetWallpaper=wallpaper;
  sheetDevice=device;
  sheetThread=device?GetCurrentThreadId():0;
}
namespace {

constexpr wchar_t kDialogClass[] = L"DesktopWidget.InputDialog";
constexpr int kOkButton = 1;
constexpr int kCancelButton = 2;
constexpr int kFirstEdit = 100;

std::once_flag g_register_once;

// 附件浏览器仅返回用户确认的文件路径，目录、过滤结果与窗口同寿命。
int Scale(UINT dpi,int value);
struct AttachmentBrowser {
  using Path = std::filesystem::path;
  bool media=false;
  HWND boxes[4]{}, path_label=nullptr, search=nullptr, ok=nullptr;
  Path current, selected;
  std::vector<Path> paths[4];
  std::vector<Path> history;
  size_t cursor=0;

  void Add(int col,const Path& path,const std::wstring& label) {
    if (SendMessageW(boxes[col],LB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()))>=0)
      paths[col].push_back(path);
  }
  void Fill(int col,const Path& dir,bool filter) {
    namespace fs=std::filesystem;
    paths[col].clear();
    SendMessageW(boxes[col],LB_RESETCONTENT,0,0);
    if (dir.empty()) return;
    wchar_t query[128]{};
    if (filter) GetWindowTextW(search,query,128);
    std::error_code ec;
    std::vector<std::pair<bool,Path>> entries;
    for (fs::directory_iterator it(dir,ec),end; !ec && it!=end; it.increment(ec)) {
      const auto& p=it->path();
      auto attr=GetFileAttributesW(p.c_str());
      if (attr & (FILE_ATTRIBUTE_HIDDEN|FILE_ATTRIBUTE_SYSTEM)) continue;
      if (*query && FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,FIND_FROMSTART|NORM_IGNORECASE,
          p.filename().c_str(),-1,query,-1,nullptr,nullptr,nullptr,0)<0) continue;
      std::error_code err;
      bool folder=it->is_directory(err);
      if (err || (!folder && !it->is_regular_file(err))) continue;
      if (media && !folder) {
        auto ext=p.extension().wstring();
        CharLowerBuffW(ext.data(),static_cast<DWORD>(ext.size()));
        if (std::wstring(L"|.png|.jpg|.jpeg|.webp|.gif|.bmp|.heic|.mp4|.mov|.avi|.mkv|.webm|").find(L"|"+ext+L"|")==std::wstring::npos) continue;
      }
      entries.emplace_back(!folder,p);
    }
    std::sort(entries.begin(),entries.end());
    SendMessageW(boxes[col],WM_SETREDRAW,FALSE,0);
    for (const auto& [file,path]:entries)
      Add(col,path,(file?L"   ":L"▸  ")+path.filename().wstring());
    if (entries.empty()) Add(col,{},ec ? i18n::TW(i18n::S::kInputDialogInaccessible) : *query ? i18n::TW(i18n::S::kInputDialogNoMatches) : i18n::TW(i18n::S::kInputDialogEmptyFolder));
    SendMessageW(boxes[col],WM_SETREDRAW,TRUE,0);
    InvalidateRect(boxes[col],nullptr,TRUE);
  }
  void Navigate(Path dir,bool record=true) {
    if (record) {
      if (!history.empty()) history.resize(cursor+1);
      history.push_back(dir);
      cursor=history.size()-1;
    }
    current=dir;
    selected.clear();
    EnableWindow(ok,FALSE);
    SetWindowTextW(path_label,dir.c_str());
    SetWindowTextW(search,L"");
    EnableWindow(GetDlgItem(GetParent(search),84),cursor>0);
    EnableWindow(GetDlgItem(GetParent(search),85),cursor+1<history.size());
    Fill(1,dir.parent_path(),false);
    auto i=std::find(paths[1].begin(),paths[1].end(),dir);
    if (i!=paths[1].end()) SendMessageW(boxes[1],LB_SETCURSEL,i-paths[1].begin(),0);
    Fill(2,dir,true);
    Fill(3,{},false);
  }
  void Init(HWND owner,UINT dpi,HFONT font,HWND field,HWND button) {
    search=field;
    ok=button;
    RECT r{}; GetClientRect(owner,&r);
    auto px=[&](int v){return Scale(dpi,v);};
    auto make=[&](LPCWSTR cls,LPCWSTR text,int id,DWORD style,int x,int y,int w,int h) {
      HWND child=CreateWindowExW(0,cls,text,WS_CHILD|WS_VISIBLE|style,x,y,w,h,owner,
          reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
      SendMessageW(child,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
      return child;
    };
    int side=px(155), cw=(r.right-side-px(12))/3;
    for (int i=0;i<4;++i) {
      boxes[i]=make(L"LISTBOX",L"",80+i,WS_TABSTOP|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT|
           LBS_OWNERDRAWFIXED|LBS_HASSTRINGS,i?side+(i-1)*cw:px(8),px(55),
           i?cw-px(3):side-px(14),r.bottom-px(114));
      SendMessageW(boxes[i],LB_SETITEMHEIGHT,0,px(i?25:32));
    }
    make(L"BUTTON",L"‹",84,BS_OWNERDRAW,px(14),px(10),px(32),px(27));
    make(L"BUTTON",L"›",85,BS_OWNERDRAW,px(48),px(10),px(32),px(27));
    make(L"BUTTON",L"↑",86,BS_OWNERDRAW,px(82),px(10),px(32),px(27));
    path_label=make(L"STATIC",L"",87,SS_PATHELLIPSIS|SS_CENTERIMAGE|SS_NOPREFIX,px(130),px(9),r.right-px(370),px(30));
    SendMessageW(search,0x1501,TRUE,reinterpret_cast<LPARAM>(i18n::TW(i18n::S::kUiSearch)));
    SetWindowTextW(ok,i18n::TW(i18n::S::kInputDialogAttach));
    for (auto item : {std::pair{CSIDL_PROFILE,i18n::TW(i18n::S::kInputDialogHome)},{CSIDL_DESKTOPDIRECTORY,i18n::TW(i18n::S::kInputDialogDesktop)},
         {CSIDL_PERSONAL,i18n::TW(i18n::S::kInputDialogDocuments)},{CSIDL_MYPICTURES,i18n::TW(i18n::S::kEditorAddImage)},{CSIDL_MYMUSIC,i18n::TW(i18n::S::kInputDialogMusic)},{CSIDL_MYVIDEO,i18n::TW(i18n::S::kInputDialogMovies)}}) {
      wchar_t path[MAX_PATH]{};
      if (SUCCEEDED(SHGetFolderPathW(nullptr,item.first,nullptr,SHGFP_TYPE_CURRENT,path))) Add(0,path,item.second);
    }
    PWSTR downloads=nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads,0,nullptr,&downloads))) {
      Add(0,downloads,i18n::TW(i18n::S::kDataDownload)); CoTaskMemFree(downloads);
    }
    DWORD drives=GetLogicalDrives();
    for (int i=0;i<26;++i) if (drives&(1u<<i)) {
      std::wstring root=L"A:\\";
      root[0]=static_cast<wchar_t>(L'A'+i);
      Add(0,root,root);
    }
    if (!paths[0].empty()) Navigate(paths[0][paths[0].size()>3 ? (media?3:2) : 0]);
  }
  void Command(HWND owner,int id,int code) {
    if (id==84 && cursor>0) Navigate(history[--cursor],false);
    if (id==85 && cursor+1<history.size()) Navigate(history[++cursor],false);
    if (id==86 && current.has_parent_path()) Navigate(current.parent_path());
    if (id==kFirstEdit && code==EN_CHANGE && search) {
      selected.clear(); EnableWindow(ok,FALSE);
      SetWindowTextW(path_label,current.c_str());
      Fill(2,current,true); Fill(3,{},false);
    }
    if (id<80 || id>83 || (code!=LBN_SELCHANGE && code!=LBN_DBLCLK)) return;
    const int col=id-80;
    const auto row=static_cast<size_t>(SendMessageW(boxes[col],LB_GETCURSEL,0,0));
    if (row>=paths[col].size()) return;
    auto path=paths[col][row];
    std::error_code ec;
    selected.clear();
    EnableWindow(ok,FALSE);
    if (std::filesystem::is_directory(path,ec)) {
      if (col==2 && code!=LBN_DBLCLK) { SetWindowTextW(path_label,path.c_str()); Fill(3,path,false); }
      else Navigate(path);
    } else if (std::filesystem::is_regular_file(path,ec)) {
      if (col<3) Fill(3,{},false);
      selected=path;
      SetWindowTextW(path_label,path.c_str());
      EnableWindow(ok,TRUE);
      if (code==LBN_DBLCLK) PostMessageW(owner,WM_COMMAND,IDOK,0);
    }
  }
};

struct DialogState {
  bool moving=false;
  ui::MoveFrames move_frames;
  bool layered=true, keyboard_focus=false;
  uint32_t* bits=nullptr;
  ui::CornerMask mask;
  std::vector<HWND> buttons;
  Microsoft::WRL::ComPtr<ID2D1DeviceContext> target;
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> frame, backdrop;
  Microsoft::WRL::ComPtr<IDXGISurface1> output;
  std::unique_ptr<ui::Canvas> canvas;
  RECT monitor{};
  HDC buffer=nullptr;
  HBITMAP pixels=nullptr;
  HGDIOBJ original=nullptr;
  SIZE buffer_size{};
  HDC BeginFrame(HDC dest, const RECT& r) {
    if(!buffer)buffer=CreateCompatibleDC(dest);
    if(!buffer)return dest;
    if(!pixels || buffer_size.cx!=r.right || buffer_size.cy!=r.bottom) {
      BITMAPINFO info{};
      info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
      info.bmiHeader.biWidth=r.right;
      info.bmiHeader.biHeight=-r.bottom;
      info.bmiHeader.biPlanes=1;
      info.bmiHeader.biBitCount=32;
      void* data=nullptr;
      auto next=CreateDIBSection(dest,&info,DIB_RGB_COLORS,&data,nullptr,0);
      if(!next)return dest;
      auto old=SelectObject(buffer,next);
      if(!old){DeleteObject(next);return dest;}
      if(pixels)DeleteObject(pixels);else original=old;
      pixels=next;
      bits=static_cast<uint32_t*>(data);
      buffer_size={r.right,r.bottom};
    }
    return buffer;
  }
  ~DialogState(){
    if(original)SelectObject(buffer,original);
    if(pixels)DeleteObject(pixels);
    if(buffer)DeleteDC(buffer);
  }
  uint64_t generation=0;
  AttachmentBrowser* files=nullptr;
  int corner=36, button=32, spacing=12;
  bool agenda=false, quick=false, reminder=false, creating=false;
  HWND tabs[2]{};
  HWND dateButtons[2]{}, monthPanel=nullptr;
  int dateIndex=1,year=0,month=0,day=0;
  std::vector<RECT> rows;
  bool NewGroup(int i) const {
    return i==0 || i==1 || i==(reminder?4:3) || i==(reminder?6:4);
  }
  bool directory=false, destination=false;
  FormValidation validate=nullptr;
  std::wstring validation_error;
  bool close_hovered=false;
  std::vector<ui::RectF> field_frames;
  ULONGLONG shadeStart=0, shadeMs=0;
  HWND animatedShade=nullptr;
  bool light = false, alarm = false, city = false;
  COLORREF background_color{}, edit_color{}, text_color{}, muted_color{},
      border_color{}, accent_color{};
  HWND hwnd = nullptr;
  std::vector<InputField>* fields = nullptr;
  std::vector<HWND> controls;
  std::vector<HWND> labels;
  std::vector<bool> combo;
  std::vector<bool> multiline;
  const std::vector<std::wstring>* options = nullptr;
  HWND list = nullptr;
  HFONT clock_font = nullptr;
  HWND days[7]{};
  HWND third = nullptr;
  UINT kind = MB_OKCANCEL;
  int answer = IDCANCEL;
  std::wstring message;
  HWND ok = nullptr;
  HWND cancel = nullptr;
  UINT dpi = 96;
  bool accepted = false;
  bool finished = false;
  HBRUSH background = nullptr;
  HBRUSH edit_background = nullptr;
  HFONT font = nullptr;
};

constexpr COLORREF kDialogBackground = RGB(35, 39, 41);
constexpr COLORREF kDialogEdit = RGB(48, 53, 56);
constexpr COLORREF kDialogText = RGB(242, 244, 248);
constexpr COLORREF kDialogAccent = RGB(10, 132, 255);

int Scale(UINT dpi, int value) {
  return MulDiv(value, static_cast<int>(dpi), 96);
}

DialogState* StateOf(HWND hwnd) {
  return reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

// 仅过滤可见行，保留目录索引以便重排后提交原对象。
// 城市列表使用内侧细滚动条。鼠标滚轮、拖动与键盘共享列表的首行索引。
LRESULT CALLBACK CityListProc(HWND list,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
  if (msg!=WM_PAINT && msg!=WM_LBUTTONUP && msg!=WM_MOUSEWHEEL && msg!=WM_LBUTTONDOWN &&
      msg!=WM_MOUSEMOVE && msg!=WM_CAPTURECHANGED) return DefSubclassProc(list,msg,wp,lp);
  auto* state=reinterpret_cast<DialogState*>(data);
  RECT r{};
  GetClientRect(list,&r);
  const int count=static_cast<int>(SendMessageW(list,LB_GETCOUNT,0,0));
  const int height=std::max(1,int(SendMessageW(list,LB_GETITEMHEIGHT,0,0)));
  const int visible=std::max<int>(1,r.bottom/height);
  const int top=static_cast<int>(SendMessageW(list,LB_GETTOPINDEX,0,0));
  const int thumb=std::max<int>(height,r.bottom*visible/std::max(1,count));
  const int width=Scale(state->dpi,6);
  if (msg==WM_MOUSEWHEEL || (msg==WM_LBUTTONDOWN && GET_X_LPARAM(lp)>=r.right-width)
      || (msg==WM_MOUSEMOVE && GetCapture()==list && GetPropW(list,L"DW.Thumb"))) {
    int next=top-GET_WHEEL_DELTA_WPARAM(wp)*3/120;
    if (msg!=WM_MOUSEWHEEL) {
      if (msg==WM_LBUTTONDOWN) { SetPropW(list,L"DW.Thumb",list); SetCapture(list); }
      next=MulDiv(GET_Y_LPARAM(lp)-thumb/2,count-visible,std::max<int>(1,r.bottom-thumb));
    }
    SendMessageW(list,LB_SETTOPINDEX,std::clamp(next,0,std::max(0,count-visible)),0);
    InvalidateRect(list,nullptr,FALSE);
    return 0;
  }
  if (msg==WM_LBUTTONUP && RemovePropW(list,L"DW.Thumb")) { ReleaseCapture(); return 0; }
  if (msg==WM_CAPTURECHANGED) RemovePropW(list,L"DW.Thumb");
  auto result=DefSubclassProc(list,msg,wp,lp);
  if (msg==WM_PAINT && IsWindow(list)) {
    auto dc=GetDC(list);
    if (count>visible) {
      int y=MulDiv(top,r.bottom-thumb,count-visible);
      auto brush=CreateSolidBrush(state->light?RGB(173,175,181):RGB(115,119,124));
      auto old=SelectObject(dc,brush);
      auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
      ui::DrawBezierBox(dc,r.right-width,y,r.right,y+thumb,width,width);
      SelectObject(dc,pen); SelectObject(dc,old); DeleteObject(brush);
    } else if (!count && state->city) {
      SetBkMode(dc,TRANSPARENT); SetTextColor(dc,state->muted_color);
      auto old=SelectObject(dc,state->font);
      DrawTextW(dc,i18n::TW(i18n::S::kUiNoMatches),-1,&r,DT_CENTER|DT_SINGLELINE);
      SelectObject(dc,old);
    }
    ReleaseDC(list,dc);
  }
  return result;
}

void FilterList(DialogState* state) {
  if (!state->list || !state->options) return;
  wchar_t query[128]{};
  GetWindowTextW(state->controls[0], query, 128);
  SendMessageW(state->list, LB_RESETCONTENT, 0, 0);
  for (size_t i = 0; i < state->options->size(); ++i) {
    if (state->destination && i==3) continue;
    const auto& option = state->options->at(i);
    if (*query &&
        FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,
                        FIND_FROMSTART | NORM_IGNORECASE, option.c_str(), -1,
                        query, -1, nullptr, nullptr, nullptr, 0) < 0)
      continue;
    auto row = SendMessageW(state->list, LB_ADDSTRING, 0,
                            reinterpret_cast<LPARAM>(option.c_str()));
    if (row >= 0) SendMessageW(state->list, LB_SETITEMDATA, row, i);
  }
  SendMessageW(state->list, LB_SETCURSEL, 0, 0);
  InvalidateRect(state->list,nullptr,TRUE);
}

void Collect(DialogState* state) {
  if (!state || !state->fields) return;
  for (size_t i = 0; i < state->fields->size() && i < state->controls.size();
       ++i) {
    HWND control = state->controls[i];
    // 日期控件按固定格式回写，避免区域设置改变日期存储格式。
    const int length = GetWindowTextLengthW(control);
    std::vector<wchar_t> buffer(static_cast<size_t>(std::max(0, length)) + 1,
                                L'\0');
    if (length > 0) GetWindowTextW(control, buffer.data(), length + 1);
    (*state->fields)[i].value =
        std::wstring(buffer.data(), static_cast<size_t>(std::max(0, length)));
  }
}

// 日期面板借用父表单的字体与颜色，使用同一网格完成绘制、命中和键盘选日。
LRESULT CALLBACK MonthPanelProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR owner){
  auto& s=*reinterpret_cast<DialogState*>(owner);
  using namespace std::chrono;
  RECT rc{};GetClientRect(hwnd,&rc);
  const auto ym=year{s.year}/month{static_cast<unsigned>(s.month)};
  const int first=int(weekday{sys_days{ym/1}}.iso_encoding())-1;
  const int daysInMonth=int(unsigned((ym/last).day()));
  const int w=rc.right,h=rc.bottom;
  auto change=[&](int n){
    auto next=ym+months{n};
    if(int(next.year())<1601 || int(next.year())>9999)return;
    s.year=int(next.year());s.month=int(unsigned(next.month()));
    s.day=std::min(s.day,int(unsigned((next/last).day())));
    InvalidateRect(hwnd,nullptr,FALSE);
  };
  if(msg==WM_ERASEBKGND)return 1;
  if(msg==WM_KILLFOCUS)ShowWindow(hwnd,SW_HIDE);
  if(msg==WM_GETDLGCODE)return DLGC_WANTALLKEYS;
  if(msg==WM_PAINT){
    PAINTSTRUCT paint{};HDC dc=BeginPaint(hwnd,&paint);
    int saved=SaveDC(dc);
    FillRect(dc,&rc,s.background);
    FrameRect(dc,&rc,s.edit_background);
    SelectObject(dc,s.font);SetBkMode(dc,TRANSPARENT);
    auto draw=[&](int x,int y,const std::wstring& text,COLORREF color,int end){
      RECT cell{x*w/7,y*h/8,end*w/7,(y+1)*h/8};
      SetTextColor(dc,color);DrawTextW(dc,text.c_str(),-1,&cell,DT_SINGLELINE|DT_CENTER|DT_VCENTER);
    };
    draw(0,0,L"‹",s.text_color,1);draw(6,0,L"›",s.text_color,7);
    draw(1,0,std::to_wstring(s.year)+L" / "+std::to_wstring(s.month),s.text_color,6);
    const std::wstring initials=i18n::TW(i18n::S::kCourseWeekdayInitials);
    for(int j=0;j<7;++j)draw(j,1,initials.size()>=7?initials.substr(j,1):L"",s.muted_color,j+1);
    SYSTEMTIME now{};GetLocalTime(&now);
    for(int d=1;d<=daysInMonth;++d){
      int pos=first+d-1,x=pos%7,y=2+pos/7;
      bool today=s.year==now.wYear && s.month==now.wMonth && d==now.wDay;
      if(d==s.day){
        SelectObject(dc,GetStockObject(DC_BRUSH));SetDCBrushColor(dc,s.accent_color);
        SelectObject(dc,GetStockObject(NULL_PEN));
        int cx=(2*x+1)*w/14,cy=(2*y+1)*h/16,r=h/17;
        ui::DrawEllipse(dc,cx-r,cy-r,cx+r,cy+r);
      }
      draw(x,y,std::to_wstring(d),d==s.day?RGB(255,255,255):today?s.accent_color:s.text_color,x+1);
    }
    RestoreDC(dc,saved);EndPaint(hwnd,&paint);return 0;
  }
  if(msg==WM_LBUTTONDOWN || msg==WM_KEYDOWN){
    auto edit=s.controls[s.dateIndex];
    if(msg==WM_LBUTTONDOWN && w && h){
      int x=GET_X_LPARAM(lp)*7/w,y=GET_Y_LPARAM(lp)*8/h;
      if(!y){if(x==0 || x==6)change(x?1:-1);return 0;}
      int d=(y-2)*7+x-first+1;
      if(d<1 || d>daysInMonth)return 0;
      s.day=d;
    }else if(wp==VK_ESCAPE || wp==VK_TAB){SetFocus(edit);return 0;}
    else if(wp==VK_PRIOR || wp==VK_NEXT){change(wp==VK_NEXT?1:-1);return 0;}
    else if(wp!=VK_RETURN){
      s.day=std::clamp(s.day+(wp==VK_LEFT?-1:wp==VK_RIGHT?1:wp==VK_UP?-7:wp==VK_DOWN?7:0),1,daysInMonth);
      InvalidateRect(hwnd,nullptr,FALSE);return 0;
    }
    wchar_t old[64]{},date[32]{};GetWindowTextW(edit,old,64);
    swprintf_s(date,L"%04d-%02d-%02d",s.year,s.month,s.day);
    auto text=std::wstring(date)+(s.reminder?L"":wcslen(old)==16?old+10:L" 09:00");
    SetWindowTextW(edit,text.c_str());SetFocus(edit);SendMessageW(edit,EM_SETSEL,11,-1);
    return 0;
  }
  return DefSubclassProc(hwnd,msg,wp,lp);
}

void Layout(DialogState* state) {
  if (!state || !state->hwnd) return;
  RECT client{};
  GetClientRect(state->hwnd, &client);
  const int margin = Scale(state->dpi, state->spacing);
  if (state->agenda && state->ok) {
    auto px=[&](int n){return Scale(state->dpi,n);};
    const int half=client.right/2;
    for (int i=0;i<2;++i) if (state->tabs[i])
      MoveWindow(state->tabs[i],margin+i*(half-margin),px(11),half-margin,
                 px(state->quick?46:32),TRUE);
    const int rows=static_cast<int>(state->controls.size());
    const int start=px(state->quick?76:51);
    state->rows.clear();
    const int breaks=state->quick?0:3;
    const int stride=(client.bottom-start-px(51)-breaks*px(8))/(rows+(state->quick?0:1));
    int y=start;
    for (int i=0;i<rows;++i) {
      if (i && state->NewGroup(i)) y+=px(8);
      const bool note=state->multiline[i];
      int height=stride*(note?2:1);
      const int label=px(state->quick?0:99);
      state->rows.push_back({margin,y,client.right-margin,y+height-1});
      if (state->quick) ShowWindow(state->labels[i],SW_HIDE);
      else MoveWindow(state->labels[i],margin+px(10),y+(note?px(9):(height-px(20))/2),
                      label-px(12),px(20),TRUE);
      const int inset=state->combo[i]?px(3):px(7);
      const int fieldHeight=note || state->combo[i]?height-px(8):std::min(height-px(4),px(21));
      HWND calendar=(i==1 || i==2)?state->dateButtons[i-1]:nullptr;
      if(calendar)MoveWindow(calendar,client.right-margin-px(35),y+(height-px(26))/2,px(29),px(26),TRUE);
      MoveWindow(state->controls[i],margin+label+inset,y+(height-fieldHeight)/2,
                 client.right-2*margin-label-2*inset-(calendar?px(30):0),fieldHeight,TRUE);
      if (!state->combo[i]) {
        SendMessageW(state->controls[i],EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELPARAM(px(3),px(3)));
      }
      y+=height;
    }
    MoveWindow(state->ok,client.right-px(90),client.bottom-px(40),px(77),px(28),TRUE);
    MoveWindow(state->cancel,margin,client.bottom-px(40),px(69),px(28),TRUE);
    return;
  }
  if (state->files && state->ok) {
    ShowWindow(state->labels[0],SW_HIDE);
    const int searchWidth=Scale(state->dpi,166),searchHeight=Scale(state->dpi,20);
    MoveWindow(state->controls[0],client.right-Scale(state->dpi,190),Scale(state->dpi,14),searchWidth,searchHeight,TRUE);
    SendMessageW(state->controls[0],EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,
                 MAKELPARAM(Scale(state->dpi,10),Scale(state->dpi,10)));

    MoveWindow(state->ok,client.right-Scale(state->dpi,94),client.bottom-Scale(state->dpi,43),Scale(state->dpi,76),Scale(state->dpi,26),TRUE);
    MoveWindow(state->cancel,client.right-Scale(state->dpi,178),client.bottom-Scale(state->dpi,43),Scale(state->dpi,76),Scale(state->dpi,26),TRUE);
    return;
  }
  if (state->city && state->list) {
    ShowWindow(state->labels[0], SW_HIDE);
    ShowWindow(state->ok, SW_HIDE);
    ShowWindow(state->cancel, SW_HIDE);
    MoveWindow(state->controls[0], Scale(state->dpi,44), Scale(state->dpi,62),
               client.right-Scale(state->dpi,76), Scale(state->dpi,20), TRUE);
    MoveWindow(state->list, margin, Scale(state->dpi,100),client.right-margin*2,
               client.bottom-Scale(state->dpi,114),TRUE);
    return;
  }
  const int count = std::max(1, static_cast<int>(state->controls.size()));
  const int available = client.bottom - Scale(state->dpi, 94);
  const int multiline_count = static_cast<int>(
      std::count(state->multiline.begin(), state->multiline.end(), true));
  const bool compact = available < count * Scale(state->dpi, 49) +
                                       multiline_count * Scale(state->dpi, 67);
  const int label_height = Scale(state->dpi, compact ? 16 : 18);
  const int gap = Scale(state->dpi, compact ? 3 : 6);
  const int button_height = Scale(state->dpi, state->button);
  const int button_width = Scale(state->dpi, state->third ? 112 : 92);
  state->field_frames.clear();
  int y = Scale(state->dpi, 44);
  if (state->alarm && state->controls.size() == 5) {
    const int l = (client.right - Scale(state->dpi, 224)) / 2;
    for (int i = 0; i < 5; ++i) {
      const int top = Scale(state->dpi, i == 0   ? 48
                                        : i == 1 ? 140
                                                 : 200 + 34 * (i - 2));
      if (!i)
        ShowWindow(state->labels[i], SW_HIDE);
      else
        SetWindowPos(state->labels[i], nullptr, l - Scale(state->dpi, 80),
                     top + Scale(state->dpi, 4), Scale(state->dpi, 78),
                     Scale(state->dpi, 21), SWP_NOZORDER);
      if (i == 1) {
        ShowWindow(state->controls[1], SW_HIDE);
        for (int day = 0; day < 7; ++day)
          if (state->days[day])
            SetWindowPos(
                state->days[day], nullptr, l + Scale(state->dpi, day * 32), top,
                Scale(state->dpi, 28), Scale(state->dpi, 28), SWP_NOZORDER);
      } else
        SetWindowPos(state->controls[i], nullptr,
                     l + Scale(state->dpi, i ? 0 : 42), top,
                     Scale(state->dpi, i ? 224 : 140),
                     Scale(state->dpi, i ? 26 : 56), SWP_NOZORDER);
    }
  } else
    for (size_t i = 0; i < state->controls.size(); ++i) {
      if (i < state->labels.size()) {
        // 普通字段的标题与窗口共用同一背景，避免静态控件留下矩形色块。
        SetWindowPos(state->labels[i], nullptr, margin, y,
                     client.right - margin * 2, label_height, SWP_NOZORDER|SWP_HIDEWINDOW);
      }
      y += label_height;
      const bool multiline = i < state->multiline.size() && state->multiline[i];
      const int regular = Scale(state->dpi, compact ? 22 : 25);
      const int spare =
          std::max(0, available - count * (label_height + gap + regular));
      const int height =
          regular + (multiline ? std::min(Scale(state->dpi, 67),
                                          spare / std::max(1, multiline_count))
                               : 0);
      const int width = client.right - margin * 2;
      // 子窗口只覆盖文字区域，外框交给父窗口按同一个连续圆角路径绘制。
      const int dx = state->combo[i] ? 0 : Scale(state->dpi, 8);
      const int dy = state->combo[i] ? 0 : Scale(state->dpi, 2);
      if (!state->combo[i]) {
        state->field_frames.push_back({float(margin),float(y),float(margin+width),float(y+height)});
        SendMessageW(state->controls[i], EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
      }
      SetWindowPos(state->controls[i], nullptr, margin+dx, y+dy, width-2*dx, height-2*dy, SWP_NOZORDER);
      y += height + gap;
    }
  if (state->list && !state->files && !state->city) {
    const int top = Scale(state->dpi, 100);
    const int end = client.bottom - Scale(state->dpi, 56);
    const int inset = Scale(state->dpi, 7);
    state->field_frames.push_back({float(margin),float(top),float(client.right-margin),float(end)});
    MoveWindow(state->list, margin+inset, top+inset, client.right-2*(margin+inset), end-top-2*inset, TRUE);
  }
  const int bottom = client.bottom - margin - button_height;
  if (state->third)
    SetWindowPos(state->third, nullptr, margin, bottom, button_width,
                 button_height, SWP_NOZORDER);
  if (state->ok) {
    SetWindowPos(state->ok, nullptr, client.right - margin - button_width,
                 bottom, button_width, button_height, SWP_NOZORDER);
  }
  if (state->cancel) {
    SetWindowPos(state->cancel, nullptr,
                 client.right - margin - button_width * 2 - Scale(state->dpi,10), bottom,
                 button_width, button_height, SWP_NOZORDER);
  }
}

// 子控件和父窗口共用设置的 Canvas、曲线缓存及同一张背景。仅在 UI 线程绑定 DC。
static ui::Color SheetColor(COLORREF c) {
  return {GetRValue(c)/255.f,GetGValue(c)/255.f,GetBValue(c)/255.f,1};
}
// 只将最终合成的表面交给 GDI。原生控件和文字不参与取样或高斯滤镜。
static bool SheetContext(DialogState& state) {
  if(!sheetDevice || sheetThread!=GetCurrentThreadId() || !sheetDevice->d2d_device())return false;
  if(state.target && state.generation==sheetDevice->generation())return true;
  state.canvas.reset();
  state.frame.Reset();state.output.Reset();state.backdrop.Reset();state.target.Reset();
  if(FAILED(sheetDevice->d2d_device()->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
                                                          &state.target)))return false;
  state.generation=sheetDevice->generation();
  state.target->SetDpi(96,96);
  state.canvas=std::make_unique<ui::Canvas>(state.target.Get(),nullptr,ui::LoadTokensOnce({},nullptr));
  return true;
}

static bool SheetFrame(DialogState& state) {
  RECT r{};
  if(!SheetContext(state)||!GetClientRect(state.hwnd,&r)||r.right<=0||r.bottom<=0||
     int64_t(r.right)*r.bottom>8000000)return false;
  const auto size=D2D1::SizeU(UINT(r.right),UINT(r.bottom));
  if(state.frame && state.output && state.frame->GetPixelSize().width==size.width &&
     state.frame->GetPixelSize().height==size.height)return true;
  state.frame.Reset();state.output.Reset();
  const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_GDI_COMPATIBLE,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE),96,96);
  Microsoft::WRL::ComPtr<IDXGISurface> surface;
  return SUCCEEDED(state.target->CreateBitmap(size,nullptr,0,props,&state.frame)) &&
         SUCCEEDED(state.frame->GetSurface(&surface)) && SUCCEEDED(surface.As(&state.output));
}

// 普通按钮与窗体在同一帧内合成。原生编辑控件仍由系统维护。
static void DrawSheetButton(DialogState& state,const ui::RectF& box,bool picker,bool primary,
                            bool pressed,bool day) {
  auto& c=*state.canvas;
  auto fill=SheetColor(primary?state.accent_color:state.edit_color);
  if(pressed) fill=ui::Mix(fill,SheetColor(state.text_color),.15f);
  const float radius=float(Scale(state.dpi,state.agenda?13:11));
  if(day) c.FillCircle(box.Center().x,box.Center().y,std::min(box.Width(),box.Height())/2,fill);
  else {
    c.FillRoundRect(box,radius,fill);
    if(!primary && !picker)c.StrokeRoundRect(box,radius,SheetColor(state.border_color),1);
  }
}

static bool PrimaryButton(const DialogState& state,UINT id) {
  return id==kOkButton || (state.agenda && !state.quick && id==(state.reminder?82u:81u)) ||
         (id>=201 && id<=207 && (*state.fields)[1].value.find(
             static_cast<wchar_t>(L'0'+id-201))!=std::wstring::npos);
}

static bool PaintSurface(DialogState& state,HDC dc,RECT local,HWND child=nullptr,
                         bool picker=false,bool primary=false,bool pressed=false,bool day=false) {
  if(!SheetFrame(state))return false;
  auto* target=state.target.Get();
  auto& c=*state.canvas;
  target->SetTarget(state.frame.Get());
  target->BeginDraw();
  target->PushAxisAlignedClip(D2D1::RectF(0,0,float(local.right),float(local.bottom)),
                              D2D1_ANTIALIAS_MODE_ALIASED);
  target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  c.Clear(SheetColor(picker?state.edit_color:state.background_color));
  if(!picker && GetPropW(state.hwnd,L"DW.GaussianSheet")) {
    RECT r{};
    GetClientRect(child?child:state.hwnd,&r);
    MapWindowPoints(child?child:state.hwnd,nullptr,reinterpret_cast<POINT*>(&r),2);
    // 壁纸新帧与一次性整屏样本分别合成。窗口静止时也能跟随视频壁纸。
    // 跨屏时直接使用各显示器已准备的壁纸，不在 WM_MOVING 同步抓屏、缩放和模糊。
    RECT covered{};
    const bool snapshot=state.backdrop && IntersectRect(&covered,&state.monitor,&r);
    const bool live=sheetWallpaper && sheetWallpaper->Draw(target,r,96,nullptr,
        snapshot?.21f:.30f,snapshot && EqualRect(&covered,&r));
    if(snapshot) {
      const auto& m=state.monitor;
      target->DrawBitmap(state.backdrop.Get(),D2D1::RectF(float(m.left-r.left),float(m.top-r.top),
          float(m.right-r.left),float(m.bottom-r.top)),live?.12f:.30f,D2D1_INTERPOLATION_MODE_LINEAR);
    }
  }
  const ui::RectF box{0,0,float(local.right),float(local.bottom)};
  if(child) {
    DrawSheetButton(state,box,picker,primary,pressed,day);
  } else {
    // BezierRegion 接受直径，Direct2D 接受半径。共用同一次像素取整，避免内侧出现第二条大圆弧。
    const float corner_radius = .5f * Scale(state.dpi, state.corner);
    ui::DrawPopupEdge(c,box,corner_radius,SheetColor(state.background_color),
                      ui::SystemHighContrastEnabled(),SheetColor(state.border_color));
    for (const auto& frame : state.field_frames) {
      const float radius = float(Scale(state.dpi, 11));
      c.FillRoundRect(frame, radius, SheetColor(state.edit_color));
      c.StrokeRoundRect(frame, radius, SheetColor(state.border_color), 1);
    }
    if(state.layered && !state.agenda) for(auto button:state.buttons) {
      RECT rect{};
      if(!IsWindowVisible(button)||!GetWindowRect(button,&rect))continue;
      MapWindowPoints(nullptr,state.hwnd,reinterpret_cast<POINT*>(&rect),2);
      const UINT id=GetDlgCtrlID(button);
      DrawSheetButton(state,{float(rect.left),float(rect.top),float(rect.right),float(rect.bottom)},
                      false,PrimaryButton(state,id),
                      (SendMessageW(button,BM_GETSTATE,0,0)&BST_PUSHED)!=0,id>=201 && id<=207);
    }
    if (!state.city && !state.agenda && !state.files) {
      const float center = float(Scale(state.dpi, 21));
      const float radius = float(Scale(state.dpi, 7));
      c.FillCircle(center,center,radius,SheetColor(RGB(255,95,87)));
      if(state.close_hovered) {
        c.DrawCloseMark({center-radius,center-radius,center+radius,center+radius},
                        SheetColor(RGB(113,22,20)),1.4f*state.dpi/96.f);
      }
    }
  }
  target->PopAxisAlignedClip();
  const auto result=target->EndDraw();
  target->SetTarget(nullptr);
  if(FAILED(result)) {
    state.generation=0;state.target.Reset();
    return false;
  }
  HDC source=nullptr;
  if(FAILED(state.output->GetDC(FALSE,&source)))return false;
  const bool drawn=BitBlt(dc,0,0,local.right,local.bottom,source,0,0,SRCCOPY)!=FALSE;
  RECT clean{};
  return SUCCEEDED(state.output->ReleaseDC(&clean)) && drawn;
}

// 仅按下或主动用键盘导航时显示焦点框。默认焦点继续响应 Enter。
static void PaintButton(DialogState& state, HWND button, HDC dc, RECT box, bool filled) {
  const UINT id=GetDlgCtrlID(button);
  const bool day=id>=201 && id<=207;
  const bool primary=PrimaryButton(state,id);
  const bool pressed=(SendMessageW(button,BM_GETSTATE,0,0)&BST_PUSHED)!=0;
  const int radius=day?int(box.bottom-box.top):Scale(state.dpi,state.agenda?26:22);
  const bool picker=state.agenda && id>=kFirstEdit;
  const int saved=SaveDC(dc);
  SelectObject(dc,state.font);
  if (!filled && (state.layered || !PaintSurface(state,dc,box,button,picker,primary,pressed,day))) {
    if(!state.layered)FillRect(dc,&box,picker?state.edit_background:state.background);
    SelectObject(dc,GetStockObject(NULL_PEN));
    SelectObject(dc,GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc,primary?state.accent_color:state.edit_color);
    ui::DrawBezierBox(dc,box.left,box.top,box.right,box.bottom,radius,radius);
  }
  RECT local=box;
  wchar_t text[128] = {};
  GetWindowTextW(button, text, 127);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, (!IsWindowEnabled(button)) ? state.muted_color : primary ? RGB(255, 255, 255) : state.text_color);
  const bool choice = !day && id >= kFirstEdit;
  if (choice) {
    local.right -= Scale(state.dpi, 10);
    DrawTextW(dc, L"⌄", -1, &local,
              DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    local.left += Scale(state.dpi, 10);
    local.right -= Scale(state.dpi, 16);
  }
  DrawTextW(dc, text, -1, &local,
            (choice ? DT_LEFT : DT_CENTER) | DT_VCENTER | DT_SINGLELINE |
                DT_NOPREFIX | DT_END_ELLIPSIS);
  if (pressed || (state.keyboard_focus && GetFocus()==button)) {
    const int inset=Scale(state.dpi,2);
    InflateRect(&box,-inset,-inset);
    auto ring=CreatePen(PS_SOLID,Scale(state.dpi,1),primary?RGB(255,255,255):state.accent_color);
    const auto previous=SelectObject(dc,ring);
    SelectObject(dc,GetStockObject(NULL_BRUSH));
    ui::DrawBezierBox(dc,box.left,box.top,box.right,box.bottom,radius-2*inset,radius-2*inset);
    SelectObject(dc,previous);
    DeleteObject(ring);
  }
  RestoreDC(dc,saved);
}

// 分层表单由系统合成半透明边缘。原生编辑框和列表独立重定向，保留输入法和插入符。
// 分层不可用时退回普通窗口，仍沿同一条贝塞尔曲线裁切。
static void UseOpaqueSheet(DialogState& state) {
  state.layered=false;
  HWND hwnd=state.hwnd;
  for (HWND child=GetWindow(hwnd,GW_CHILD); child; child=GetWindow(child,GW_HWNDNEXT)) {
    const auto style=GetWindowLongPtrW(child,GWL_EXSTYLE);
    if (style&WS_EX_LAYERED) SetWindowLongPtrW(child,GWL_EXSTYLE,style&~WS_EX_LAYERED);
  }
  SetWindowLongPtrW(hwnd,GWL_EXSTYLE,GetWindowLongPtrW(hwnd,GWL_EXSTYLE)&~WS_EX_LAYERED);
  RECT r{};
  GetClientRect(hwnd,&r);
  const int d=Scale(state.dpi,state.corner);
  auto region=ui::BezierRegion(0,0,r.right,r.bottom,d,d);
  if (region && !SetWindowRgn(hwnd,region,TRUE)) DeleteObject(region);
}

static bool PresentSheet(DialogState& state, HDC dc, RECT client, bool rendered) {
  if (dc!=state.buffer || !state.bits) return false;
  for (HWND button:state.buttons) {
    RECT box{};
    if (!IsWindowVisible(button) || !GetWindowRect(button,&box)) continue;
    MapWindowPoints(nullptr,state.hwnd,reinterpret_cast<POINT*>(&box),2);
    PaintButton(state,button,dc,box,rendered && !state.agenda);
  }
  GdiFlush();
  state.mask.Apply(state.bits,client.right,client.bottom,Scale(state.dpi,state.corner));
  SIZE size{client.right,client.bottom};
  POINT origin{};
  BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
  return UpdateLayeredWindow(state.hwnd,nullptr,nullptr,&size,dc,&origin,0,&blend,ULW_ALPHA)!=FALSE;
}

// 仅弹出前准备一次。移动时按真实客户区坐标直接裁切，不重新采入弹窗或它的文字。
static bool CaptureSheetMonitor(DialogState& state,HMONITOR monitor) {
  if(sheetMaterial=="solid" || !SheetContext(state))return false;
  MONITORINFO info{sizeof(MONITORINFO)};
  if(!GetMonitorInfoW(monitor,&info))return false;
  const RECT bounds=info.rcMonitor;
  const int w=bounds.right-bounds.left,h=bounds.bottom-bounds.top;
  if(w<=0||h<=0||int64_t(w)*h>33554432)return false;
  const auto size=D2D1::SizeU(UINT((w+3)/4),UINT((h+3)/4));
  auto* ctx=state.target.Get();
  const auto format=D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE);
  const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_GDI_COMPATIBLE,
                                            format,96,96);
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> input,blurred;
  Microsoft::WRL::ComPtr<IDXGISurface> base;
  Microsoft::WRL::ComPtr<IDXGISurface1> surface;
  if(FAILED(ctx->CreateBitmap(size,nullptr,0,props,&input))||
     FAILED(input->GetSurface(&base))||FAILED(base.As(&surface)))return false;
  HDC dst=nullptr;
  if(FAILED(surface->GetDC(TRUE,&dst)))return false;
  HDC src=GetDC(nullptr);
  SetStretchBltMode(dst,HALFTONE);
  SetBrushOrgEx(dst,0,0,nullptr);
  const bool drawn=src && StretchBlt(dst,0,0,int(size.width),int(size.height),src,
                                    bounds.left,bounds.top,w,h,SRCCOPY|CAPTUREBLT);
  if(src)ReleaseDC(nullptr,src);
  if(FAILED(surface->ReleaseDC(nullptr))||!drawn)return false;
  Microsoft::WRL::ComPtr<ID2D1Effect> blur;
  const auto out=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,format,96,96);
  if(FAILED(ctx->CreateEffect(CLSID_D2D1GaussianBlur,&blur))||
     FAILED(ctx->CreateBitmap(size,nullptr,0,out,&blurred)))return false;
  blur->SetInput(0,input.Get());
  // 弹窗采样为原尺寸的四分之一，与菜单共享按原尺寸定义的高斯半径。
  const float sigma=state.canvas->tokens().popup_edge.gaussian_blur_dip;
  blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION,sigma*.25f*state.dpi/96.f);
  blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE,D2D1_BORDER_MODE_HARD);
  ctx->SetTarget(blurred.Get());
  ctx->BeginDraw();
  ctx->DrawImage(blur.Get());
  const auto result=ctx->EndDraw();
  ctx->SetTarget(nullptr);
  if(FAILED(result))return false;
  state.backdrop=std::move(blurred);
  state.monitor=bounds;
  return true;
}

bool HitSheetClose(const DialogState& state, LPARAM point) {
  const int center = Scale(state.dpi, 21);
  const int half = Scale(state.dpi, 10);
  return std::abs(GET_X_LPARAM(point) - center) <= half &&
         std::abs(GET_Y_LPARAM(point) - center) <= half;
}

LRESULT CALLBACK DialogProc(HWND hwnd, UINT message, WPARAM wparam,
                            LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    auto* state = static_cast<DialogState*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    if (state) state->hwnd = hwnd;
  }
  DialogState* state = StateOf(hwnd);
  switch (message) {
    case WM_DPICHANGED: {
      if (!state || !state->font || !lparam || !HIWORD(wparam))
        return DefWindowProcW(hwnd,message,wparam,lparam);
      // 跨屏时按新 DPI 重排；对话框和子控件共享字体，重设后才释放旧字体。
      const auto r=*reinterpret_cast<const RECT*>(lparam);
      const UINT old=state->dpi;
      state->dpi=HIWORD(wparam);
      LOGFONTW lf{};
      GetObjectW(state->font,sizeof(lf),&lf);
      lf.lfHeight=-MulDiv(10,state->dpi,72);
      if (auto font=CreateFontIndirectW(&lf)) {
        for (HWND child=GetWindow(hwnd,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)) {
          if (reinterpret_cast<HFONT>(SendMessageW(child,WM_GETFONT,0,0))==state->font)
            SendMessageW(child,WM_SETFONT,reinterpret_cast<WPARAM>(font),FALSE);
          if (state->files) {
            RECT bounds{};
            GetWindowRect(child,&bounds);
            MapWindowPoints(nullptr,hwnd,reinterpret_cast<POINT*>(&bounds),2);
            MoveWindow(child,MulDiv(bounds.left,state->dpi,old),MulDiv(bounds.top,state->dpi,old),
                       MulDiv(bounds.right-bounds.left,state->dpi,old),MulDiv(bounds.bottom-bounds.top,state->dpi,old),FALSE);
          }
        }
        DeleteObject(state->font);
        state->font=font;
      }
      if (state->list) SendMessageW(state->list,LB_SETITEMHEIGHT,0,Scale(state->dpi,state->city?24:30));
      if (state->files) for (auto box:state->files->boxes)
        SendMessageW(box,LB_SETITEMHEIGHT,0,Scale(state->dpi,GetDlgCtrlID(box)==80?32:25));
      SetWindowPos(hwnd,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
      if (!state->layered) UseOpaqueSheet(*state);
      Layout(state);
      RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
      return 0;
    }
    case WM_ENTERSIZEMOVE:
      if (state) {
        state->move_frames.Reset(hwnd);
        state->moving=true;
      }
      return 0;
    case WM_MOVE:
      RequestSheetFrame(hwnd);
      return 0;
    case WM_CANCELMODE:
    case WM_EXITSIZEMOVE:
      if (state && state->moving) {
        state->move_frames.Reset(hwnd);
        state->moving=false;
        RequestSheetFrame(hwnd);
      }
      return DefWindowProcW(hwnd,message,wparam,lparam);
    case WM_TIMER:
      if (state && wparam==ui::MoveFrames::kTimer) {
        state->move_frames.OnTimer(hwnd);
        return 0;
      }
      if (state && wparam==606 && state->animatedShade) {
        const auto elapsed=std::min(state->shadeMs,GetTickCount64()-state->shadeStart);
        SetLayeredWindowAttributes(state->animatedShade,0,static_cast<BYTE>(96*elapsed/state->shadeMs),LWA_ALPHA);
        if (elapsed==state->shadeMs) { KillTimer(hwnd,606); state->animatedShade=nullptr; }
      }
      return 0;
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:
      if (state && !state->agenda && !state->files && !state->city) {
        const bool hover = message == WM_MOUSEMOVE && HitSheetClose(*state, lparam);
        if (hover != state->close_hovered) {
          state->close_hovered = hover;
          if (hover) {
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};
            TrackMouseEvent(&track);
          }
          RECT dot{0,0,Scale(state->dpi,36),Scale(state->dpi,36)};
          InvalidateRect(hwnd,&dot,FALSE);
        }
      }
      return 0;
    case WM_LBUTTONDOWN:
      if(state && state->agenda && HIWORD(lparam)<Scale(state->dpi,40)) {
        SendMessageW(hwnd,WM_NCLBUTTONDOWN,HTCAPTION,GetMessagePos());
        return 0;
      }
      if (state && !state->agenda && HIWORD(lparam) < Scale(state->dpi, 39)) {
        if (state->city ? LOWORD(lparam) < Scale(state->dpi,48) :
            (!state->files && HitSheetClose(*state, lparam)))
          PostMessageW(hwnd, WM_CLOSE, 0, 0);
        else
          SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, GetMessagePos());
        return 0;
      }
      return 0;
    case WM_ERASEBKGND:
      // WM_PAINT 覆盖整个客户区，禁止先刷一层纯色。
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      HDC dest = BeginPaint(hwnd, &paint);
      if (state->moving) state->move_frames.Painted(hwnd);
      RECT client{};
      GetClientRect(hwnd, &client);
      // 背景、标题和正文在同一缓冲区内重绘完成，再一次提交。
      HDC dc=state->BeginFrame(dest,client);
      const int savedFrame=SaveDC(dc);
      bool rendered=PaintSurface(*state,dc,client);
      if(!rendered) FillRect(dc, &client, state->background);
      HPEN pen = CreatePen(PS_SOLID, 1, state->border_color);
      HGDIOBJ old_pen = SelectObject(dc, pen);
      HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
      const int d = Scale(state->dpi, state->corner);
      if(!rendered) ui::DrawBezierBox(dc, 0, 0, client.right, client.bottom, d, d);
      if (state->agenda) {
        auto px=[&](int n){return Scale(state->dpi,n);};
        SelectObject(dc,GetStockObject(NULL_PEN));
        SelectObject(dc,state->edit_background);
        for (int i=0;i<int(state->rows.size());++i) {
          const auto& row=state->rows[i];
          if (state->NewGroup(i)) {
            int end=i;
            while(end+1<int(state->rows.size()) && !state->NewGroup(end+1)) ++end;
            SelectObject(dc,GetStockObject(DC_PEN));
            SetDCPenColor(dc,state->light?RGB(255,255,255):RGB(76,88,98));
            ui::DrawBezierBox(dc,row.left,row.top,row.right,state->rows[end].bottom,px(24),px(24));
          } else {
            SelectObject(dc,pen);
            MoveToEx(dc,row.left+px(10),row.top,nullptr); LineTo(dc,row.right-px(10),row.top);
          }
        }
        SelectObject(dc,pen);
        SelectObject(dc,old_brush);
        MoveToEx(dc,Scale(state->dpi,16),client.bottom-Scale(state->dpi,48),nullptr);
        LineTo(dc,client.right-Scale(state->dpi,16),client.bottom-Scale(state->dpi,48));
      } else if (state->files) {
        auto px=[&](int n){return Scale(state->dpi,n);};
        SelectObject(dc,state->edit_background);
        SelectObject(dc,GetStockObject(NULL_PEN));
        ui::DrawBezierBox(dc,client.right-px(220),px(9),client.right-px(12),px(39),px(30),px(30));
        SelectObject(dc,GetStockObject(DC_PEN));
        SetDCPenColor(dc,state->muted_color);
        ui::DrawEllipse(dc,client.right-px(209),px(18),client.right-px(199),px(28));
        MoveToEx(dc,client.right-px(201),px(26),nullptr); LineTo(dc,client.right-px(196),px(31));
        SelectObject(dc,pen); SelectObject(dc,old_brush);
        MoveToEx(dc,0,Scale(state->dpi,48),nullptr); LineTo(dc,client.right,Scale(state->dpi,48));
      } else if (state->city) {
        auto px = [&](int v){ return Scale(state->dpi,v); };
        ui::DrawEllipse(dc,px(10),px(8),px(46),px(44));
        SelectObject(dc, GetStockObject(DC_PEN));
        SetDCPenColor(dc,state->text_color);
        MoveToEx(dc,px(22),px(20),nullptr); LineTo(dc,px(34),px(32));
        MoveToEx(dc,px(34),px(20),nullptr); LineTo(dc,px(22),px(32));
        ui::DrawEllipse(dc,px(26),px(66),px(36),px(76));
        MoveToEx(dc,px(34),px(74),nullptr); LineTo(dc,px(39),px(79));
        SelectObject(dc,pen);
        ui::DrawBezierBox(dc,px(12),px(54),client.right-px(12),px(90),px(36),px(36));
      } else if (!rendered && !state->agenda) {
      HBRUSH red = CreateSolidBrush(RGB(255, 95, 87));
      SelectObject(dc, red);
      ui::DrawEllipse(dc, Scale(state->dpi, 14), Scale(state->dpi, 14),
              Scale(state->dpi, 28), Scale(state->dpi, 28));
      SelectObject(dc, old_brush);
      DeleteObject(red);
      }
      auto previous = SelectObject(
          dc, state->font ? state->font : GetStockObject(DEFAULT_GUI_FONT));
      SetTextColor(dc, state->text_color);
      SetBkMode(dc, TRANSPARENT);
      if (!state->agenda && !state->files && !state->city && !state->alarm) {
        for (size_t i=0;i<state->labels.size();++i) {
          RECT caption{};
          GetWindowRect(state->labels[i],&caption);
          MapWindowPoints(nullptr,hwnd,reinterpret_cast<POINT*>(&caption),2);
          caption.left+=Scale(state->dpi,5);
          DrawTextW(dc,(*state->fields)[i].label.c_str(),-1,&caption,
                    DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX);
        }
      }
      wchar_t title[256]{};
      GetWindowTextW(hwnd, title, 256);
      RECT header{d, 0, client.right - d, Scale(state->dpi, 42)};
      if (!state->files && (!state->agenda || !state->creating)) DrawTextW(dc, title, -1, &header,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                    DT_NOPREFIX);
      if (!state->validation_error.empty()) {
        RECT error{Scale(state->dpi,14),client.bottom-Scale(state->dpi,72),
                   client.right-Scale(state->dpi,14),client.bottom-Scale(state->dpi,49)};
        SetTextColor(dc,state->light?RGB(172,32,28):RGB(255,156,148));
        DrawTextW(dc,state->validation_error.c_str(),-1,&error,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS);
      }
      if (!state->message.empty()) {
        RECT body{d, Scale(state->dpi, 50), client.right - d,
                  client.bottom - Scale(state->dpi, 52)};
        DrawTextW(
            dc, state->message.c_str(), -1, &body,
            DT_WORDBREAK | DT_EDITCONTROL | DT_END_ELLIPSIS | DT_NOPREFIX);
      }
      SelectObject(dc, previous);
      SelectObject(dc, old_brush);
      SelectObject(dc, old_pen);
      DeleteObject(pen);
      if(savedFrame)RestoreDC(dc,savedFrame);
      if(state->layered && !PresentSheet(*state,dc,client,rendered)) UseOpaqueSheet(*state);
      if(!state->layered && dc!=dest)BitBlt(dest,0,0,client.right,client.bottom,dc,0,0,SRCCOPY);
      EndPaint(hwnd, &paint);
      return 0;
    }
    case WM_CTLCOLORSTATIC: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      SetTextColor(dc, state->text_color);
      if (state->agenda) {
        SetBkColor(dc,state->edit_color);
        return reinterpret_cast<LRESULT>(state->edit_background);
      }
      SetBkColor(dc,state->background_color);
      return reinterpret_cast<LRESULT>(state->background);
    }
    case WM_CTLCOLORLISTBOX:
      if(state->files && GetDlgCtrlID(reinterpret_cast<HWND>(lparam))!=80) {
        SetBkColor(reinterpret_cast<HDC>(wparam),state->background_color);
        return reinterpret_cast<LRESULT>(state->background);
      }
      [[fallthrough]];
    case WM_CTLCOLOREDIT: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      SetTextColor(dc, state->text_color);
      SetBkColor(dc, state->edit_color);
      return reinterpret_cast<LRESULT>(state ? state->edit_background
                                             : nullptr);
    }
    case WM_CTLCOLORBTN: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      SetTextColor(dc, state->text_color);
      SetBkColor(dc, state->background_color);
      return reinterpret_cast<LRESULT>(state ? state->background : nullptr);
    }
    case WM_DRAWITEM: {
      auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
      if (!item) return 0;
      if (item->CtlType==ODT_LISTBOX && !state->city) {
        if (item->itemID==UINT(-1)) return TRUE;
        auto dc=item->hDC;
        auto rect=item->rcItem;
        bool selected=(item->itemState&ODS_SELECTED)!=0;
        const bool simple=item->CtlID==90;
        FillRect(dc,&rect,simple || item->CtlID==80 ? state->edit_background : state->background);
        if (selected) {
          const auto saved=SaveDC(dc);
          SelectObject(dc,GetStockObject(NULL_PEN));
          SelectObject(dc,GetStockObject(DC_BRUSH));
          const bool pathAncestor=state->files && item->CtlID==81 && !state->files->selected.empty();
          SetDCBrushColor(dc,pathAncestor ? (state->light?RGB(94,109,127):RGB(67,83,101)) : state->accent_color);
          const int radius=Scale(state->dpi,12);
          ui::DrawBezierBox(dc,rect.left,rect.top+1,rect.right-Scale(state->dpi,7),rect.bottom-1,radius,radius);
          RestoreDC(dc,saved);
        }
        SetTextColor(dc,selected ? RGB(255,255,255) : state->text_color);
        SetBkMode(dc,TRANSPARENT);
        const auto length=SendMessageW(item->hwndItem,LB_GETTEXTLEN,item->itemID,0);
        if (length<0 || length>32768) return TRUE;
        std::wstring text(size_t(length)+1,L'\0');
        SendMessageW(item->hwndItem,LB_GETTEXT,item->itemID,reinterpret_cast<LPARAM>(text.data()));
        text.resize(size_t(length));
        rect.left+=Scale(state->dpi,8);
        const bool side=item->CtlID==80;
        const wchar_t* glyphs[]={L"\uE80F",L"\uE7F4",L"\uE8A5",L"\uE91B",L"\uE8D6",L"\uE714",L"\uE896"};
        const bool folder=text.starts_with(L"▸  ");
        const auto index=SendMessageW(item->hwndItem,LB_GETITEMDATA,item->itemID,0);
        const bool nav=simple && state->directory && index>=0 && index<3;
        if (nav && index==2) {
          RECT separator{rect.left,rect.bottom-1,rect.right-Scale(state->dpi,12),rect.bottom};
          SetDCBrushColor(dc,state->border_color);
          FillRect(dc,&separator,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }
        if (simple && !state->directory) {
          rect.right-=Scale(state->dpi,10);
          DrawTextW(dc,text.c_str(),-1,&rect,DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
          return TRUE;
        }
        const auto glyph=side?(item->itemID<7?glyphs[item->itemID]:L"\uEDA2"):
                         nav?(index==0?L"\uE74A":index==1?L"\uE8A7":L"\uE7F4"):
                         folder?L"\uE8B7":L"\uE8A5";
        auto icons=CreateFontW(-Scale(state->dpi,14),0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,
            0,0,CLEARTYPE_QUALITY,0,L"Segoe MDL2 Assets");
        auto oldFont=SelectObject(dc,icons);
        SetTextColor(dc,selected?RGB(255,255,255):side||folder?RGB(45,154,248):state->muted_color);
        DrawTextW(dc,glyph,-1,&rect,DT_VCENTER|DT_SINGLELINE);
        SelectObject(dc,oldFont); DeleteObject(icons);
        rect.left+=Scale(state->dpi,22); rect.right-=Scale(state->dpi,9);
        SetTextColor(dc,selected?RGB(255,255,255):state->text_color);
        DrawTextW(dc,text.c_str()+(!side && !nav && (folder || text.starts_with(L"   "))?3:0),-1,&rect,DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
        return TRUE;
      }
      if (state->city && item->CtlID == 90) {
        if (item->itemID == UINT(-1)) return TRUE;
        HDC dc = item->hDC;
        RECT r = item->rcItem;
        FillRect(dc,&r,(item->itemState & ODS_SELECTED) && (item->itemState & ODS_FOCUS)
            ? static_cast<HBRUSH>(GetStockObject(DKGRAY_BRUSH)) : state->background);
        SetDCBrushColor(dc,state->border_color);
        RECT rule{r.left,r.bottom-1,r.right,r.bottom};
        FillRect(dc,&rule,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        r.left += Scale(state->dpi,8);
        SetTextColor(dc,state->text_color);
        SetBkMode(dc,TRANSPARENT);
        wchar_t label[256]{};
        SendMessageW(item->hwndItem,LB_GETTEXT,item->itemID,reinterpret_cast<LPARAM>(label));
        DrawTextW(dc,label,-1,&r,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        return TRUE;
      }
      if (state->layered) {
        // 保留原生按钮的命中、键盘和辅助功能，统一由父窗口提交图像。
        InvalidateRect(hwnd,nullptr,FALSE);
      } else {
        PaintButton(*state,item->hwndItem,item->hDC,item->rcItem,false);
      }
      return TRUE;
    }
    case WM_SIZE:
      Layout(state);
      return 0;
    case WM_COMMAND: {
      const int id = LOWORD(wparam);
      if (!state) return 0;
      if (state->files) {
        state->files->Command(hwnd,id,HIWORD(wparam));
        if (id==IDOK && state->files->selected.empty()) return 0;
      }
      if(state->agenda && (id==91 || id==92) && HIWORD(wparam)==BN_CLICKED){
        auto& s=*state;
        s.dateIndex=id-90;
        if(size_t(s.dateIndex)>=s.controls.size())return 0;
        auto edit=s.controls[s.dateIndex];
        wchar_t old[64]{};GetWindowTextW(edit,old,64);
        SYSTEMTIME now{};GetLocalTime(&now);
        if(swscanf_s(old,L"%4d-%2d-%2d",&s.year,&s.month,&s.day)!=3 ||
           s.year<1601 || s.year>9999 || s.month<1 || s.month>12 || s.day<1 || s.day>31){
          s.year=now.wYear;s.month=now.wMonth;s.day=now.wDay;
        }
        if(!s.monthPanel){
          s.monthPanel=CreateWindowExW(0,L"STATIC",L"",WS_CHILD|SS_NOTIFY|WS_CLIPSIBLINGS,
            0,0,1,1,hwnd,nullptr,GetModuleHandleW(nullptr),nullptr);
          if (s.layered && !ui::RedirectNativeChild(s.monthPanel)) UseOpaqueSheet(s);
          SetWindowSubclass(s.monthPanel,MonthPanelProc,1,reinterpret_cast<DWORD_PTR>(state));
        }
        RECT r{};GetClientRect(hwnd,&r);
        int width=std::min<int>(r.right,Scale(s.dpi,254)),height=std::min<int>(r.bottom,Scale(s.dpi,216));
        auto row=s.rows[s.dateIndex];
        SetWindowPos(s.monthPanel,HWND_TOP,std::max<int>(0,row.right-width),
          std::min<int>(row.bottom,r.bottom-height),width,height,SWP_SHOWWINDOW);
        auto radius=Scale(s.dpi,20);
        HRGN shape=ui::BezierRegion(0,0,width,height,radius,radius);
        if(shape && !SetWindowRgn(s.monthPanel,shape,TRUE))DeleteObject(shape);
        SetFocus(s.monthPanel);InvalidateRect(s.monthPanel,nullptr,FALSE);
        return 0;
      }
      if (state->agenda && (id==81 || id==82)) {
        if (!state->quick && state->reminder==(id==82)) return 0;
        Collect(state);
        state->answer=state->quick?(id==82?IDNO:IDYES):IDRETRY;
        DestroyWindow(hwnd);
        return 0;
      }
      if (state->alarm && id >= 201 && id <= 207 &&
          HIWORD(wparam) == BN_CLICKED) {
        auto& days = (*state->fields)[1].value;
        wchar_t key = static_cast<wchar_t>(L'0' + id - 201);
        auto pos = days.find(key);
        if (pos == std::wstring::npos)
          days += key;
        else
          days.erase(pos, 1);
        SetWindowTextW(state->controls[1], days.c_str());
        InvalidateRect(state->days[id - 201], nullptr, TRUE);
        return 0;
      }
      const auto index = static_cast<size_t>(id - kFirstEdit);
      if (index < state->combo.size() && state->combo[index] &&
          HIWORD(wparam) == BN_CLICKED) {
        auto& field = (*state->fields)[index];
        std::vector<ui::MenuItem> items;
        int number = 0;
        for (const auto& option : field.choices)
          items.push_back(
              {option, L"", ++number, false, option == field.value});
        RECT bounds{};
        GetWindowRect(state->controls[index], &bounds);
        ui::PopupMenu menu;
        const int result = menu.Show(hwnd, {bounds.left, bounds.bottom},
                                     std::move(items), !state->light);
        if (result > 0 && static_cast<size_t>(result) <= field.choices.size()) {
          field.value = field.choices[result - 1];
          SetWindowTextW(state->controls[index], field.value.c_str());
        }
        return 0;
      }
      if (HIWORD(wparam)==EN_CHANGE && !state->validation_error.empty()) {
        state->validation_error.clear();
        InvalidateRect(hwnd,nullptr,FALSE);
      }
      if (state->list && id == kFirstEdit && HIWORD(wparam) == EN_CHANGE)
        FilterList(state);
      if (state->list && id == 90 && (HIWORD(wparam) == LBN_DBLCLK))
        PostMessageW(hwnd, WM_COMMAND, IDOK, 0);
      if (id==91 && state->destination) {
        state->answer=1003;
        DestroyWindow(hwnd);
        return 0;
      }
      if (id == IDNO) {
        state->answer = IDNO;
        DestroyWindow(hwnd);
        return 0;
      }
      if (id == kOkButton) {
        if (state->agenda && !state->quick && GetWindowTextLengthW(state->controls[0])==0) {
          SetFocus(state->controls[0]);
          return 0;
        }
        if (state->list) {
          auto row = SendMessageW(state->list, LB_GETCURSEL, 0, 0);
          if (row < 0) return 0;
          state->answer = 1000 + static_cast<int>(SendMessageW(
                                     state->list, LB_GETITEMDATA, row, 0));
          DestroyWindow(hwnd);
          return 0;
        }
        if (state->validate) {
          Collect(state);
          state->validation_error=state->validate(*state->fields);
          if (!state->validation_error.empty()) {
            InvalidateRect(hwnd,nullptr,FALSE);
            return 0;
          }
        }
        state->answer = state->kind == MB_YESNO || state->kind == MB_YESNOCANCEL
                            ? IDYES
                            : IDOK;
        if (state) {
          Collect(state);
          state->accepted = true;
          state->finished = true;
        }
        DestroyWindow(hwnd);
        return 0;
      }
      if (id == kCancelButton) {
        if (state) {
          state->accepted = false;
          state->finished = true;
        }
        DestroyWindow(hwnd);
        return 0;
      }
      return 0;
    }
    case WM_KEYDOWN:
      if (wparam == VK_ESCAPE) {
        if (state) {
          state->accepted = false;
          state->finished = true;
        }
        DestroyWindow(hwnd);
        return 0;
      }
      if (wparam == VK_RETURN && GetKeyState(VK_CONTROL) >= 0) {
        if (state && !state->multiline.empty() && state->multiline[0]) return 0;
        PostMessageW(hwnd, WM_COMMAND, MAKEWPARAM(kOkButton, BN_CLICKED), 0);
        return 0;
      }
      return 0;
    case WM_CLOSE:
      if (state) {
        state->accepted = false;
        state->finished = true;
      }
      DestroyWindow(hwnd);
      return 0;
    case WM_NCDESTROY:
      if (state) state->move_frames.Reset(hwnd);
      KillTimer(hwnd,606);
      RemovePropW(hwnd,L"DW.GaussianSheet");
      RemovePropW(hwnd, L"DW.Light");
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      if (state) state->hwnd = nullptr;
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

}  // namespace

// 位置变化与壁纸通知共用一笔待绘请求。绘制时读取最新坐标，原生输入框不随底图重绘。
void RequestSheetFrame(HWND hwnd) {
  auto* state=static_cast<DialogState*>(GetPropW(hwnd,L"DW.GaussianSheet"));
  if (!state) return;
  if (state->moving && state->layered) {
    state->move_frames.Request(hwnd);
    return;
  }
  RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_NOERASE|
               (state->layered ? RDW_NOCHILDREN : RDW_ALLCHILDREN));
}

static int RunSheet(HWND owner, const std::wstring& title,
                    std::vector<InputField>* fields,
                    const std::wstring& message, UINT flags,
                    const std::vector<std::wstring>* options = nullptr, AttachmentBrowser* files = nullptr, int agenda=0, RECT* anchor=nullptr,bool savePrompt=false,
                    FormValidation validate=nullptr,int navigation=0) {
  // 桌面组件的根窗口属于 Explorer，模态对话框不能禁用外部桌面。
  if (owner) {
    DWORD root_pid = 0;
    GetWindowThreadProcessId(GetAncestor(owner, GA_ROOT), &root_pid);
    if (root_pid != GetCurrentProcessId() || !IsWindowVisible(owner)) owner = nullptr;
  }
  std::call_once(g_register_once, [] {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = DialogProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = nullptr;
    window_class.lpszClassName = kDialogClass;
    RegisterClassExW(&window_class);
  });
  DialogState state;
  state.agenda=agenda!=0;
  state.quick=agenda==1;
  state.reminder=agenda==3 || agenda==5;
  state.creating=agenda>0 && agenda<4;
  state.fields = fields;
  state.files = files;
  state.options = options;
  state.validate=validate;
  state.directory=navigation>=3;
  state.destination=navigation==4;
  state.city = options && (title == i18n::TW(i18n::S::kClockWindowChooseCity) || title == i18n::TW(i18n::S::kClockWindowNearbyCitiesAndTimeZones));
  state.message = message;
  state.kind = flags & MB_TYPEMASK;
  if (state.kind == MB_YESNO) state.answer = IDNO;
  state.light = owner && IsWindowVisible(owner) ? GetPropW(owner,L"DW.Light")!=nullptr : sheetLight;
  state.alarm =
      (title == i18n::TW(i18n::S::kClockWindowAddAlarm) || title == i18n::TW(i18n::S::kClockWindowEditAlarm)) && fields->size() == 5;
  const ui_standard::SheetStyle sheet_style(ui::LoadTokensOnce({},nullptr),state.light);
  const auto rgb=[](ui::Color c){return RGB(int(c.r*255+.5f),int(c.g*255+.5f),int(c.b*255+.5f));};
  state.corner=sheet_style.corner; state.button=sheet_style.button; state.spacing=sheet_style.spacing;
  state.background_color=rgb(sheet_style.palette.window);
  state.edit_color=state.city?state.background_color:rgb(sheet_style.palette.control);
  state.text_color=rgb(sheet_style.palette.text);
  state.muted_color=rgb(sheet_style.palette.secondary);
  state.border_color=rgb(sheet_style.palette.border);
  state.accent_color=state.alarm?RGB(235,121,20):rgb(sheet_style.palette.accent);
  if (state.agenda) {
    state.accent_color=RGB(248,55,61);
    state.background_color=state.light?RGB(237,246,249):RGB(27,35,39);
    state.edit_color=state.light?RGB(250,253,255):RGB(35,43,47);
    state.border_color=state.light?RGB(209,221,229):RGB(55,64,68);
  }
  state.background = CreateSolidBrush(state.background_color);
  state.edit_background = CreateSolidBrush(state.edit_color);
  state.dpi = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
  if (state.dpi == 0) state.dpi = 96;

  int height = Scale(state.dpi, validate?130:112);
  for (const auto& field : *fields) {
    height += Scale(state.dpi, field.multiline ? 118 : 49);
  }
  height = std::max(height, Scale(state.dpi, 166));
  RECT work{};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  RECT owner_rect{};
  if (owner) GetWindowRect(owner, &owner_rect);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  if (GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mi))
    work = mi.rcWork;
  const int width = std::min<int>(work.right-work.left, Scale(state.dpi, files ? 880 : state.directory ? 530 : state.city ? 620 : state.quick?320:state.agenda?388:412));
  if (!message.empty())
    height = Scale(
        state.dpi,
        140 + static_cast<int>(std::min<size_t>(12, message.size() / 21)) * 22);
  if (state.agenda) height=Scale(state.dpi,state.quick?166:104+38*(1+(state.creating?11:int(fields->size()))));
  if (state.alarm) height = Scale(state.dpi, 375);
  if (files) height = Scale(state.dpi, 610);
  if (options) height = Scale(state.dpi, state.city ? 680 : 570);
  height = std::min(height, static_cast<int>(work.bottom - work.top));
  int left =
      owner && owner_rect.right > owner_rect.left
          ? owner_rect.left + ((owner_rect.right - owner_rect.left) - width) / 2
          : work.left + (work.right - work.left - width) / 2;
  left = std::clamp(left, static_cast<int>(work.left),
                    std::max<int>(work.left, work.right - width));
  int top =
      std::clamp<int>(owner ? (owner_rect.top + owner_rect.bottom - height) / 2
                            : work.top + (work.bottom - work.top - height) / 2,
                      work.top, work.bottom - height);
  if (state.agenda) {
    POINT p{};
    if (GetCursorPos(&p) && PtInRect(&work,p)) {
      const int gap=Scale(state.dpi,14);
      left=std::clamp<int>(state.quick?p.x-width/2:p.x+width+gap<work.right?p.x+gap:p.x-gap-width,
                           work.left,work.right-width);
      top=std::clamp<int>(state.quick?p.y+gap:p.y-height/2,work.top,work.bottom-height);
    }
  }
  // 同一轮创建仅取一次锚点，两种表单共享外框与工作区限制。
  if (anchor) {
    if (anchor->right>anchor->left) {
      left=std::clamp<int>(anchor->left,work.left,work.right-width);
      top=std::clamp<int>(anchor->top,work.top,work.bottom-height);
    }
    *anchor={left,top,left+width,top+height};
  }
  HWND hwnd =
      CreateWindowExW(WS_EX_CONTROLPARENT | WS_EX_LAYERED, kDialogClass, title.c_str(),
                      WS_POPUP | WS_CLIPCHILDREN, left, top, width, height,
                      owner, nullptr, GetModuleHandleW(nullptr), &state);
  if (!hwnd) {
    DeleteObject(state.background);
    DeleteObject(state.edit_background);
    return IDCANCEL;
  }
  if (state.light) SetPropW(hwnd, L"DW.Light", reinterpret_cast<HANDLE>(1));

  BOOL dark_title = !state.light;
  DwmSetWindowAttribute(hwnd, 20, &dark_title, sizeof(dark_title));
  HFONT font = CreateFontW(
      -MulDiv(10, static_cast<int>(state.dpi), 72), 0, 0, 0, FW_NORMAL, FALSE,
      FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei");
  state.font = font;
  for (size_t i = 0; i < fields->size(); ++i) {
    HWND label =
        CreateWindowExW(0, L"STATIC", (*fields)[i].label.c_str(),
                        WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd,
                        nullptr, GetModuleHandleW(nullptr), nullptr);
    HWND control = nullptr;
    const bool is_combo = !(*fields)[i].choices.empty();
    if (is_combo) {
      const auto& field = (*fields)[i];
      const auto& value =
          field.value.empty() ? field.choices.front() : field.value;
      control = CreateWindowExW(
          0, L"BUTTON", value.c_str(),
          WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
          reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFirstEdit + i)),
          GetModuleHandleW(nullptr), nullptr);
    } else {
      const DWORD style =
          WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_LEFT | ((*fields)[i].password?ES_PASSWORD:0) |
          ((*fields)[i].multiline
               ? (ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | ES_NOHIDESEL)
               : ES_AUTOHSCROLL);
      control = CreateWindowExW(
          0, L"EDIT", (*fields)[i].value.c_str(), style, 0, 0, 0, 0, hwnd,
          reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFirstEdit + i)),
          GetModuleHandleW(nullptr), nullptr);
    }
    if(state.agenda && !state.quick && (i==1 || i==2) && !is_combo){
      const bool time=state.reminder && i==2;
      SendMessageW(control,EM_SETLIMITTEXT,time?5:state.reminder?10:16,0);
      SendMessageW(control,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(time?L"HH:mm":state.reminder?L"yyyy-MM-dd":L"yyyy-MM-dd HH:mm"));
      if(!time){
        auto& b=state.dateButtons[i-1];
        b=CreateWindowExW(0,L"BUTTON",L"⌄",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,
            0,0,1,1,hwnd,reinterpret_cast<HMENU>(static_cast<INT_PTR>(90+i)),GetModuleHandleW(nullptr),nullptr);
        SendMessageW(b,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
      }
    }
    if (!label || !control) {
      DestroyWindow(hwnd);
      DeleteObject(font);
      DeleteObject(state.background);
      DeleteObject(state.edit_background);
      return IDCANCEL;
    }
    SendMessageW(label, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    if (!is_combo)
      SendMessageW(control, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                   MAKELPARAM(9, 9));
    state.labels.push_back(label);
    state.controls.push_back(control);
    state.combo.push_back(is_combo);
    state.multiline.push_back((*fields)[i].multiline);
  }
  state.ok = CreateWindowExW(
      0, L"BUTTON", Utf8ToUtf16(i18n::T(i18n::S::kCommonOk)).c_str(),
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kOkButton)),
      GetModuleHandleW(nullptr), nullptr);
  state.cancel = CreateWindowExW(
      0, L"BUTTON", Utf8ToUtf16(i18n::T(i18n::S::kCommonCancel)).c_str(),
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCancelButton)),
      GetModuleHandleW(nullptr), nullptr);
  if (state.ok)
    SendMessageW(state.ok, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
  if (state.cancel) {
    SendMessageW(state.cancel, WM_SETFONT, reinterpret_cast<WPARAM>(font),
                 TRUE);
  }
  if (state.destination) {
    state.third=CreateWindowExW(0,L"BUTTON",options->at(3).c_str(),WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,
        0,0,0,0,hwnd,reinterpret_cast<HMENU>(static_cast<INT_PTR>(91)),GetModuleHandleW(nullptr),nullptr);
    SendMessageW(state.third,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
  }
  if (options && !state.controls.empty()) {
    state.list = CreateWindowExW(
        0, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | LBS_NOTIFY | WS_TABSTOP |
            LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
        Scale(state.dpi, 12), Scale(state.dpi, 100),
        width - Scale(state.dpi, 24), height - Scale(state.dpi, 156), hwnd,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(90)),
        GetModuleHandleW(nullptr), nullptr);
    SendMessageW(state.list, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    SendMessageW(state.list, LB_SETITEMHEIGHT, 0, Scale(state.dpi, 30));
    SetWindowSubclass(state.list,CityListProc,1,reinterpret_cast<DWORD_PTR>(&state));
    if (state.city) {
      SendMessageW(state.controls[0],0x1501,TRUE,reinterpret_cast<LPARAM>(i18n::TW(i18n::S::kUiSearch)));
      SendMessageW(state.list,LB_SETITEMHEIGHT,0,Scale(state.dpi,24));
    }
    FilterList(&state);
  }
  if (state.kind == MB_OK) ShowWindow(state.cancel, SW_HIDE);
  if (state.alarm && state.controls.size() == 5) {
    SetWindowTextW(state.ok, i18n::TW(i18n::S::kDraftSave));
    state.clock_font =
        CreateFontW(-Scale(state.dpi, 40), 0, 0, 0, FW_NORMAL, 0, 0, 0,
                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                    CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    SendMessageW(state.controls[0], WM_SETFONT,
                 reinterpret_cast<WPARAM>(state.clock_font), TRUE);
    SendMessageW(state.controls[0], EM_SETLIMITTEXT, 5, 0);
    for (int day = 0; day < 7; ++day) {
      const std::wstring_view days=i18n::TW(i18n::S::kInputDialogSmtwtfs);
      wchar_t label[2] = {size_t(day)<days.size()?days[day]:wchar_t(L'1'+day), 0};
      state.days[day] = CreateWindowExW(
          0, L"BUTTON", label,
          WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
          reinterpret_cast<HMENU>(static_cast<INT_PTR>(201 + day)),
          GetModuleHandleW(nullptr), nullptr);
      SendMessageW(state.days[day], WM_SETFONT, reinterpret_cast<WPARAM>(font),
                   TRUE);
    }
  }
  if (state.kind == MB_YESNO || state.kind == MB_YESNOCANCEL) {
    SetWindowTextW(state.ok, i18n::TW(i18n::S::kInputDialogYes));
    if (state.kind == MB_YESNO)
      SetWindowTextW(state.cancel, i18n::TW(i18n::S::kInputDialogNo));
    else {
      state.third = CreateWindowExW(
          0, L"BUTTON", i18n::TW(i18n::S::kInputDialogNo),
          WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
          reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDNO)),
          GetModuleHandleW(nullptr), nullptr);
      SendMessageW(state.third, WM_SETFONT, reinterpret_cast<WPARAM>(font),
                   TRUE);
    }
  }
  if (state.third && savePrompt) {
    SetWindowTextW(state.ok,i18n::TW(i18n::S::kInputDialogSaveClose));
    SetWindowTextW(state.third,i18n::TW(i18n::S::kInputDialogDiscard));
    SetWindowTextW(state.cancel,i18n::TW(i18n::S::kCommonCancel));
  }
  if (state.agenda) {
    SetWindowTextW(state.ok,state.quick?i18n::TW(i18n::S::kSheetContinue):i18n::TW(i18n::S::kAtlasPanelDone));
    if (state.creating) {
      for (int i=0;i<2;++i) {
        auto label=state.quick?(i?i18n::TW(i18n::S::kInputDialogNewReminder):i18n::TW(i18n::S::kInputDialogNewEvent)):(i?i18n::TW(i18n::S::kTodoWindowTitle):i18n::TW(i18n::S::kTypeSchedule));
        state.tabs[i]=CreateWindowExW(0,L"BUTTON",label,WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,
          0,0,0,0,hwnd,reinterpret_cast<HMENU>(INT_PTR(81+i)),GetModuleHandleW(nullptr),nullptr);
        SendMessageW(state.tabs[i],WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
      }
    }
    SendMessageW(state.controls.front(),EM_SETCUEBANNER,TRUE,
        reinterpret_cast<LPARAM>(state.quick?i18n::TW(i18n::S::kInputDialogQuickEventMovieFridayAt):state.reminder?i18n::TW(i18n::S::kInputDialogNewReminder2):i18n::TW(i18n::S::kInputDialogNewEvent)));
  }
  if (files) {
    files->Init(hwnd,state.dpi,font,state.controls[0],state.ok);
    for (auto box:files->boxes)
      SetWindowSubclass(box,CityListProc,1,reinterpret_cast<DWORD_PTR>(&state));
  }
  Layout(&state);
  for (HWND child=GetWindow(hwnd,GW_CHILD); child; child=GetWindow(child,GW_HWNDNEXT)) {
    wchar_t cls[32]{};
    GetClassNameW(child,cls,ARRAYSIZE(cls));
    if (!_wcsicmp(cls,L"BUTTON")) {
      state.buttons.push_back(child);
    } else if ((GetWindowLongPtrW(child,GWL_STYLE)&WS_VISIBLE) && !ui::RedirectNativeChild(child)) {
      UseOpaqueSheet(state);
      break;
    }
  }
  if (!state.controls.empty()) {
    if (!state.combo[0]) {
      SendMessageW(state.controls[0], EM_SETSEL, 0, -1);
    }
    SetFocus(state.controls[0]);
  }
  // 子表单位于父窗口上方，遮罩不截获鼠标，不影响其他应用或任务栏。
  if(sheetMaterial!="solid") {
    SetPropW(hwnd,L"DW.GaussianSheet",reinterpret_cast<HANDLE>(&state));
    CaptureSheetMonitor(state,MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST));
  }
  HWND shade = nullptr;
  if (owner && !state.agenda &&
      owner_rect.right - owner_rect.left > width &&
      owner_rect.bottom - owner_rect.top > height) {
    const int w = owner_rect.right - owner_rect.left,
              h = owner_rect.bottom - owner_rect.top;
    shade = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
        L"STATIC", L"", WS_POPUP | SS_BLACKRECT, owner_rect.left,
        owner_rect.top, w, h, owner, nullptr, GetModuleHandleW(nullptr),
        nullptr);
    if (shade) {
      const auto d = Scale(state.dpi, 42);
      HRGN r = ui::BezierRegion(0, 0, w, h, d, d);
      if (r && !SetWindowRgn(shade, r, FALSE)) DeleteObject(r);
      const auto& tokens = ui::LoadTokensOnce(
          path::ExecutableDirectory() / L"resources" / L"design_tokens.json", nullptr);
      state.shadeMs=ui::MotionDuration(tokens.motion.toggle_ms);
      if(state.shadeMs &&
         SetTimer(hwnd,606,16,nullptr)) {
        state.animatedShade=shade;
        state.shadeStart=GetTickCount64();
      }
      SetLayeredWindowAttributes(shade, 0, state.animatedShade?0:96, LWA_ALPHA);
      ShowWindow(shade, SW_SHOWNOACTIVATE);
    }
  }
  const bool enable_owner = owner && IsWindowEnabled(owner);
  if (enable_owner) EnableWindow(owner, FALSE);
  ShowWindow(hwnd, SW_SHOW);
  SetForegroundWindow(hwnd);
  SetFocus(state.controls.empty()
               ? ((flags & MB_DEFMASK) ? state.cancel : state.ok)
               : state.controls[0]);
  // 焦点落在独立编辑框时，系统可能只请求子窗口首绘。
  RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW|RDW_ALLCHILDREN);
  MSG msg{};
  while (IsWindow(hwnd)) {
    const BOOL result = GetMessageW(&msg, nullptr, 0, 0);
    if (result <= 0) {
      // 宿主退出时同步销毁窗口，避免消息回调继续访问栈上的表单状态。
      if (IsWindow(hwnd)) DestroyWindow(hwnd);
      if (result == 0) PostQuitMessage(static_cast<int>(msg.wParam));
      break;
    }
    if (msg.message==WM_LBUTTONDOWN && state.keyboard_focus) {
      state.keyboard_focus=false;
      InvalidateRect(hwnd,nullptr,FALSE);
    }
    if (msg.message==WM_KEYDOWN && (msg.wParam==VK_TAB ||
        (msg.wParam>=VK_LEFT && msg.wParam<=VK_DOWN))) state.keyboard_focus=true;
    if (state.city && msg.hwnd == state.list && msg.message == WM_LBUTTONUP && !GetPropW(state.list,L"DW.Thumb")) {
      auto hit = SendMessageW(state.list,LB_ITEMFROMPOINT,0,msg.lParam);
      RECT row{};
      if (!HIWORD(hit) && SendMessageW(state.list,LB_GETITEMRECT,LOWORD(hit),reinterpret_cast<LPARAM>(&row)) != LB_ERR
          && PtInRect(&row,POINT{GET_X_LPARAM(msg.lParam),GET_Y_LPARAM(msg.lParam)}))
        PostMessageW(hwnd, WM_COMMAND, IDOK, 0);
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && state.list &&
        msg.hwnd == state.controls[0]) {
      PostMessageW(hwnd, WM_COMMAND, IDOK, 0);
      continue;
    }
    if(state.monthPanel && IsWindowVisible(state.monthPanel)){
      if(msg.message==WM_LBUTTONDOWN && msg.hwnd!=state.monthPanel)
        ShowWindow(state.monthPanel,SW_HIDE);
      if(msg.message==WM_KEYDOWN && msg.hwnd==state.monthPanel){
        DispatchMessageW(&msg);continue;
      }
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
      PostMessageW(hwnd, WM_CLOSE, 0, 0);
      continue;
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
        msg.hwnd != state.ok && msg.hwnd != state.cancel &&
        msg.hwnd != state.third &&
        ((GetWindowLongPtrW(msg.hwnd, GWL_STYLE) & ES_MULTILINE) == 0 ||
         GetKeyState(VK_CONTROL) < 0)) {
      PostMessageW(hwnd, WM_COMMAND, IDOK, 0);
      continue;
    }
    if (!IsDialogMessageW(hwnd, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  if (shade) DestroyWindow(shade);
  if (enable_owner) {
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
  }
  if (state.clock_font) DeleteObject(state.clock_font);
  DeleteObject(state.font);
  if (state.background) DeleteObject(state.background);
  if (state.edit_background) DeleteObject(state.edit_background);
  return state.answer;
}

int AgendaSheet(HWND owner,std::vector<InputField>* fields,bool reminder,bool quick,bool creating,RECT* anchor) {
  return RunSheet(owner,quick?i18n::TW(i18n::S::kUiNew):reminder?i18n::TW(i18n::S::kTodoWindowTitle):i18n::TW(i18n::S::kTypeSchedule),fields,L"",MB_OKCANCEL,
                  nullptr,nullptr,quick?1:(creating?2:4)+(reminder?1:0),anchor);
}

bool ShowInputDialog(HWND owner, const std::wstring& title,
                     std::vector<InputField>* fields,FormValidation validate) {
  if (!fields || fields->empty()) return false;
  auto copy = *fields;
  if (RunSheet(owner, title, &copy, L"", MB_OKCANCEL,nullptr,nullptr,0,nullptr,false,validate) != IDOK) return false;
  *fields = std::move(copy);
  return true;
}

int PickItem(HWND owner, const std::wstring& title,
             const std::vector<std::wstring>& options) {
  std::vector<InputField> fields{{i18n::TW(i18n::S::kUiSearch), L""}};
  int id = RunSheet(owner, title, &fields, L"", MB_OKCANCEL, &options);
  return id >= 1000 ? id - 1000 : -1;
}

// 文件浏览使用与城市选择相同的搜索列表。只在明确选定后向调用方写回路径。
bool PickNoteAttachment(HWND owner,bool media,std::wstring* selected) {
  AttachmentBrowser browser;
  browser.media=media;
  std::vector<InputField> fields{{i18n::TW(i18n::S::kUiSearch),L""}};
  if (RunSheet(owner,i18n::TW(i18n::S::kInputDialogAttachFile),&fields,L"",MB_OKCANCEL,nullptr,&browser)!=IDOK ||
      browser.selected.empty()) return false;
  *selected=browser.selected.wstring();
  return true;
}

bool PickFile(OPENFILENAMEW* request, bool save, bool folder) {
  namespace fs = std::filesystem;
  const auto owner = request->hwndOwner;
  wchar_t home[MAX_PATH]{};
  if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr,
                              SHGFP_TYPE_CURRENT, home)))
    return false;
  fs::path dir = home;
  const auto original = fs::path(request->lpstrFile).filename().native();
  for (;;) {
    std::vector<std::wstring> labels{i18n::TW(i18n::S::kInputDialogUp), i18n::TW(i18n::S::kInputDialogGoToPath),
                                     i18n::TW(i18n::S::kInputDialogComputerAndDrives)};
    if (save || folder)
      labels.push_back(folder ? i18n::TW(i18n::S::kInputDialogChooseThisFolder) : i18n::TW(i18n::S::kInputDialogSaveHere));
    const int first = static_cast<int>(labels.size());
    std::vector<std::pair<bool, std::wstring>> rows;
    std::error_code ec;
    for (fs::directory_iterator
             it(dir, fs::directory_options::skip_permission_denied, ec),
         end;
         !ec && it != end && rows.size() < 10000; it.increment(ec)) {
      std::error_code err;
      const bool directory = it->is_directory(err);
      if (!err && (directory || (!folder && it->is_regular_file(err))))
        rows.emplace_back(!directory, it->path().filename().native());
    }
    std::sort(rows.begin(), rows.end());
    for (const auto& [file, name] : rows)
      labels.push_back((file ? L"   " : L"▸  ") + name);
    std::vector<InputField> search{{i18n::TW(i18n::S::kUiSearch), L""}};
    int id=RunSheet(owner,dir.native(),&search,L"",MB_OKCANCEL,&labels,nullptr,0,nullptr,
                    false,nullptr,first)-1000;
    if (id < 0) return false;
    if (id == 0) {
      dir = dir.parent_path();
      continue;
    }
    if (id == 2) {
      std::vector<std::wstring> drives;
      DWORD mask = GetLogicalDrives();
      for (int i = 0; i < 26; ++i)
        if (mask & (1u << i))
          drives.push_back(std::wstring(1, static_cast<wchar_t>(L'A' + i)) +
                           L":\\");
      int drive = PickItem(owner, i18n::TW(i18n::S::kInputDialogComputer), drives);
      if (drive >= 0) dir = drives[drive];
      continue;
    }
    fs::path result = dir;
    if (id == 1 || (save && id == 3)) {
      std::vector<InputField> fields{
          {id == 1 ? i18n::TW(i18n::S::kInputDialogFolderOrFullFilePath) : i18n::TW(i18n::S::kInputDialogFileName),
           id == 1 ? dir.native() : original}};
      if (!ShowInputDialog(owner, id == 1 ? i18n::TW(i18n::S::kInputDialogGo) : i18n::TW(i18n::S::kDraftSave), &fields) ||
          fields.front().value.empty())
        continue;
      result /= fields.front().value;
      if (fs::is_directory(result, ec)) {
        dir = result;
        continue;
      }
    } else if (id >= first) {
      const auto& [file, name] = rows[id - first];
      if (!file) {
        dir /= name;
        continue;
      }
      result /= name;
    }
    if (save && !result.has_extension() && request->lpstrDefExt)
      result.replace_extension(request->lpstrDefExt);
    if (result.native().size() >= request->nMaxFile ||
        !fs::is_directory(result.parent_path(), ec) ||
        (!save && !(folder ? fs::is_directory(result, ec)
                           : fs::is_regular_file(result, ec)))) {
      ShowAlert(owner, i18n::TW(i18n::S::kInputDialogPathTooLongOrUnavailable), i18n::TW(i18n::S::kLaunchIconFile), MB_OK);
      continue;
    }
    if (save && fs::exists(result, ec) &&
        ShowAlert(owner, i18n::TW(i18n::S::kInputDialogReplaceTheExistingFile), i18n::TW(i18n::S::kDraftSave),
                  MB_YESNO | MB_DEFBUTTON2) != IDYES)
      continue;
    wcscpy_s(request->lpstrFile, request->nMaxFile, result.c_str());
    return true;
  }
}

// 独立原生编辑控件宿主的无边框标题栏，保留缩放和键盘关闭。
bool HandleUtilityFrame(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                        LRESULT* result) {
  const auto scale = [&](int n) {
    return MulDiv(n, GetDpiForWindow(hwnd), 96);
  };
  RECT r{};
  GetClientRect(hwnd, &r);
  *result = 0;
  switch (msg) {
    case WM_NCCALCSIZE:
      *result=ui::HandleNcCalcSize(hwnd,wp,lp);
      return true;
    case WM_NCPAINT:
      return true;
    case WM_DRAWITEM: {
      auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
      if (!item || item->CtlType != ODT_BUTTON) return false;
      auto dc = item->hDC;
      int save = SaveDC(dc);
      auto brush = GetStockObject(DC_BRUSH);
      SelectObject(dc, brush);
      SelectObject(dc, GetStockObject(NULL_PEN));
      SetDCBrushColor(dc, kDialogBackground);
      RECT box = item->rcItem;
      FillRect(dc, &box, static_cast<HBRUSH>(brush));
      SetDCBrushColor(
          dc, item->itemState & ODS_SELECTED ? kDialogAccent : RGB(60, 64, 67));
      ui::DrawBezierBox(dc, 0, 0, box.right, box.bottom, scale(12), scale(12));
      wchar_t label[128]{};
      GetWindowTextW(item->hwndItem, label, 128);
      SetTextColor(dc, kDialogText);
      SetBkMode(dc, TRANSPARENT);
      DrawTextW(dc, label, -1, &box,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
      RestoreDC(dc, save);
      *result = TRUE;
      return true;
    }
    case WM_NCACTIVATE:
    case WM_ERASEBKGND:
      *result = 1;
      return true;
    case WM_SIZE: {
      if (wp == SIZE_MINIMIZED) return false;
      const int d = scale(36);
      HRGN shape = IsZoomed(hwnd) ? nullptr
                                  : ui::BezierRegion(0, 0, r.right, r.bottom, d, d);
      if (!SetWindowRgn(hwnd, shape, TRUE) && shape) DeleteObject(shape);
      return false;
    }
    case WM_NCHITTEST: {
      POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ScreenToClient(hwnd, &pt);
      int edge = scale(6);
      *result = pt.x > r.right - edge && pt.y > r.bottom - edge ? HTBOTTOMRIGHT
                : pt.x < edge                                   ? HTLEFT
                : pt.x > r.right - edge                         ? HTRIGHT
                : pt.y > r.bottom - edge                        ? HTBOTTOM
                : pt.y < edge                                   ? HTTOP
                : pt.y < scale(42) && pt.x > scale(90)          ? HTCAPTION
                                                                : HTCLIENT;
      return true;
    }
    case WM_LBUTTONDOWN:
      if (GET_Y_LPARAM(lp) < scale(42) && GET_X_LPARAM(lp) < scale(90)) {
        int x = GET_X_LPARAM(lp);
        if (x < scale(36))
          PostMessageW(hwnd, WM_CLOSE, 0, 0);
        else
          ShowWindow(hwnd, x < scale(59)    ? SW_MINIMIZE
                           : IsZoomed(hwnd) ? SW_RESTORE
                                            : SW_MAXIMIZE);
        return true;
      }
      return false;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
      auto dc = reinterpret_cast<HDC>(wp);
      SetTextColor(dc, kDialogText);
      SetBkColor(dc, kDialogEdit);
      SetDCBrushColor(dc, kDialogEdit);
      *result = reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
      return true;
    }
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      auto dc = BeginPaint(hwnd, &paint);
      auto brush = GetStockObject(DC_BRUSH);
      SelectObject(dc, brush);
      SelectObject(dc, GetStockObject(NULL_PEN));
      SetDCBrushColor(dc, kDialogBackground);
      FillRect(dc, &r, static_cast<HBRUSH>(brush));
      for (int i = 0; i < 3; ++i) {
        SetDCBrushColor(dc, i == 0   ? RGB(255, 95, 87)
                            : i == 1 ? RGB(255, 190, 46)
                                     : RGB(40, 200, 64));
        ui::DrawEllipse(dc, scale(15 + i * 23), scale(14), scale(29 + i * 23),
                scale(28));
      }
      wchar_t title[128]{};
      GetWindowTextW(hwnd, title, 128);
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, kDialogText);
      r.bottom = scale(42);
      DrawTextW(dc, title, -1, &r,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
      EndPaint(hwnd, &paint);
      return true;
    }
  }
  return false;
}

int ShowAlert(HWND owner, const wchar_t* message, const wchar_t* title,
              UINT flags,bool savePrompt) {
  std::vector<InputField> fields;
  return RunSheet(owner, title ? title : i18n::TW(i18n::S::kAppTitle), &fields,
                  message ? message : L"", flags,nullptr,nullptr,0,nullptr,savePrompt);
}

}  // namespace dw::app
