// 数据服务。UI 线程拥有模型与缓存，三个后台线程有界下载、解析、解码。
// 窗口销毁后 Stop 取消队列并回收线程，后台任务不持有窗口对象。
#include "widget/atlas/atlas.h"

#include <wincodec.h>
#include <winhttp.h>
#include <wincred.h>
#include "data/weather.h"
#include "i18n/localization.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string_view>
#include <ctime>
#include <condition_variable>
#include <deque>
#include <iomanip>
#include <numbers>
#include <sstream>
#include <thread>

#include "cJSON.h"
#include "common/json.h"
#include "common/path.h"
#include "common/strings.h"

namespace dw::app::atlas {
namespace {
State state;
HWND notifyWindow = nullptr;
std::filesystem::path file;
using Result = std::function<void()>;
using Work = std::function<Result()>;
std::mutex lock;
std::condition_variable cv;
std::deque<std::pair<std::string, Work>> queue;
std::set<std::string> pending;
std::deque<Result> done;
std::vector<std::thread> workers;
std::atomic_bool stopping{true};
std::map<std::string, Image> tiles;
std::deque<std::string> fifo;
std::map<std::string, ULONGLONG> retry;
struct Handle {
  HINTERNET h;
  ~Handle() {
    if (h) WinHttpCloseHandle(h);
  }
};
// 仅固定 HTTPS 主机，限制响应大小、状态码及等待时间。
std::string Get(const std::string& host, const std::string& url, INTERNET_PORT port=443) {
  Handle s{WinHttpOpen(L"PaneBloom/1.0 (Windows desktop maps)",
                       WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr,
                       0)};
  if (!s.h) return {};
  WinHttpSetTimeouts(s.h, 2500, 3000, 3500, 4000);
  Handle c{WinHttpConnect(s.h, Utf8ToUtf16(host).c_str(), port, 0)};
  if (!c.h) return {};
  Handle r{WinHttpOpenRequest(c.h, L"GET", Utf8ToUtf16(url).c_str(), nullptr,
                              nullptr, nullptr, WINHTTP_FLAG_SECURE)};
  const wchar_t* headers = host=="www.cnemc.cn" ?
      L"Referer: https://www.cnemc.cn/\r\nAccept: application/json, text/javascript, */*; q=0.01\r\n" : nullptr;
  if (!r.h || !WinHttpSendRequest(r.h, headers, headers ? DWORD(-1) : 0, nullptr, 0, 0, 0) ||
      !WinHttpReceiveResponse(r.h, nullptr))
    return {};
  DWORD status = 0, n = sizeof(status);
  if (!WinHttpQueryHeaders(
          r.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
          &status, &n, nullptr) ||
      status != 200)
    return {};
  std::string out;
  char buf[16384];
  auto start = GetTickCount64();
  while (!stopping && out.size() < 2 * 1024 * 1024 &&
         GetTickCount64() - start < 8000) {
    if (!WinHttpReadData(r.h, buf, sizeof(buf), &n)) break;
    if (!n) return out;
    out.append(buf, n);
  }
  return {};
}
void Submit(std::string key, Work fn, bool priority = false) {
  std::lock_guard guard(lock);
  if (stopping || queue.size() > 150 || !pending.insert(key).second) return;
  if (priority)
    queue.emplace_front(key, std::move(fn));
  else
    queue.emplace_back(key, std::move(fn));
  cv.notify_one();
}
void Worker(HWND receiver) {
  const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  while (true) {
    std::unique_lock guard(lock);
    cv.wait(guard, [] { return stopping || !queue.empty(); });
    if (stopping) break;
    auto job = std::move(queue.front());
    queue.pop_front();
    guard.unlock();
    auto result = job.second();
    guard.lock();
    done.emplace_back([key = job.first, result = std::move(result)] {
      pending.erase(key);
      result();
    });
    PostMessageW(receiver, ready, 0, 0);
  }
  if (SUCCEEDED(hr)) CoUninitialize();
}
cJSON* Field(cJSON* o, const char* k) {
  return cJSON_GetObjectItemCaseSensitive(o, k);
}
cJSON* At(cJSON* o, int i = 0) { return cJSON_GetArrayItem(o, i); }
std::string Str(cJSON* o, const char* k) {
  auto v = Field(o, k);
  return cJSON_IsString(v) ? v->valuestring : "";
}
double Num(cJSON* o, const char* k) {
  auto v = Field(o, k);
  return cJSON_IsNumber(v) ? v->valuedouble : 0;
}
bool Valid(const std::string& code) {
  return !code.empty() && code.size() <= 24 &&
         code.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789^.-=") ==
             std::string::npos;
}
std::string Stamp(double stamp, const char* fmt) {
  if (stamp <= 0 || stamp > 1e10) return {};
  time_t t = static_cast<time_t>(stamp);
  tm local{};
  localtime_s(&local, &t);
  char b[40]{};
  strftime(b, sizeof(b), fmt, &local);
  return b;
}
Quote ParseQuote(const std::string& body, int period) {
  json::Document doc;
  Quote q;
  if (!json::Document::Parse(body, {}, &doc, nullptr)) return q;
  auto r = At(Field(Field(doc.root(), "chart"), "result")),
       m = Field(r, "meta");
  q.name = Str(m, "longName");
  if (q.name.empty()) q.name = Str(m, "shortName");
  q.price = Num(m, "regularMarketPrice");
  const auto regular=Field(Field(m,"currentTradingPeriod"),"regular");
  q.sessionStart=Num(regular,"start");
  q.sessionEnd=Num(regular,"end");
  q.currency = Str(m, "currency");
  q.high = Num(m, "regularMarketDayHigh");
  q.low = Num(m, "regularMarketDayLow");
  q.volume = Num(m, "regularMarketVolume");
  q.yearHigh = Num(m, "fiftyTwoWeekHigh");
  q.yearLow = Num(m, "fiftyTwoWeekLow");
  q.base = Num(m, "chartPreviousClose");
  q.date = Stamp(Num(m, "regularMarketTime"), "%m-%d %H:%M");
  auto data = At(Field(Field(r, "indicators"), "quote"));
  auto vol = At(Field(data, "volume")), ts = At(Field(r, "timestamp"));
  auto op = At(Field(data, "open"));
  if (op) q.open = op->valuedouble;
  for (auto v = At(Field(data, "close")); v && ts; v = v->next, ts = ts->next) {
    if (cJSON_IsNumber(v) && v->valuedouble > 0 && v->valuedouble < 1e12) {
      q.prices.push_back(v->valuedouble);
      q.volumes.push_back(vol ? vol->valuedouble : 0);
      q.times.push_back(Stamp(ts->valuedouble, period == 0  ? "%H:%M"
                                               : period < 5 ? "%m/%d"
                                                            : "%y/%m"));
    }
    if (vol) vol = vol->next;
  }
  if (q.price <= 0 || q.price > 1e12 || q.prices.empty()) return {};
  if (q.base <= 0) q.base = q.prices.front();
  return q;
}
constexpr double pi = std::numbers::pi;
double X(const Place& p, int z) { return (p.lon + 180) / 360 * (256 << z); }
double Y(const Place& p, int z) {
  return (1 - std::asinh(std::tan(p.lat * pi / 180)) / pi) * .5 * (256 << z);
}
Image Decode(std::string bytes, int mode) {
  using Microsoft::WRL::ComPtr;
  ComPtr<IWICImagingFactory> f;
  ComPtr<IWICStream> s;
  ComPtr<IWICBitmapDecoder> d;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICFormatConverter> b;
  UINT w = 0, h = 0;
  if (bytes.empty() ||
      FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                              CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) ||
      FAILED(f->CreateStream(&s)) ||
      FAILED(s->InitializeFromMemory(reinterpret_cast<BYTE*>(bytes.data()),
                                     static_cast<DWORD>(bytes.size()))) ||
      FAILED(f->CreateDecoderFromStream(s.Get(), nullptr,
                                        WICDecodeMetadataCacheOnDemand, &d)) ||
      FAILED(d->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) ||
      w != 256 || h != 256 || FAILED(f->CreateFormatConverter(&b)) ||
      FAILED(b->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                           WICBitmapDitherTypeNone, nullptr, 0,
                           WICBitmapPaletteTypeCustom)))
    return {};
  auto img = std::make_shared<scene::HostImage>();
  static std::atomic_uint64_t serial{1ull << 50};
  img->id = serial++;
  img->width = w;
  img->height = h;
  img->pitch = w * 4;
  img->bgra.resize(w * h * 4);
  if (FAILED(b->CopyPixels(nullptr, w * 4, w * h * 4, img->bgra.data())))
    return {};
  // 探索模式压低干道饱和度，突出水系和绿地。卫星和交通层保留原色。
  if (mode == 0)
    for (size_t i = 0; i < img->bgra.size(); i += 4) {
      auto* px = img->bgra.data() + i;
      const int r = px[2], g = px[1], blue = px[0];
      if (abs(r - 170) + abs(g - 211) + abs(blue - 223) < 12) {
        px[0] = 246;
        px[1] = 221;
        px[2] = 143;
      } else if (r > 218 && g > 113 && g < 225 && r - g > 20 && blue < 204) {
        px[0] = 209;
        px[1] = 195;
        px[2] = 187;
      } else if (g > 160 && g - r > 12 && g - blue > 16) {
        px[1] = BYTE((g + 234) / 2);
        px[2] = BYTE((r + 198) / 2);
        px[0] = BYTE((blue + 165) / 2);
      } else if (r >= 238 && g >= 235 && blue < 240) {
        px[0] = 228;
        px[1] = 241;
        px[2] = 246;
      }
    }
  // 地图瓦片保留独立不透明度，避免把亮度当作透明度导致道路消失。
  auto muted=std::make_shared<scene::HostImage>(*img);
  muted->id=serial++;
  for (size_t i=0;i<muted->bgra.size();i+=4) {
    auto* p=muted->bgra.data()+i;
    const int gray=(p[0]*7+p[1]*72+p[2]*21)/100;
    p[0]=p[1]=p[2]=BYTE(gray);
  }
  img->muted_tile=muted;
  return img;
}
template <class F>
void Each(const View& v, double w, double h, F fn) {
  const int z = v.zoom, n = 1 << z;
  const auto center = state.amap ? ProjectForAmap(v.place) : v.place;
  const double x = X(center, z) - w / 2, y = Y(center, z) - h / 2;
  for (int j = std::max(0, int(floor(y / 256))); j < n && j * 256 < y + h; ++j)
    for (int i = int(floor(x / 256)); i * 256 < x + w; ++i) {
      auto a = std::to_string((i % n + n) % n), b = std::to_string(j);
      std::string path = "/" + std::to_string(z) + "/" +
                         (v.mode == 3 ? b + "/" + a : a + "/" + b + ".png");
      if (state.amap)
        path = std::string(v.mode==3?"/appmaptile?style=6":
                         "/appmaptile?lang=zh_cn&size=1&scale=1&style=8")+"&x="+a+"&y="+b+"&z="+std::to_string(z);
      fn(i * 256 - x, j * 256 - y, std::to_string(v.mode) + path, path);
    }
}
void Put(std::ostream& o, const Place& p) {
  o << std::quoted(p.name) << ' ' << std::quoted(p.address) << ' ' << p.lat
    << ' ' << p.lon << ' ' << std::quoted(p.website) << ' '
    << std::quoted(p.phone) << '\n';
}
void Load() {
  std::string data;
  path::ReadFileToString(file, 1024 * 1024, &data, nullptr);
  std::istringstream stream(data);
  std::string line;
  while (std::getline(stream, line)) {
    std::istringstream in(line);
    std::string key, a;
    char type;
    if (!(in >> type >> std::quoted(key)) || key.size() > 256) continue;
    if (type=='C') {
      state.cnStocks=key=="stocks" || key=="both";
      continue;
    }
    if (type=='W') {
      state.cnWeather=key=="cnemc";
      int days=0;
      if(in>>days && (days==7 || days==10 || days==15)) state.forecastDays=days;
      continue;
    }
    if (type == 'D') {
      state.amap = key == "amap";
      continue;
    }
    if (type == 'L') {
      auto& list = state.lists[key];
      while (in >> a && Valid(a) && list.size() < 60) list.push_back(a);
      continue;
    }
    if (type == 'A') {
      state.list = key;
      continue;
    }
    if (type == 'S') {
      if (in >> a && Valid(a)) state.stocks[key] = a;
      continue;
    }
    View v;
    auto& p = v.place;
    if (type == 'M' && (!(in >> v.zoom >> v.mode) || v.zoom < 2 ||
                        v.zoom > 18 || v.mode < 0 || v.mode > 3))
      continue;
    if (type == 'G') {
      state.places[key];
      continue;
    }
    if (!(in >> std::quoted(p.name) >> std::quoted(p.address) >> p.lat >>
          p.lon) ||
        !(abs(p.lat) <= 85 && abs(p.lon) <= 180))
      continue;
    in >> std::quoted(p.website) >> std::quoted(p.phone);
    if (type == 'M') {
      if (p.name==i18n::T(i18n::S::kAtlasDroppedPin)) p.name.clear();
      state.maps[key] = v;
    }
    if (type == 'P') state.places[key].push_back(p);
    if (type == 'F') state.favorites[key] = p;
  }
  if (!state.lists.contains(state.list))
    state.Watch() = {"^DJI", "AAPL",    "BA",        "BRK-B",
                     "DIS",  "GE",      "HD",        "NKE",
                     "SBUX", "0941.HK", "600519.SS", "000001.SZ"};
}
}  // namespace

// 持久化和气象采样始终用 WGS84，仅在大陆底图与 URI 边界转换为 GCJ-02。
Place ProjectForAmap(Place p) {
  if (p.lon < 72.004 || p.lon > 137.8347 || p.lat < .8293 || p.lat > 55.8271)
    return p;
  const double x=p.lon-105, y=p.lat-35, rad=p.lat*pi/180;
  const auto wave=[](double t,double a,double b) {
    return (a*sin(t*pi)+b*sin(t*pi/3))*2/3;
  };
  const double common=wave(6*x,20,20)+x*y*.1;
  const double dy=-100+2*x+3*y+.2*y*y+.2*sqrt(abs(x))+common+
                  wave(y,20,40)+wave(y/12,160,320);
  const double dx=300+x+2*y+.1*x*x+.1*sqrt(abs(x))+common+
                  wave(x,20,40)+wave(x/12,150,300);
  constexpr double e=.00669342162296594323;
  const double m=1-e*sin(rad)*sin(rad), scale=180*sqrt(m)/(6378245*pi);
  p.lat+=dy*scale*m/(1-e);
  p.lon+=dx*scale/cos(rad);
  return p;
}
State& Model() { return state; }
std::string State::Symbol(const std::string& id) {
  if (stocks.contains(id)) return stocks.at(id);
  return Watch().empty() ? "^DJI" : Watch().front();
}
void Start(HWND receiver, const std::filesystem::path& dir) {
  notifyWindow = receiver;
  file = dir / L"atlas-v1.txt";
  Load();
  stopping = false;
  for (int i = 0; i < 3; i++) workers.emplace_back(Worker, receiver);
}
void Drain() {
  std::deque<Result> local;
  {
    std::lock_guard guard(lock);
    local.swap(done);
  }
  for (auto& result : local) result();
}
void Stop() {
  {
    std::lock_guard guard(lock);
    stopping = true;
    queue.clear();
  }
  cv.notify_all();
  for (auto& t : workers) t.join();
  workers.clear();
  Drain();
}
void Save(bool providerChanged) {
  std::ostringstream o;
  o << std::setprecision(12);
  o << "A " << std::quoted(state.list) << '\n';
  o << "C " << (state.cnStocks?"stocks":"none") << '\n';
  o << "W " << (state.cnWeather?"cnemc":"open-meteo") << ' ' << state.forecastDays << '\n';
  o << "D " << (state.amap ? "amap" : "global") << '\n';
  for (auto& [k, list] : state.lists) {
    o << "L " << std::quoted(k);
    for (auto& code : list) o << " " << code;
    o << '\n';
  }
  for (auto& [k, code] : state.stocks)
    o << "S " << std::quoted(k) << " " << code << '\n';
  for (auto& [k, v] : state.maps) {
    o << "M " << std::quoted(k) << " " << v.zoom << " " << v.mode << " ";
    Put(o, v.place);
  }
  for (auto& [k, list] : state.places) {
    o << "G " << std::quoted(k) << '\n';
    for (auto& p : list) {
      o << "P " << std::quoted(k) << " ";
      Put(o, p);
    }
  }
  for (auto& [k, p] : state.favorites) {
    o << "F " << std::quoted(k) << " ";
    Put(o, p);
  }
  path::WriteFileAtomic(file, o.str(), nullptr);
  if (notifyWindow) PostMessageW(notifyWindow, ready, providerChanged, 0);
}
std::string Number(double v, int decimals, bool sign) {
  if (!std::isfinite(v)) return "—";
  std::ostringstream o;
  o << std::fixed << std::setprecision(decimals) << abs(v);
  auto s = o.str();
  int i = int(s.find('.'));
  if (i < 0) i = int(s.size());
  for (i -= 3; i > 0; i -= 3) s.insert(i, ",");
  return (v < 0 ? "-" : sign ? "+" : "") + s;
}
std::string Name(const std::string& code) {
  return code == "^DJI" ? "Dow Jones" : code;
}
std::string Encode(const std::string& s) {
  std::string out;
  constexpr char hex[] = "0123456789ABCDEF";
  for (unsigned char c : s)
    if (isalnum(c) || c == '.' || c == '-')
      out += char(c);
    else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  return out;
}
// 腾讯分时数据为累计成交量，日线和周线为单根成交量。
Quote ParseTencentQuote(const std::string& data,const std::string& symbol,bool intraday) {
  json::Document doc;
  if(!json::Document::Parse(data,{},&doc,nullptr)) return {};
  auto item=Field(Field(doc.root(),"data"),symbol.c_str());
  auto info=Field(Field(item,"qt"),symbol.c_str());
  auto text=[](cJSON* value)->std::string{return cJSON_IsString(value)?value->valuestring:"";};
  auto number=[&](cJSON* row,int i){return std::atof(text(At(row,i)).c_str());};
  Quote q;
  q.name=text(At(info,1)); q.base=number(info,4);q.price=number(info,3);
  q.open=number(info,5);q.high=number(info,33);q.low=number(info,34);q.volume=number(info,6);
  q.currency=symbol.starts_with("hk")?"HKD":symbol.starts_with("us")?"USD":"CNY";
  auto rows=Field(Field(item,"data"),"data");
  if(!intraday) {
    for(auto name:{"qfqday","day","qfqweek","week","qfqmonth","month"}) {
      rows=Field(item,name);if(cJSON_IsArray(rows)) break;
    }
  }
  double prev=0;
  for(auto row=At(rows);row && q.prices.size()<900;row=row->next) {
    std::string dt;
    double price=0,vol=0;
    if(intraday) {
      std::istringstream in(text(row));
      if(!(in>>dt>>price>>vol) || dt.size()!=4) continue;
      dt.insert(2,":");double total=vol;vol=std::max(0.,vol-prev);prev=total;
    } else {
      dt=text(At(row,0));price=number(row,2);vol=number(row,5);
    }
    if(!(price>0 && price<1e12 && vol>=0 && vol<1e18)) continue;
    q.prices.push_back(price);q.volumes.push_back(vol);q.times.push_back(dt);
  }
  if(q.prices.empty()) return {};
  if(!(q.price>0 && q.price<1e12)) q.price=q.prices.back();
  if(!intraday || !(q.base>0)) q.base=q.prices.front();
  q.date=q.times.back();
  return q;
}
static Quote DomesticQuote(std::string code,int period) {
  std::string symbol;
  if(code.ends_with(".SS") || code.ends_with(".SZ") || code.ends_with(".BJ"))
    symbol=(code.ends_with(".SS")?"sh":code.ends_with(".SZ")?"sz":"bj")+code.substr(0,6);
  else if(code.ends_with(".HK")) {
    auto digits=code.substr(0,code.size()-3);
    if(digits.size()>5) return {};
    symbol="hk"+std::string(5-digits.size(),'0')+digits;
  } else if(code=="^DJI") symbol="usDJI";
  else if(code=="^IXIC") symbol="usIXIC";
  else if(code=="^GSPC") symbol="usINX";
  else if(code[0]!='^' && code.find('.')==code.npos) symbol="us"+code;
  else return {};
  const int counts[]={1,5,22,65,130,260,260,104,260,120,800};
  auto path=period==0?"/appstock/app/minute/query?code="+symbol:
      "/appstock/app/fqkline/get?param="+symbol+","+(period<7?"day":period<9?"week":"month")+
      ",,,"+std::to_string(counts[period])+",qfq";
  auto q=ParseTencentQuote(Get("web.ifzq.gtimg.cn",path),symbol,period==0);
  if(period==5 && !q.times.empty()) {
    SYSTEMTIME now{};GetLocalTime(&now);
    auto start=std::to_string(now.wYear);
    while(!q.times.empty() && q.times.front()<start) {
      q.times.erase(q.times.begin());q.prices.erase(q.prices.begin());q.volumes.erase(q.volumes.begin());
    }
    if(q.prices.empty()) return {};
    q.base=q.prices.front();
  }
  return q;
}
// 采用行情源提供的交易时段。没有时段的沪深港数据按东八区工作日降频。
static ULONGLONG QuoteDelay(const Quote& q, int period) {
  if (period) return 300000;
  const auto now=std::time(nullptr);
  if (q.sessionStart>0 && q.sessionEnd>q.sessionStart)
    return double(now)>=q.sessionStart && double(now)<q.sessionEnd ? 25000 : 300000;
  if (q.currency=="CNY" || q.currency=="HKD") {
    auto east=now+8*3600;
    std::tm t{};
    if (!gmtime_s(&t,&east)) {
      const int m=t.tm_hour*60+t.tm_min;
      const bool hk=q.currency=="HKD";
      if (!t.tm_wday || t.tm_wday==6 || m<570 || m>=(hk?960:900) ||
          (m>=(hk?720:690) && m<780)) return 300000;
    }
  }
  return 25000;
}
void Prices(std::string code, int period, bool force) {
  if (!Valid(code) || period < 0 || period > 10) return;
  const char* ranges[] = {"1d", "5d", "1mo", "3mo", "6mo", "ytd",
                          "1y", "2y", "5y",  "10y", "max"};
  const char* intervals[] = {"5m", "30m", "1h",  "1d",  "1d", "1d",
                             "1d", "1wk", "1wk", "1mo", "1mo"};
  auto key = period ? code + ":" + std::to_string(period) : code;
  if (!force && retry[key] > GetTickCount64()) return;
  auto url = "/v8/finance/chart/" + Encode(code) + "?range=" + ranges[period] +
             "&interval=" + intervals[period];
  const bool cn=state.cnStocks;
  Submit(
      (cn?"qq:":"yf:")+key,
      [=] {
        auto q=cn?DomesticQuote(code,period):Quote{};
        if(q.price<=0) q=ParseQuote(Get("query1.finance.yahoo.com", url), period);
        return [key,cn,period, q = std::move(q)]() mutable {
          if(state.cnStocks!=cn) return;
          auto& last=state.quotes[key];
          if (q.price > 0) {
            last=std::move(q);
            retry[key]=GetTickCount64()+QuoteDelay(last,period);
          } else {
            last.stale=true;
            last.failures=std::min(5u,last.failures+1);
            retry[key]=GetTickCount64()+(30000ull << (last.failures-1));
          }
        };
      },
      period != 0);
}
Place Shift(Place p, int z, double dx, double dy) {
  double n = 256 << z;
  p.lon = std::remainder((X(p, z) + dx) / n * 360 - 180, 360.);
  p.lat = std::clamp(atan(sinh(pi * (1 - 2 * (Y(p, z) + dy) / n))) * 180 / pi,
                     -85., 85.);
  return p;
}
// 网络线程在数据更新时插值，绘制线程只上传位图。无有效值时返回空数组。
std::vector<unsigned char> AirCloud(const std::vector<int>& samples) {
  if (samples.size()!=9 || std::none_of(samples.begin(),samples.end(),[](int n){return n>=0;}))
    return {};
  constexpr int cw=cloudWidth,ch=cloudHeight;
  std::vector<unsigned char> pixels(cw*ch*4);
  constexpr float aq_stops[]={0,50,100,150,200,300};
  for (int iy=0;iy<ch;++iy) for (int ix=0;ix<cw;++ix) {
    const float u=std::clamp(1+(2*ix+1-142)/142.f,0.f,2.f);
    const float v=std::clamp(1+(2*iy+1-129)/129.f,0.f,2.f);
    float sum=0,weight=0;
    for(int k=0;k<9;++k) if(samples[k]>=0) {
      const float factor=std::max(0.f,1-std::abs(u-k%3))*std::max(0.f,1-std::abs(v-k/3));
      sum+=factor*samples[k]; weight+=factor;
    }
    if(weight<=0) continue;
    const float value=sum/weight;
    int j=0;
    while(j<4 && value>aq_stops[j+1]) ++j;
    const float aq_t=std::min(1.f,(value-aq_stops[j])/(aq_stops[j+1]-aq_stops[j]));
    const float alpha=weight*158;
    auto channel=[&](float a,float b){return static_cast<unsigned char>((a+(b-a)*aq_t)*alpha);};
    const auto aq_low=airColors[j],aq_high=airColors[j+1];
    auto dst=pixels.data()+4*(iy*cw+ix);
    dst[0]=channel(aq_low.b,aq_high.b); dst[1]=channel(aq_low.g,aq_high.g);
    dst[2]=channel(aq_low.r,aq_high.r); dst[3]=static_cast<unsigned char>(alpha);
  }
  return pixels;
}
// 校验服务返回的日期和时分，保留原时区，避免受本机时区和夏令时影响。
static std::string AirTime(const std::string& time, const char* zone) {
  if (time.size() < 16 || time[4] != '-' || time[7] != '-' ||
      (time[10] != 'T' && time[10] != ' ') || time[13] != ':') return {};
  auto number = [&](int start, int length) {
    unsigned value = 0;
    const auto end = time.data() + start + length;
    const auto parsed = std::from_chars(time.data() + start, end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end ? int(value) : -1;
  };
  const auto date = std::chrono::year(number(0, 4)) / number(5, 2) / number(8, 2);
  const int hour = number(11, 2), minute = number(14, 2);
  if (int(date.year()) < 1 || !date.ok() || hour < 0 || hour > 23 || minute < 0 || minute > 59)
    return {};
  return time.substr(5, 5) + " " + time.substr(11, 5) + zone;
}

// 国标实况优先。缓存发布后 next 才非零，缺测与首次加载分开处理。
AirLegend ResolveAirLegend(const Air& air) {
  using Kind = AirLegend::Kind;
  if (air.city.aqi >= 0 && air.city.aqi <= 500)
    return {Kind::kCnAqi, air.city.aqi, AirTime(air.city.time, " UTC+8")};
  if (air.samples.size() == 9 &&
      std::any_of(air.samples.begin(), air.samples.end(), [](int n) { return n >= 0; })) {
    const int center = air.samples[4];
    return {Kind::kUsAqi, center, center >= 0 ? AirTime(air.time, " UTC") : std::string{}};
  }
  return {air.next ? Kind::kNoData : Kind::kLoading, -1, {}};
}

// 后台按地级市查询。区县重名时不猜测所属城市，避免把其他市的数据标为本地实况。
std::string CityCode(const Place& place) {
  if (!(place.lat>=17 && place.lat<=54 && place.lon>=73 && place.lon<=135)) return {};
  struct Row {std::string_view name,code;};
  static constexpr Row cities[]={
#include "data/city_codes.inc"
  };
  std::string key;
  for (char ch:place.name) {
    if(ch==' ' || ch=='\'') continue;
    key+=ch>='A'&&ch<='Z'?char(ch-'A'+'a'):ch;
  }
  if(key.ends_with("city"))key.resize(key.size()-4);
  if (key.size()==6 && key.find_first_not_of("0123456789")==key.npos) {
    for(const auto& city:cities) if(city.code==key) return key;
  }
  auto it=std::lower_bound(std::begin(cities),std::end(cities),key,
    [](const Row& row,std::string_view value){return row.name<value;});
  return it!=std::end(cities)&&it->name==key?std::string(it->code):std::string{};
}

// 只读城市发布值，不用站点平均值合成 AQI。缺测符号、非有限值和错城数据均丢弃。
bool ParseCityAir(const std::string& body,const std::string& code,CityAir* result) {
  if(!result || code.size()!=6 || code.find_first_not_of("0123456789")!=code.npos) return false;
  json::Document doc;
  if(!json::Document::Parse(body,{},&doc,nullptr)) return false;
  auto read=[&](const cJSON* row) {
    if(!cJSON_IsObject(row)) return false;
    auto field=[&](const char* key){return cJSON_GetObjectItem(row,key);};
    auto text=[&](const char* key)->std::string {
      auto item=field(key);
      return cJSON_IsString(item)&&std::strlen(item->valuestring)<=96?item->valuestring:"";
    };
    auto number=[&](const char* key)->std::optional<double>{
      auto v=field(key);
      double n=0;
      if(cJSON_IsNumber(v))n=v->valuedouble;
      else if(cJSON_IsString(v)){
        auto s=text(key);
        const auto end=s.data()+s.size();
        const auto parsed=std::from_chars(s.data(),end,n);
        if(parsed.ec!=std::errc{}||parsed.ptr!=end)return {};
      }else return {};
      if(std::isfinite(n)&&n>=0&&n<=100000)return n;
      return {};
    };
    // 六位行政区划码独立比对，不套用污染物浓度的范围限制。
    if(auto city=field("CityCode")){
      if(cJSON_IsString(city)){
        if(text("CityCode")!=code)return false;
      }else if(!cJSON_IsNumber(city)||city->valuedouble!=std::stoi(code))return false;
    }
    auto index=number("AQI");
    if(!index || *index>500 || *index!=std::floor(*index))return false;
    CityAir air;
    air.aqi=int(*index);
    air.quality=text("Quality");
    if(air.quality.empty())air.quality=text("LEVELINDEX");
    air.time=text("TimePoint");
    if(air.time.empty())air.time=text("DATATIME");
    if(air.time.empty())air.time=text("PublishTime");
    if(air.time.size()<16 || air.time[4]!='-' || air.time[7]!='-' || air.time[13]!=':')air.time.clear();
    air.pm25=number("PM2_5");
    if(!air.pm25)air.pm25=number("PM2.5");
    if(!air.pm25)air.pm25=number("PM25");
    air.pm10=number("PM10");air.so2=number("SO2");air.no2=number("NO2");
    air.o3=number("O3");air.co=number("CO");
    *result=std::move(air);
    return true;
  };
  auto single=[&](const cJSON* node){
    if(cJSON_IsArray(node)&&cJSON_GetArraySize(node)==1)node=cJSON_GetArrayItem(node,0);
    return read(node);
  };
  // 总站首页的城市编号由六位行政区划码和发布时间构成，不能取默认定位城市。
  if(const auto* rows=cJSON_GetObjectItemCaseSensitive(doc.root(),"airList"); cJSON_IsArray(rows)){
    const cJSON* row=nullptr;
    cJSON_ArrayForEach(row,rows){
      const auto* id=cJSON_GetObjectItemCaseSensitive(row,"CITY_AIR_ID");
      if(cJSON_IsString(id) && std::string_view(id->valuestring).substr(0,6)==code)
        return read(row);
    }
    return false;
  }
  if(single(doc.root()))return true;
  for(auto name:{"data","result","CityData","AQIDataPublishLiveInfo"})
    if(single(cJSON_GetObjectItem(doc.root(),name)))return true;
  return false;
}

// 在后台共享总站 HTTPS 城市快照，切换城市或缩放地图时避免重复下载全国数据。
static bool FetchCityAir(const std::string& code, CityAir* result) {
  static std::mutex indexLock;
  static std::string body;
  static ULONGLONG expires=0;
  {
    std::lock_guard guard(indexLock);
    if(stopping) return false;
    if(GetTickCount64()>=expires){
      body=Get("www.cnemc.cn","/getIndexData.do");
      expires=GetTickCount64()+(body.empty()?30000:300000);
    }
    if(!body.empty() && ParseCityAir(body,code,result)) return true;
  }
  return !stopping && ParseCityAir(Get("air.cnemc.cn",
      "/CityData/GetAQIDataPublishLiveInfo?cityCode="+code,18007),code,result);
}

// 以与底图相同的墨卡托投影采样，缺测点保留空值，不按附近城市估算。
const Air& AirAt(const View& v,bool request) {
  static std::map<std::string,Air> cache;
  static const Air empty;
  const bool domestic=state.cnWeather;
  const auto key=std::string(domestic?"aq/cn/":"aq/global/")+v.place.name+"/"+Number(v.place.lat,5)+"/"+Number(v.place.lon,5)+"/"+std::to_string(v.zoom);
  if (!request) return cache.contains(key)?cache.at(key):empty;
  if (cache.size()>96) cache.clear();
  if (cache[key].next<=GetTickCount64()) {
    Submit(key,[v,key,domestic]() -> Result {
      Air value;
      const auto code=domestic?CityCode(v.place):std::string{};
      if(!code.empty() && FetchCityAir(code,&value.city)){
        value.time=value.city.time;
        value.next=GetTickCount64()+900000;
        return [key,value=std::move(value)]() mutable {cache[key]=std::move(value);};
      }
      std::string lat,lon;
      for (int i=0;i<9;++i) {
        const auto loc=Shift(v.place,v.zoom,(i%3-1)*cloudWidth,(i/3-1)*cloudHeight);
        if (i) {lat+=",";lon+=",";}
        lat+=Number(loc.lat,5);
        lon+=Number(loc.lon,5);
      }
      const auto body=Get("air-quality-api.open-meteo.com","/v1/air-quality?latitude="+lat+
          "&longitude="+lon+"&current=us_aqi&timezone=GMT");
      json::Document doc;
      bool ok=false;
      if (json::Document::Parse(body,{},&doc,nullptr) && cJSON_IsArray(doc.root())) {
        for (int i=0;i<9;++i) {
          auto current=Field(At(doc.root(),i),"current");
          auto aqi=Field(current,"us_aqi");
          const int n=cJSON_IsNumber(aqi) && aqi->valuedouble>=0 && aqi->valuedouble<10000
                       ? int(round(aqi->valuedouble)) : -1;
          value.samples.push_back(n);
          ok=ok || n>=0;
          if (i==4) value.time=Str(current,"time");
        }
      }
      value.cloud=AirCloud(value.samples);
      value.next=GetTickCount64()+(ok && code.empty()?900000:60000);
      return [key,value=std::move(value)]() mutable {cache[key]=std::move(value);};
    },true);
  }
  return cache[key];
}
void Visit(const View& v, double w, double h,
           const std::function<void(double, double, Image)>& fn) {
  Each(v, w, h,
       [&](double x, double y, const std::string& key, const std::string&) {
         auto it = tiles.find(key);
         fn(x, y, it == tiles.end() ? nullptr : it->second);
       });
}
void Tiles(const View& v, double w, double h) {
  Each(v, w, h,
       [mode = v.mode](double, double, std::string key, std::string path) {
         if (tiles.contains(key) ||
             (retry.contains(key) && retry.at(key) > GetTickCount64()))
           return;
         Submit(key, [=] {
           const char* hosts[] = {"tile.openstreetmap.org",
                                  "a.basemaps.cartocdn.com", "tile.memomaps.de",
                                  "server.arcgisonline.com"};
           const char* prefix[] = {
               "", "/rastertiles/voyager", "/tilegen",
               "/ArcGIS/rest/services/World_Imagery/MapServer/tile"};
           const bool domestic=path.starts_with("/appmaptile?");
           auto image = Decode(domestic ? Get(mode==3?"webst01.is.autonavi.com":"webrd02.is.autonavi.com",path)
                                        : Get(hosts[mode],prefix[mode]+path), mode);
           if (domestic && !image)
             image=Decode(Get(mode==3?"wprd01.is.autonavi.com":"webrd03.is.autonavi.com",path),mode);
           return [key, image] {
             if (!image) {
               if (retry.size() > 2048) retry.clear();
               retry[key] = GetTickCount64() + 30000;
               return;
             }
             if (fifo.size() >= 192) {
               tiles.erase(fifo.front());
               fifo.pop_front();
             }
             tiles[key] = image;
             fifo.push_back(key);
           };
         });
       });
}
void Change(View& v, const std::string& action) {
  if (action == "atlas.mode") v.mode = state.amap ? (v.mode==3?0:3) : (v.mode+1)%4;
  if (action == "atlas.home") {
    if (state.favorites.contains(i18n::Raw(i18n::S::kAtlasHome,i18n::Locale::kZhCN)))
      v.place = state.favorites.at(i18n::Raw(i18n::S::kAtlasHome,i18n::Locale::kZhCN));
    else if (!state.places[i18n::Raw(i18n::S::kAtlasRecentSearches,i18n::Locale::kZhCN)].empty())
      v.place = state.places[i18n::Raw(i18n::S::kAtlasRecentSearches,i18n::Locale::kZhCN)].front();
    else
      v = View{};
  }
  if (action == "atlas.plus") v.zoom = std::min(18, v.zoom + 1);
  if (action == "atlas.minus") v.zoom = std::max(2, v.zoom - 1);
}
void Request(const config::Widget& card, bool force) {
  if (card.type == config::WidgetType::kMap)
    Tiles(state.maps[card.id], card.width, card.height);
  if (card.type == config::WidgetType::kStocks) {
    if (card.alternate_style) {
      for (auto& code : state.Watch()) Prices(code, 0, force);
    } else
      Prices(state.Symbol(card.id), 0, force);
  }
}
// 高德凭据归 Windows 凭据管理器所有，不写配置、缓存或日志。
static wchar_t keyTarget[]=L"DesktopWidget/Amap/WebService";
bool StoreKey(const std::string& key) {
  if(key.size()!=32 || key.find_first_not_of("0123456789abcdefABCDEF")!=key.npos) return false;
  CREDENTIALW c{};
  c.Type=CRED_TYPE_GENERIC;c.TargetName=keyTarget;c.Persist=CRED_PERSIST_LOCAL_MACHINE;
  c.CredentialBlobSize=DWORD(key.size());
  c.CredentialBlob=reinterpret_cast<LPBYTE>(const_cast<char*>(key.data()));
  return CredWriteW(&c,0)!=FALSE;
}
static std::string Key() {
  PCREDENTIALW c=nullptr;
  if(!CredReadW(keyTarget,CRED_TYPE_GENERIC,0,&c)) return {};
  std::string value;
  if(c->CredentialBlobSize==32) value.assign(reinterpret_cast<char*>(c->CredentialBlob),32);
  CredFree(c);return value;
}
bool HasMapKey() { return !Key().empty(); }
static bool Coordinates(const std::string& text,Place* p) {
  return sscanf_s(text.c_str(),"%lf,%lf",&p->lon,&p->lat)==2 && abs(p->lat)<=85 && abs(p->lon)<=180;
}
static Place FromGcj(Place p) {
  auto offset=ProjectForAmap(p);p.lat+=p.lat-offset.lat;p.lon+=p.lon-offset.lon;return p;
}
std::pair<double,double> ProjectOffset(const View& view,const Place& p) {
  const auto center=ProjectForAmap(view.place);
  return {X(p,view.zoom)-X(center,view.zoom),Y(p,view.zoom)-Y(center,view.zoom)};
}
static std::vector<Place> Places(const std::string& query,const std::string& key,std::string& status) {
  std::vector<Place> list;
  if(key.empty()) {status=i18n::T(i18n::S::kMapNeedKey);return list;}
  json::Document doc;
  auto body=Get("restapi.amap.com","/v3/place/text?extensions=base&offset=7&keywords="+Encode(query)+"&key="+Encode(key));
  if(!json::Document::Parse(body,{},&doc,nullptr) || Str(doc.root(),"status")!="1") {
    status=i18n::T(i18n::S::kSearchUnavailable)+Str(doc.root(),"info");return list;
  }
  for(auto r=At(Field(doc.root(),"pois"));r && list.size()<7;r=r->next) {
    Place p{Str(r,"name"),Str(r,"cityname")+Str(r,"adname")+Str(r,"address")};
    if(!Coordinates(Str(r,"location"),&p)) continue;
    p.phone=Str(r,"tel");
    for(auto s:{&p.name,&p.address,&p.phone}) {
      std::erase_if(*s,[](unsigned char ch){return ch<32;});
      if(s->size()>1024) s->clear();
    }
    if(!p.name.empty()) list.push_back(FromGcj(p));
  }
  status=list.empty()?i18n::T(i18n::S::kNoPlace):"";
  return list;
}
// 路线由后台线程解析；结果按请求编号提交，坐标在高德投影下绘制。
void PlanRoute(std::string origin,Place destination) {
  state.routeDestination=destination;
  const auto id=++state.routeId;
  state.route.clear();state.instructions.clear();state.routeStatus=i18n::T(i18n::S::kPlanning);
  Submit("route:"+std::to_string(id),[=] {
    std::string status;
    auto key=Key();
    Place start;
    std::vector<Place> points;
    std::vector<std::string> steps;
    if(key.empty()) status=i18n::T(i18n::S::kMapNeedKey);
    else if(sscanf_s(origin.c_str(),"%lf,%lf",&start.lat,&start.lon)!=2 ||
            !(abs(start.lat)<=85 && abs(start.lon)<=180)) {
      auto results=Places(origin,key,status);
      if(!results.empty()) start=results.front();
    }
    if(status.empty()) {
      auto coords=[](Place p) {p=ProjectForAmap(p);return Number(p.lon,6)+","+Number(p.lat,6);};
      auto body=Get("restapi.amap.com","/v3/direction/driving?extensions=base&origin="+coords(start)+
                    "&destination="+coords(destination)+"&key="+Encode(key));
      json::Document doc;
      status=i18n::T(i18n::S::kNoRoute);
      if(json::Document::Parse(body,{},&doc,nullptr)) {
        auto path=At(Field(Field(doc.root(),"route"),"paths"));
        for(auto step=At(Field(path,"steps"));step && steps.size()<512;step=step->next) {
          steps.push_back(Str(step,"instruction"));
          std::istringstream line(Str(step,"polyline"));std::string pos;
          while(points.size()<30000 && std::getline(line,pos,';')) {
            Place p;if(Coordinates(pos,&p)) points.push_back(p);
          }
        }
        if(points.size()>1)
          status=Number(std::atof(Str(path,"distance").c_str())/1000,1)+" km  ·  "+
                 Number(std::atof(Str(path,"duration").c_str())/60,0)+i18n::T(i18n::S::kAtlasMin);
        else status+=" · "+Str(doc.root(),"info");
      }
    }
    return [id,status,points=std::move(points),steps=std::move(steps)]() mutable {
      if(state.routeId!=id) return;
      state.routeStatus=status;state.route=std::move(points);state.instructions=std::move(steps);
    };
  },true);
}
void Search(std::string query) {
  state.query = query;
  state.results.clear();
  state.status = i18n::T(i18n::S::kMapSearching);
  if(state.amap) {
    Submit("amap:"+query,[query] {
      std::string status;
      auto list=Places(query,Key(),status);
      return [query,status,list=std::move(list)] {
        if(state.amap && state.query==query) {state.results=list;state.status=status;}
      };
    },true);
    return;
  }
  static ULONGLONG last = 0;
  if (GetTickCount64() < last + 1050) {
    state.status = i18n::T(i18n::S::kAtlasTrySearchingLater);
    return;
  }
  last = GetTickCount64();
  Submit(
      "search:" + query,
      [query] {
        auto data = Get("nominatim.openstreetmap.org",
                        "/search?format=jsonv2&extratags=1&limit=7&accept-"
                        "language=zh-CN&q=" +
                            Encode(query));
        json::Document doc;
        std::vector<Place> list;
        if (json::Document::Parse(data, {}, &doc, nullptr)) {
          for (auto r = At(doc.root()); r; r = r->next) {
            Place p{Str(r, "name"), Str(r, "display_name"),
                    std::atof(Str(r, "lat").c_str()),
                    std::atof(Str(r, "lon").c_str())};
            auto extra = Field(r, "extratags");
            p.website = Str(extra, "website");
            if (p.website.empty()) p.website = Str(extra, "contact:website");
            p.phone = Str(extra, "phone");
            if (p.phone.empty()) p.phone = Str(extra, "contact:phone");
            for (auto field : {&p.name, &p.address, &p.phone, &p.website}) {
              std::erase_if(*field, [](unsigned char ch) { return ch < 32; });
              if (field->size() > 1024) field->clear();
            }
            if (p.name.empty()) p.name = p.address;
            if (!p.name.empty() && abs(p.lat) <= 85 && abs(p.lon) <= 180)
              list.push_back(p);
          }
        }
        return [query, list = std::move(list), error = data.empty()] {
          if (!state.amap && state.query == query) {
            state.results = list;
            state.status = error          ? i18n::T(i18n::S::kAtlasSearchUnavailable)
                           : list.empty() ? i18n::T(i18n::S::kNoPlace)
                                          : "";
          }
        };
      },
      true);
}
}  // namespace dw::app::atlas
