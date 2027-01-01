// 系统监控。历史读操作只在切页及收到新快照时执行，绘制不查询设备。
#include "workspace/tools/monitor_window.h"

#include <algorithm>
#include <cmath>
#include <shellapi.h>
#include <windowsx.h>
#include "ui/menu.h"
#include <wincodec.h>
#include <atomic>
#include <sstream>
#include "i18n/localization.h"

#include "workspace/shared/input_dialog.h"
#include "common/path.h"
#include "common/strings.h"
#include "common/time_util.h"

#include "workspace/shared/workspace_rail.h"
namespace dw::app {
namespace {
using K = data::Key;
constexpr K metrics[] = {K::kCpuUsage, K::kMemoryUsage, K::kGpu,
                         K::kVram,     K::kDiskRead,    K::kDiskWrite,
                         K::kNetRx,    K::kNetTx,       K::kBatteryPercent};
const char* titles(int index) {
  constexpr i18n::S ids[]={i18n::S::kDataCpu,i18n::S::kMonitorWindowMemory,i18n::S::kMonitorWindowGpuEngine,i18n::S::kMonitorWindowDedicatedVram,i18n::S::kMonitorWindowDiskRead,i18n::S::kMonitorWindowDiskWrite,i18n::S::kMonitorWindowDownload,i18n::S::kMonitorWindowUpload,i18n::S::kTypeBattery,i18n::S::kDataProcesses,i18n::S::kMonitorWindowScreenTime,i18n::S::kMonitorWindowQuickControls};
  if(index==9) return i18n::T(i18n::S::kMonitorTaskManager);
  return i18n::T(ids[index]);
}
constexpr int64_t widths[] = {1000, 60000, 3600000};
constexpr int bins[] = {900, 1440, 168};
std::string Number(double v) {
  char text[64]{};
  std::snprintf(text, sizeof(text), "%.1f", v);
  return text;
}
std::string Value(double v, K key) {
  const std::string unit = data::KeyUnit(key);
  if (unit == "bytes") return Number(v / 1073741824.) + " GiB";
  if (unit == "B/s")
    return v < 1048576 ? Number(v / 1024.) + " KiB/s"
                       : Number(v / 1048576.) + " MiB/s";
  return Number(v) + unit;
}
}  // namespace
// 生命周期随宿主，界面和组件只在 UI 线程访问同一份记录。
static MonitorWindow* tracker=nullptr;
MonitorWindow::~MonitorWindow() { if (tracker==this) tracker=nullptr; }
void ToggleUsage() {
  if (!tracker) return;
  tracker->tracking_=!tracker->tracking_;
  tracker->last_=0;
  tracker->Sync(tracker->locked_);
  tracker->Flush();
}
// 手动分类与使用记录共用持久化文件，按历史记录中的程序名称匹配。
int UsageCategory(const std::string& name) {
    const auto lower=ToLowerAscii(name);
    if(tracker && tracker->categories_.contains(lower)) return tracker->categories_.at(lower);
    return lower=="wechat" || lower=="weixin" || lower=="qq" || lower=="teams" ||
       lower=="telegram" || lower=="outlook" ? 0 :
       lower=="code" || lower=="devenv" || lower=="codex" || lower=="winword" ||
       lower=="excel" || lower=="wps" || lower=="powerpnt" ? 1:2;
 }
void SetUsageCategory(const std::string& name,int category) {
  if(!tracker || category<0 || category>2 || name.empty() || name.find_first_of("\r\n")!=std::string::npos) return;
  tracker->categories_[ToLowerAscii(name)]=category;
  tracker->Flush();
}
UsageSummary ReadUsage(int ago) {
  UsageSummary out;
  const auto now=NowUnixMs();
  std::array<std::string,7> dates;
  for(int i=0;i<7;++i) dates[i]=FormatLocalDateTimeMs(now-(6-i)*86400000LL,false).substr(0,10);
  out.date=dates[6-std::clamp(ago,0,6)];
  if(!tracker) return out;
  out.enabled=tracker->tracking_;
  out.icons=tracker->icons_;
  std::map<std::string,int64_t> apps;
  for(const auto& [key,ms]:tracker->usage_) {
    if(key.size()<14) continue;
    const auto day=key.substr(0,10);
    auto it=std::find(dates.begin(),dates.end(),day);
    if(it==dates.end()) continue;
    out.week[it-dates.begin()]+=ms;
    if(day!=out.date) continue;
    const bool hourly=key.size()>16 && key[11]>='0' && key[11]<='2' && key[12]>='0' && key[12]<='9';
    auto name=key.substr(hourly?16:13);
    if(name.ends_with(".exe")) name.resize(name.size()-4);
    if(name.empty()) continue;
    const int category=UsageCategory(name);
    out.total+=ms;apps[name]+=ms;out.categories[category]+=ms;
    int hour=(key[11]-'0')*10+key[12]-'0';
    if(hourly && hour<24) out.hours[hour][category]+=ms;
  }
  out.apps.assign(apps.begin(),apps.end());
  std::stable_sort(out.apps.begin(),out.apps.end(),[](const auto& a,const auto& b){return a.second>b.second;});
  return out;
}
MonitorWindow::MonitorWindow(data::Service& source, system::AudioService* audio,
                             system::BrightnessService* brightness)
    : source_(source),
      audio_(audio),
      brightness_(brightness),
      file_(source.history_file.parent_path() / L"usage.tsv") {
  tracker=this;
  std::string pref;
  per_cpu_=path::ReadFileToString(file_.parent_path()/L"monitor-view.txt",16,&pref,nullptr) && pref=="cores";
  std::string bytes;
  if (!path::ReadFileToString(file_, 1024 * 1024, &bytes, nullptr)) return;
  std::istringstream in(bytes);
  int track = 0, hist = 1;
  if (!(in >> track >> hist)) return;
  tracking_ = track == 1;
  source_.history_enabled = hist != 0;
  int64_t duration = 0;
  std::string label;
  while (in >> duration && std::getline(in, label)) {
    if (label.ends_with('\r')) label.pop_back();
    if(label.size()>1 && duration>=-3 && duration<0)
      categories_[label.substr(1)]=int(-duration-1);
    if (label.size() > 1 && duration > 0 && duration <= 90000000)
      usage_[label.substr(1)] = duration;
  }
}
void MonitorWindow::Flush() {
  std::ostringstream out;
  out << tracking_ << " " << source_.history_enabled.load() << "\n";
  for (const auto& [name, group] : categories_)
    out << -1-group << "\t" << name << "\n";
  for (const auto& [label, duration] : usage_)
    out << duration << "\t" << label << "\n";
  std::string err;
  if (!path::WriteFileAtomic(file_, out.str(), &err)) status_ = err;
}
void MonitorWindow::Sync(bool locked) {
  if (locked || locked_) last_ = 0;
  locked_ = locked;
  if (!locked && tracking_)
    source_.Acquire("usage.local");
  else
    source_.Release("usage.local");
  if (!locked && hwnd() && visible() && !IsIconic(hwnd()))
    source_.Acquire("monitor.ui");
  else
    source_.Release("monitor.ui");
  if(page_==9 && !locked && visible() && !IsIconic(hwnd())) source_.Acquire("monitor.processes");
  else source_.Release("monitor.processes");
}
void MonitorWindow::OnCloseView() { source_.Release("monitor.ui");source_.Release("monitor.processes"); }
// 单个后台任务提取本地程序图标。路径只在任务运行期间持有，历史文件只记录进程名。
static std::shared_ptr<const scene::HostImage> LoadUsageIcon(const std::wstring& file) {
  if (file.size()<3 || file[1]!=L':' || GetDriveTypeW(file.substr(0,3).c_str())!=DRIVE_FIXED) return {};
  if (FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) return {};
  struct Apartment { ~Apartment(){ CoUninitialize(); } } apartment;
  SHFILEINFOW info{};
  if (!SHGetFileInfoW(file.c_str(),0,&info,sizeof(info),SHGFI_ICON|SHGFI_LARGEICON) || !info.hIcon) return {};
  Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
  Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
  Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
  if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))))
    factory->CreateBitmapFromHICON(info.hIcon,&bitmap);
  DestroyIcon(info.hIcon);
  UINT w=0,h=0;
  if (!bitmap || FAILED(bitmap->GetSize(&w,&h)) || !w || !h || w>128 || h>128 ||
      FAILED(factory->CreateFormatConverter(&converter)) ||
      FAILED(converter->Initialize(bitmap.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,
                                  nullptr,0,WICBitmapPaletteTypeCustom))) return {};
  static std::atomic_uint64_t serial{1ull<<54};
  auto image=std::make_shared<scene::HostImage>();
  image->id=serial++;
  image->width=w; image->height=h; image->pitch=w*4;
  image->bgra.resize(w*h*4);
  if (FAILED(converter->CopyPixels(nullptr,w*4,w*h*4,image->bgra.data()))) return {};
  return image;
}
// UI 线程非阻塞收取上一份结果，失败项也缓存，避免逐次采样重复调用外壳。
void MonitorWindow::RequestIcon(const std::string& name,const wchar_t* file) {
  if (pending_icon_.valid()) {
    if (pending_icon_.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
    try { icons_[icon_name_]=pending_icon_.get(); } catch (...) { icons_[icon_name_]={}; }
  }
  const auto key=name.ends_with(".exe")?name.substr(0,name.size()-4):name;
  if (key.empty() || icons_.contains(key)) return;
  if (icons_.size()>=128) icons_.erase(icons_.begin());
  icon_name_=key;
  try { pending_icon_=std::async(std::launch::async,LoadUsageIcon,std::wstring(file)); }
  catch (...) { icons_[key]={}; }
}
void MonitorWindow::Update(std::shared_ptr<const data::Snapshot> sample) {
  sample_ = std::move(sample);
  if (!sample_ || locked_) return;
  const auto now = sample_->timestamp_unix_ms;
  if (tracking_ && now > last_) {
    if (last_ > 0 && now > last_ && now - last_ < 3000) {
      DWORD pid = 0;
      GetWindowThreadProcessId(GetForegroundWindow(), &pid);
      HANDLE process =
          OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
      if (process) {
        wchar_t buf[1024]{};
        DWORD len = 1024;
        if (QueryFullProcessImageNameW(process, 0, buf, &len)) {
          const auto name =
              Utf16ToUtf8(std::filesystem::path(buf).filename().native());
          RequestIcon(name,buf);
          const auto day = FormatLocalDateTimeMs(now, false).substr(0, 13);
          LASTINPUTINFO activity{sizeof(LASTINPUTINFO),0};
          if (GetLastInputInfo(&activity) && GetTickCount()-activity.dwTime<300000 && !name.empty() &&
              name.find_first_of("\r\n\t") == std::string::npos)
            usage_[day + "   " + name] += now - last_;
          while (usage_.size() > 6000) usage_.erase(usage_.begin());
        }
        CloseHandle(process);
      }
    }
    last_ = now;
    if (now - save_ >= 30000) {
      Flush();
      save_ = now;
    }
  }
  if (hwnd() && visible() && !IsIconic(hwnd())) {
    auto values=sample_->logical_cpu;
    for(auto name:{"3D","Copy","VideoEncode","VideoDecode"}){
      auto it=sample_->engines.find(name);
      values.push_back(it==sample_->engines.end()?-1.:it->second);
    }
    if(!live_.empty() && (now<=live_.back().first || now-live_.back().first>4000 ||
                         values.size()!=live_.back().second.size())) live_.clear();
    live_.emplace_back(now,std::move(values));
    while(live_.size()>601 || now-live_.front().first>60000) live_.pop_front();
    if (page_ == 11) {
      if (audio_) audio_->Refresh();
      if (brightness_) brightness_->Refresh(nullptr);
    }
    Query();
  }
}
void MonitorWindow::Query() {
  if (page_ < 9) series_ = source_.history.Read(metrics[page_], scale_);
  Invalidate();
}
void MonitorWindow::OnLocaleChanged() {
  SetTitle(i18n::TW(i18n::S::kTypeData));
  OnResize();
}

void MonitorWindow::OnPaint(ui::Canvas& c) {
  const auto& p = theme().palette;
  const float w = body_rect().right, h = body_rect().bottom;
  const auto muted = p.secondary, ink = p.text, blue = p.accent;
  auto text = [&](std::string value, float x, float y, float right, float size,
                  ui::Color color, int weight = 400) {
    ui::TextStyle s;
    s.size = size;
    s.weight = weight;
    c.DrawTextUtf8(value, {x, y, right, y + 30}, s, color);
  };
  auto chip = [&](float x, float y, float width, const std::string& label,
                  bool active) {
    c.FillRoundRect({x, y, x + width, y + 30}, 10,
                    active ? ui::WithAlpha(blue, .23f) : p.hover);
    text(label, x + 12, y, x + width - 6, 12, active ? blue : ink, 600);
  };
  if(page_==9 && activity_) {PaintTasks(c);return;}
  PaintRail(c,{8,8,226,h-8},theme().dark);
  text(i18n::T(i18n::S::kTypeData), 24, 50, 220, 16, ink, 700);
  const float pitch = std::min(39.f, (h - 104) / 12);
  for (int i = 0; i < 12; ++i) {
    const float y = 86 + i * pitch;
    if (i == page_)
      c.FillRoundRect({16, y, 218, y + 32}, 9, ui::WithAlpha(blue, .18f));
    text(titles(i), 26, y, i<9?108.f:212.f, 13, ink, i == page_ ? 700 : 500);
    if (i < 9 && sample_) {
      auto* v = sample_->Get(metrics[i]);
      auto recent=sample_->history.find(metrics[i]);
      if(recent!=sample_->history.end() && recent->second.size()>1){
        const auto& points=recent->second;
        double peak=std::max(1.,*std::max_element(points.begin(),points.end()));
        if(std::string(data::KeyUnit(metrics[i]))=="%") peak=100;
        float dx=34.f/float(points.size()-1);
        for(size_t j=1;j<points.size();++j)
          c.DrawLine(106+dx*float(j-1),y+25-20*float(points[j-1]/peak),
                     106+dx*float(j),y+25-20*float(points[j]/peak),blue,1);
      }
      text(v && v->valid ? Value(v->value, metrics[i]) : "—", 145, y, 216, 10,
           muted);
    }
  }
  if(page_==9) {PaintTasks(c);return;}
  text(titles(page_), 258, 55, w - 20, 24, ink, 700);
  if (sample_)
    text(FormatLocalDateTimeMs(sample_->timestamp_unix_ms, false), 258, 88,
         w - 20, 12, muted);
  if (page_ >= 9) {
    float y = 132;
    int index = 0;
    if (page_ == 10) {
      chip(258, y, 120, tracking_ ? i18n::T(i18n::S::kMonitorWindowPauseTracking) : i18n::T(i18n::S::kMonitorWindowStartTracking), tracking_);
      chip(390, y, 120, i18n::T(i18n::S::kMonitorWindowClearHistory), false);
      text(i18n::T(i18n::S::kMonitorWindowDatesAppsAndForegroundTime), 258, 172,
           w - 20, 12, muted);
      y = 216;
      for (auto it = usage_.rbegin(); it != usage_.rend(); ++it) {
        if (index++ < scroll_) continue;
        if (y > h - 64) break;
        auto name=it->first.substr(std::min<size_t>(it->first.size(),it->first.size()>16 && it->first[13]==' ' ?16:13));
        if (name.ends_with(".exe")) name.resize(name.size()-4);
        auto icon=icons_.find(name);
        if (icon==icons_.end() || !icon->second || !c.DrawUsageIcon(*icon->second,{258,y+5,278,y+25}))
          c.DrawGlyph(0xECAA,{258,y+5,278,y+25},15,blue);
        text(it->first, 286, y, w - 130, 13, ink);
        text(std::to_string(it->second / 60000) + i18n::T(i18n::S::kMonitorWindowMin) +
                 std::to_string(it->second / 1000 % 60) + i18n::T(i18n::S::kMonitorWindowSec),
             w - 130, y, w - 15, 13, muted);
        y += 32;
      }
    } else if (page_ == 11) {
      const auto a = audio_ ? audio_->Snapshot() : nullptr;
      const auto b = brightness_ ? brightness_->Snapshot() : nullptr;
      text(a && a->valid
               ? std::string(i18n::T(i18n::S::kMonitorWindowDefaultAudio)) + Number(a->volume * 100) +
                     "%" + (a->muted ? i18n::T(i18n::S::kMonitorWindowMuted) : "")
               : i18n::T(i18n::S::kMonitorWindowAudioUnavailable),
           258, 130, w - 22, 16, ink);
      if (a && a->valid) {
        chip(258, 174, 88, i18n::T(i18n::S::kMonitorWindowVolume), false);
        chip(358, 174, 88, i18n::T(i18n::S::kMonitorWindowVolume2), false);
        chip(458, 174, 88, a->muted ? i18n::T(i18n::S::kMonitorWindowUnmute) : i18n::T(i18n::S::kControlMute), a->muted);
      }
      text(b && b->valid ? i18n::T(i18n::S::kMonitorWindowBuiltInDisplay) + std::to_string(b->percent) + "%"
                         : i18n::T(i18n::S::kMonitorWindowBrightnessUnavailableForThisDisplay),
           258, 245, w - 20, 16, ink);
      if (b && b->valid) {
        chip(258, 290, 88, i18n::T(i18n::S::kMonitorWindowBrightness), false);
        chip(358, 290, 88, i18n::T(i18n::S::kMonitorWindowBrightness2), false);
      }
    }
    text(status_, 258, h - 48, w - 18, 12, p.error);
    return;
  }
  if(page_==0 && per_cpu_) chip(w-183,54,151,i18n::T(i18n::S::kMonitorLogicalCpus60S),true);
  else for (int i = 0; i < 3; ++i)
    chip(w - 315 + 94.f * i, 54, 88,
         i==0 && page_==2 ? i18n::T(i18n::S::kMonitor60S) : i == 0   ? i18n::T(i18n::S::kClockWindow15Min)
         : i == 1 ? i18n::T(i18n::S::kMonitorWindow24Hours)
                  : i18n::T(i18n::S::kMonitorWindow7Days),
         i == scale_);
  const auto key = metrics[page_];
  const auto* v = sample_ ? sample_->Get(key) : nullptr;
  std::string current = v && v->valid ? Value(v->value, key) : i18n::T(i18n::S::kMonitorWindowNoData);
  if (page_ == 1 && sample_) {
    const auto *used = sample_->Get(K::kMemoryUsed),
               *total = sample_->Get(K::kMemoryTotal);
    if (used && total && used->valid && total->valid)
      current += "    " + Value(used->value, K::kMemoryUsed) + " / " +
                 Value(total->value, K::kMemoryTotal);
  }
  if (page_ == 8 && v && v->valid) {
    const auto* state = sample_->Get(K::kBatteryCharging);
    if (state && state->valid)
      current += state->value ? i18n::T(i18n::S::kMonitorWindowCharging) : i18n::T(i18n::S::kMonitorWindowNotCharging);
  }
  text(current, 258, 134, w - 20, 22, ink, 600);
  std::string device = i18n::T(i18n::S::kMonitorWindowThisPc);
  if (sample_ && sample_->devices.contains(key))
    device = sample_->devices.at(key);
  if (!v || !v->valid) {
    using i18n::S;
    auto message = S::kMonitorWindowSampling;
    if (page_ == 8) message = S::kBatteryNoBattery;
    else if (v && v->status == "unsupported") message = S::kMonitorUnsupported;
    else if (v && v->status == "unavailable") message = S::kDataUnavailable;
    else if (v && v->status == "counter-reset") message = S::kMonitorCounterReset;
    else if (v) message = S::kMonitorWaitingForPerformanceCounters;
    device = i18n::T(message);
  } else if (page_==2 || page_==3) {
    device=sample_->gpu_info;
  }
  std::string hardware;
  if(page_==0){
    auto cut=device.find("   L1");
    if(cut!=std::string::npos){hardware=device.substr(cut);device.resize(cut);}
  }
  text(device,258,162,w-22,11,muted);
  if(sample_ && page_<2)
    text(page_?sample_->memory_info:sample_->cpu_info,258,185,w-22,12,ink,500);
  if(sample_ && page_>=4 && page_<=7)
    text(page_<=5?sample_->disk_info:sample_->network_info,258,185,w-22,12,ink,500);
  if(!hardware.empty()) text(hardware,252,207,w-22,11,muted);
  plot_ = {260, hardware.empty()?218.f:241.f, w - 40, h - 169};
  const auto r = plot_;
  if(sample_ && ((page_==0 && per_cpu_) || (page_==2 && scale_==0))){
    const int cores=int(sample_->logical_cpu.size()),count=page_==0?cores:4;
    int cols=std::max(1,int(std::ceil(std::sqrt(double(count)))));
    int rows=std::max(1,(count+cols-1)/cols);
    float dx=r.Width()/cols,dy=r.Height()/rows;
    if(!count || live_.empty()) text(i18n::T(i18n::S::kMonitorWaitingForPerformanceCounters),r.left,r.top,r.right,14,muted);
    else for(int i=0;i<count;++i){
      float x=r.left+dx*(i%cols),y=r.top+dy*(i/cols);
      ui::RectF cell{x,y,x+dx-4,y+dy-4};
      c.FillRoundRect(cell,6,p.sidebar);
      c.PushRoundClip(cell,6);
      for(int j=1;j<4;++j) {
        float gy=y+cell.Height()*j/4;
        c.DrawLine(x,gy,cell.right,gy,ui::WithAlpha(muted,.14f),1);
      }
      int index=page_==0?i:cores+i;
      float px=0,py=0;
      for(auto& [time,values]:live_){
        double load=values[index];
        if(load<0){px=0;continue;}
        float xx=cell.right-3-(cell.Width()-6)*float(live_.back().first-time)/60000;
        float yy=cell.bottom-3-std::max(1.f,cell.Height()-8)*float(load/100);
        if(px) c.DrawLine(px,py,xx,yy,blue,1.4f);
        px=xx;py=yy;
      }
      const char* engines[]={"3D",i18n::T(i18n::S::kBtnCopy),
          i18n::T(i18n::S::kMonitorVideoEncode),i18n::T(i18n::S::kMonitorVideoDecode)};
      std::string label=page_==0?"CPU "+std::to_string(i):engines[i];
      double load=live_.back().second[index];
      text(label+(load<0?"  —":"  "+Number(load)+"%"),x+5,y-3,cell.right,11,ink,600);
      c.PopRoundClip();
    }
    text(page_==0?i18n::T(i18n::S::kMonitorLast60SecondsRightClickTo):i18n::T(i18n::S::kMonitorLast60SecondsPeakLoadBy),258,h-151,w-22,13,muted);
    if(page_==2){
      auto mem=sample_->Get(K::kVram);
      if(mem && mem->valid) text(i18n::T(i18n::S::kMonitorDedicatedGpuMemory)+Value(mem->value,K::kVram),258,h-112,w-22,15,ink,600);
    }
    chip(258,h-62,150,source_.history_enabled ? i18n::T(i18n::S::kMonitorWindowPauseHistory)
            : i18n::T(i18n::S::kMonitorWindowEnableHistory),source_.history_enabled);
    return;
  }
  if(page_==1 && v && v->valid){
    c.FillRoundRect({r.left,h-164,r.right,h-154},5,p.sidebar);
    float usedWidth=r.Width()*float(std::clamp(v->value,0.,100.)/100);
    if(usedWidth>1) c.FillRoundRect({r.left,h-164,r.left+usedWidth,h-154},5,blue);
  }
  c.FillRoundRect(r, 12, p.sidebar);
  for (int i = 1; i < 5; ++i)
    c.DrawLine(r.left, r.top + r.Height() * i / 5, r.right,
               r.top + r.Height() * i / 5, p.divider, 1);
  const auto width = widths[scale_];
  const auto end =
      sample_ ? (sample_->timestamp_unix_ms / width + 1) * width : 0;
  double peak = std::string(data::KeyUnit(key)) == "%" ? 100. : 1.;
  for (const auto& point : series_) peak = std::max(peak, point.high);
  float px = 0, py = 0;
  int64_t last = 0;
  uint64_t previous = 0;
  const data::Bucket* focus = nullptr;
  for (const auto& point : series_) {
    const int i = bins[scale_] - static_cast<int>((end - point.time) / width);
    if (i < 0 || i >= bins[scale_] || !point.covered) continue;
    const float x = r.left + 8 + (r.Width() - 16) * i / (bins[scale_] - 1);
    const float y = r.bottom - 10 -
                    (r.Height() - 20) * static_cast<float>(point.Mean() / peak);
    if (last && point.time == last + width && previous == point.device)
      c.DrawLine(px, py, x, y, blue, 1.8f);
    else
      c.FillCircle(x, y, 2, blue);
    px = x;
    py = y;
    last = point.time;
    previous = point.device;
    if (cursor_ < 0 || cursor_ == i) focus = &point;
    if (cursor_ == i) c.DrawLine(x, r.top, x, r.bottom, muted, 1);
  }
  text(Value(peak, key), r.left + 10, r.top + 2, r.right, 11, muted);
  if (focus) {
    text(FormatLocalDateTimeMs(focus->time, true) + i18n::T(i18n::S::kMonitorWindowCoverage) +
             Number(100. * focus->covered / width) + "%     " +
             std::to_string(focus->count) + i18n::T(i18n::S::kMonitorWindowSamples),
         258, h - 152, w - 22, 12, muted);
    text(i18n::T(i18n::S::kMonitorWindowMin2) + Value(focus->low, key) + i18n::T(i18n::S::kMonitorWindowAvg) +
             Value(focus->Mean(), key) + i18n::T(i18n::S::kMonitorWindowPeak) +
             Value(focus->high, key),
         258, h - 116, w - 22, 14, ink, 600);
  } else
    text(i18n::T(i18n::S::kMonitorWindowNoSamplesInThisRange), 258, h - 148, w - 22, 13, muted);
  chip(258, h - 62, 150,
       source_.history_enabled ? i18n::T(i18n::S::kMonitorWindowPauseHistory) : i18n::T(i18n::S::kMonitorWindowEnableHistory),
       source_.history_enabled);
  text(i18n::T(i18n::S::kMonitorWindowMoveThePointerOrUse), 424, h - 62, w - 22, 12, muted);
}
LRESULT MonitorWindow::OnMessage(UINT msg,WPARAM,LPARAM lp){
  if(msg!=WM_RBUTTONUP || page_!=0) return 0;
  float scale=96.f/GetDpiForWindow(hwnd());
  if(!plot_.Contains(GET_X_LPARAM(lp)*scale,GET_Y_LPARAM(lp)*scale)) return 0;
  POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
  ClientToScreen(hwnd(),&pt);
  ui::PopupMenu menu;
  int choice=menu.ShowContext(hwnd(),pt,{{i18n::TW(i18n::S::kMonitorOverallUsage),L"",1,false,!per_cpu_},
      {i18n::TW(i18n::S::kMonitorLogicalCpus60S),L"",2,false,per_cpu_}},true);
  if(choice){
    per_cpu_=choice==2;
    std::string error;
    path::WriteFileAtomic(file_.parent_path()/L"monitor-view.txt",per_cpu_?"cores":"total",&error);
    Invalidate();
  }
  return 1;
}
bool MonitorWindow::OnMouseDown(float x, float y, int button) {
  if (button) return false;
  const float w = body_rect().right, h = body_rect().bottom;
  if(page_==9 && (activity_ || x>=226)) {
    for(const auto& hit:taskHits_) if(hit.rect.Contains(x,y)) {
      TaskAction(hit.action,hit.identity);return true;
    }
    return false;
  }
  if (x >= 16 && x < 218 && y >= 86) {
    int i = static_cast<int>((y - 86) / std::min(39.f, (h - 104) / 12));
    if (i >= 12) return false;
    page_ = i;
    Sync(locked_);
    scroll_ = 0;
    cursor_ = -1;
    status_.clear();
  } else if (page_ < 9 && y >= 54 && y <= 84 && x >= w - 315 && x < w - 33) {
    if(page_==0 && per_cpu_) return false;
    scale_ = static_cast<int>((x - w + 315) / 94);
    cursor_ = -1;
  } else if (page_ < 9 && x >= 258 && x <= 408 && y >= h - 62 && y <= h - 32) {
    source_.history_enabled = !source_.history_enabled.load();
    Flush();
  } else if (page_ == 10 && y >= 132 && y <= 162 && x >= 258 && x <= 510) {
    if (x < 378) {
      tracking_ = !tracking_;
      last_ = tracking_ ? NowUnixMs() : 0;
      Sync(locked_);
    } else if (x >= 390 &&
               ShowAlert(hwnd(), i18n::TW(i18n::S::kMonitorWindowClearAppUsageAndPause),
                         i18n::TW(i18n::S::kMonitorWindowClearHistory), MB_YESNO | MB_DEFBUTTON2) == IDYES) {
      tracking_ = false;
      last_ = 0;
      Sync(locked_);
      usage_.clear();
      icons_.clear();
    }
    Flush();
  } else if (page_ == 11 && x >= 258 && x <= 546) {
    status_.clear();
    if (y >= 174 && y <= 204 && audio_) {
      auto a = audio_->Snapshot();
      if (a && a->valid) {
        if (x >= 458)
          audio_->ToggleMute(&status_);
        else
          audio_->SetVolume(
              std::clamp(a->volume + (x < 358 ? -.05f : .05f), 0.f, 1.f),
              &status_);
      }
    }
    if (y >= 290 && y <= 320 && x <= 446 && brightness_ &&
        brightness_->Snapshot()->valid)
      brightness_->Adjust(x < 358 ? -5 : 5, &status_);
  }
  Query();
  return true;
}
void MonitorWindow::OnMouseMove(float x, float y, bool) {
  if (page_ >= 9) return;
  int index = plot_.Contains(x, y) && plot_.Width() > 16
                  ? std::clamp(static_cast<int>(std::round(
                                   (x - plot_.left - 8) * (bins[scale_] - 1) /
                                   (plot_.Width() - 16))),
                               0, bins[scale_] - 1)
                  : -1;
  if (index != cursor_) {
    cursor_ = index;
    Invalidate();
  }
}
void MonitorWindow::OnMouseWheel(float, float, int delta) {
  const auto n =
      page_ == 9 && sample_ ? sample_->processes.size() : usage_.size();
  scroll_ = std::clamp(scroll_ + (delta < 0 ? 3 : -3), 0,
                       std::max(0, static_cast<int>(n) - 4));
  Invalidate();
}
bool MonitorWindow::OnKeyDown(UINT key, UINT, UINT) {
  if(page_==9 && key=='F' && GetKeyState(VK_CONTROL)<0) {TaskAction(7,{});return true;}
  if(page_==9 && key==VK_RETURN) {TaskAction(8,{});return true;}
  if(page_==9 && key==VK_ESCAPE) {TaskAction(6,{});return true;}
  if(page_==9 && (key==VK_LEFT || key==VK_RIGHT)) {
    TaskAction((metric_+(key==VK_LEFT?4:1))%5,{});return true;
  }
  if (key == VK_LEFT || key == VK_RIGHT) {
    cursor_ = std::clamp(
        (cursor_ < 0 ? bins[scale_] - 1 : cursor_) + (key == VK_LEFT ? -1 : 1),
        0, bins[scale_] - 1);
  } else if (key == VK_UP || key == VK_DOWN) {
    page_ = std::clamp(page_ + (key == VK_UP ? -1 : 1), 0, 11);
    Sync(locked_);
    scroll_ = 0;
    cursor_ = -1;
  } else
    return false;
  Query();
  return true;
}
#include "task_view.inc"
}  // namespace dw::app
