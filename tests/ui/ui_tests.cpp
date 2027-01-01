#include "support/test_harness.h"
#include "workspace/tools/calculator_window.h"
#include "workspace/clock/clock_window.h"
#include "workspace/schedule/calendar_window.h"
#include "content/content_store.h"
#include "config/settings.h"
#include "gfx/window_capture.h"
#include "gfx/render_device.h"
#include "workspace/tools/monitor_window.h"
#include "common/strings.h"

#include <d2d1.h>
#include <d2d1helper.h>
#include <d2d1_1helper.h>
#include <wrl/client.h>

#include <cmath>
#include <limits>
#include <string>

#include <oleauto.h>

#include "gfx/image_asset.h"
#include "ui/accessibility.h"
#include "ui/canvas.h"
#include <wincodec.h>
#include "ui/chrome.h"
#include "ui/menu.h"
#include "geometry/geometry.h"
#include "ui/theme.h"
#include "ui/tokens.h"
#include "ui/ui_standard.h"
#include "ui/types.h"

using namespace dw;
using namespace test;

namespace dw::app {
struct WorkspacePreview {
  template<typename T>
  static void Write(T& view,const wchar_t* file) {
    std::vector<uint8_t> pixels;
    UINT w=0,h=0;
    std::string error;
    UpdateWindow(view.hwnd());
    CHECK(view.CaptureFrame(&pixels,&w,&h,&error));
    CHECK(w>0 && h>0 && pixels.size()==size_t(w)*h*4);
    CHECK(gfx::EncodeBgraPng(pixels,w,h,(WorkDir()/file).wstring(),&error));
  }
  static void Clock(ClockWindow& view){
    view.SetTab(0);
    Write(view,L"world.png");
    CHECK(view.focused_id_.empty());
    CHECK(view.card_view_.Height()>=view.workspace_tokens_.card_height-1);
    const auto map=view.map_.rect;
    view.OnMouseWheel(view.card_view_.Center().x,view.card_view_.Center().y,-WHEEL_DELTA);
    Write(view,L"world-scroll.png");
    CHECK(view.card_scroll_>0);
    CHECK_EQ(view.map_.rect.top,map.top);
    CHECK_EQ(view.map_.rect.bottom,map.bottom);
    view.SetTab(3);
    Write(view,L"timers.png");
    CHECK(ui::FindElement(view.snapshot_,"timer.again:4")!=nullptr);
    view.FocusId("timer.field:0");
    view.timer_field_=0;
    CHECK(view.OnKeyDown(VK_NUMPAD2,1,0));
    CHECK_EQ(view.timer_fields_[0],"2");
  }
  static void Calculator(CalculatorWindow& view) {
    view.SetTheme(ui::ThemePreference::kDark,"");
    Write(view,L"basic.png");
    view.Press("mode1");
    view.Press("history");
    view.started_=1;
    SendMessageW(view.hwnd(),WM_TIMER,15015,0);
    CHECK(view.started_==0);
    Write(view,L"scientific-history.png");
    view.Press("5");view.Press("+");view.Press("9");view.Press("=");
    view.Press("mode0");
    Write(view,L"basic-history.png");
    view.Press("menu");
    Write(view,L"basic-menu.png");
    view.Press("menu");
    view.Press("mode2");
    Write(view,L"programmer.png");
    view.Press("mode0");
  }
  static void Tasks(MonitorWindow& view) {
    auto snapshot=std::make_shared<data::Snapshot>();
    snapshot->enumerated=true;
    for(int i=1;i<=12;++i) {
      data::ProcessRow row{uint32_t(i),1,"Example "+std::to_string(i)};
      row.cpu=15.-i;row.threads=2*i;
      snapshot->processes.push_back(row);
    }
    snapshot->history[data::Key::kCpuUsage]={20,40,25,34,70,31,10};
    view.sample_=snapshot;
    view.SetTheme(ui::ThemePreference::kLight,"");
    Write(view,L"activity.png");
    view.SetActivity(false);
    view.SetTheme(ui::ThemePreference::kDark,"");
    Write(view,L"classic.png");
    data::Sampler sampler;
    std::string error;
    if(sampler.Initialize(&error)){
      sampler.Sample(NowUnixMs());
      Sleep(300);
      auto sample=std::make_shared<data::Snapshot>(sampler.Sample(NowUnixMs()));
      view.sample_=sample;
      view.page_=0;
      view.per_cpu_=true;
      auto values=sample->logical_cpu;
      for(auto name:{"3D","Copy","VideoEncode","VideoDecode"}){
        auto entry=sample->engines.find(name);
        values.push_back(entry==sample->engines.end()?-1.:entry->second);
      }
      view.live_={{1000,values},{1300,values}};
      Write(view,L"cpu-cores.png");
      view.page_=1;
      Write(view,L"memory.png");
      view.page_=2;
      Write(view,L"gpu-engines.png");
      view.page_=9;view.per_cpu_=false;
      view.live_.clear();
    }
  }
};
}
TEST_CASE(WorldClockFixedMapAndRecentTimerControls){
  HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
  struct Scope {bool owns;~Scope(){if(owns) CoUninitialize();}} scope{SUCCEEDED(hr)};
  runtime::TimeSession session;
  std::vector<runtime::CityEntry> cities{
    {"beijing","China Standard Time","北京",39.9,116.4,0},
    {"shanghai","China Standard Time","上海",31.2,121.5,1},
    {"hongkong","China Standard Time","香港",22.3,114.2,2},
    {"tokyo","Tokyo Standard Time","东京",35.7,139.7,3},
    {"london","GMT Standard Time","伦敦",51.5,-.1,4},
    {"auckland","New Zealand Standard Time","奥克兰",-36.8,174.7,5},
    {"seoul","Korea Standard Time","首尔",37.6,127,6}};
  std::string error;
  CHECK(session.SetCities(cities,&error));
  for(int i=1;i<=5;++i) session.RememberTimer(300000*i,i%4);
  gfx::RenderDevice device;
  CHECK(device.Initialize(&error));
  app::ClockWindow view(&session,cities,ui::WorkspaceTokens::Defaults(),ui::ThemePreference::kDark,"",[]{});
  ui::Window::Options spec;
  spec.class_name=L"TestClock016";
  spec.render_device=&device;
  spec.inset_sidebar=true;
  spec.width_dip=1047;spec.height_dip=831;
  CHECK(view.Create(nullptr,spec,&error));
  view.SetTheme(ui::ThemePreference::kDark,"");
  app::WorkspacePreview::Clock(view);
  SendMessageW(view.hwnd(),WM_CLOSE,0,0);
}

TEST_CASE(WorkspaceLifecycleFortyCycles) {
  HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
  struct Scope { bool owns; ~Scope(){if(owns) CoUninitialize();} } scope{SUCCEEDED(hr)};
  data::Service source;
  source.history_file=WorkDir()/"metrics.bin";
  app::MonitorWindow monitor(source,nullptr,nullptr);
  app::CalculatorWindow calculator;
  ui::Window::Options spec;
  spec.inset_sidebar=true;
  std::string error;
  gfx::RenderDevice device;
  CHECK(device.Initialize(&error));
  for(int i=0;i<40;++i) {
    spec.render_device=i<2?&device:nullptr;
    bool calcWindow=(i%2)==0;
    spec.class_name=calcWindow?L"TestCalculator014":L"TestMonitor014";
    spec.width_dip=calcWindow?322:960;spec.height_dip=calcWindow?550:660;
    spec.min_width_dip=320;spec.min_height_dip=420;
    ui::Window& view=calcWindow?static_cast<ui::Window&>(calculator):static_cast<ui::Window&>(monitor);
    CHECK(view.Create(nullptr,spec,&error));
    auto handle=view.hwnd();
    CHECK(IsWindow(handle));
    if(calcWindow) {
      if(i==0)app::WorkspacePreview::Calculator(calculator);
      SendMessageW(handle,WM_KEYDOWN,VK_ESCAPE,0);
      for(int k:{53,int(VK_ADD),57,int(VK_RETURN)})SendMessageW(handle,WM_KEYDOWN,k,0);
      CHECK_EQ(calculator.model.entry,"14");
    } else {
      monitor.SetActivity(i%4==1);
      monitor.Sync(false);
      for(int j=0;j<(i==1?9:1);++j)SendMessageW(handle,WM_KEYDOWN,VK_DOWN,0);
      CHECK_EQ(source.subscriber_count(),size_t(2));
      if(i==1)app::WorkspacePreview::Tasks(monitor);
      SendMessageW(handle,WM_KEYDOWN,VK_UP,0);
      CHECK_EQ(source.subscriber_count(),size_t(1));
    }
    UpdateWindow(handle);
    SendMessageW(handle,WM_CLOSE,0,0);
    CHECK(!IsWindow(handle));
    CHECK_EQ(source.subscriber_count(),size_t(0));
  }
}

TEST_CASE(SecondarySheetsFollowWindowTokens) {
  const auto tokens=ui::Tokens::Defaults();
  const ui_standard::SheetStyle light(tokens,true),dark(tokens,false);
  CHECK(&light.palette==&tokens.light);
  CHECK(&dark.palette==&tokens.dark);
  CHECK_EQ(light.corner,int(tokens.radii.window*2));
  CHECK_EQ(dark.button,int(tokens.sizes.control));
  ui_standard::SidebarMotion motion;
  motion.from=1; motion.target=0;
  CHECK_EQ(motion.Value(),0.f);
  motion.duration=140;
  motion.start=motion.Clock()-200;
  CHECK_EQ(motion.Value(),0.f);
}


// 功能：用离屏软件目标检查窗口外壳与编辑器画布的嵌套裁剪，避免依赖截图肉眼判断。
TEST_CASE(NestedRoundClipsFinishDraw) {
  const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  struct ComScope { bool owns; ~ComScope() { if (owns) CoUninitialize(); } } scope{SUCCEEDED(initialized)};
  Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
  CHECK(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&wic))));
  Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
  CHECK(SUCCEEDED(wic->CreateBitmap(128, 128, GUID_WICPixelFormat32bppPBGRA,
                                   WICBitmapCacheOnLoad, &bitmap)));
  Microsoft::WRL::ComPtr<ID2D1Factory> factory;
  CHECK(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())));
  Microsoft::WRL::ComPtr<ID2D1RenderTarget> target;
  CHECK(SUCCEEDED(factory->CreateWicBitmapRenderTarget(bitmap.Get(),
      D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE), &target)));
  const auto tokens = ui::Tokens::Defaults();
  ui::Canvas canvas(target.Get(), nullptr, tokens);
  target->BeginDraw();
  canvas.Clear({0, 0, 0, 0});
  canvas.PushRoundClip({0, 0, 128, 128}, 12);
  canvas.PushRoundClip({20, 20, 100, 100}, 10);
  canvas.FillRect({0, 0, 128, 128}, {1, 0, 0, 1});
  canvas.PopRoundClip();
  canvas.PushRoundClip({20, 20, 20, 20}, 10);
  canvas.FillRect({0, 0, 128, 128}, {0, 0, 1, 1});
  canvas.PopRoundClip();
  canvas.FillRect({105, 60, 115, 70}, {0, 1, 0, 1});
  canvas.PopRoundClip();
  CHECK(SUCCEEDED(target->EndDraw()));
  WICRect lock_rect{0, 0, 128, 128};
  Microsoft::WRL::ComPtr<IWICBitmapLock> locked;
  CHECK(SUCCEEDED(bitmap->Lock(&lock_rect, WICBitmapLockRead, &locked)));
  UINT stride = 0, length = 0;
  BYTE* pixels = nullptr;
  CHECK(SUCCEEDED(locked->GetStride(&stride)));
  CHECK(SUCCEEDED(locked->GetDataPointer(&length, &pixels)));
  CHECK(length >= stride * 128);
  CHECK(pixels[60 * stride + 60 * 4 + 2] == 255);
  CHECK(pixels[65 * stride + 110 * 4 + 1] == 255);
  CHECK(pixels[0 * stride + 0 * 4 + 3] == 0);
}

namespace {

Microsoft::WRL::ComPtr<ID2D1Factory> CreateFactory() {
  Microsoft::WRL::ComPtr<ID2D1Factory> factory;
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf()))) {
    throw Failure("D2D factory creation failed");
  }
  return factory;
}

D2D1_RECT_F BoundsOf(ID2D1PathGeometry* geometry) {
  D2D1_RECT_F bounds{};
  if (FAILED(geometry->GetBounds(D2D1::IdentityMatrix(), &bounds))) {
    throw Failure("path bounds query failed");
  }
  return bounds;
}

class FakeAccessibleHost final : public ui::AccessibleHost {
 public:
  int invoked = 0;
  int focused = 0;

  int AccessibleChildCount() const override { return 2; }
  bool AccessibleChild(int index, ui::AccessibleNode* node) const override {
    if (!node || index < 0 || index > 1) return false;
    *node = ui::AccessibleNode{};
    node->child_id = index + 1;
    node->action_id = 40 + index;
    node->name = index == 0 ? L"主按钮" : L"设置";
    node->role = index == 0 ? L"button" : L"checkbox";
    node->value = index == 0 ? L"" : L"on";
    node->rect = ui::RectF{10.0f, 10.0f, 110.0f, 40.0f};
    node->focused = index == 1;
    node->selected = index == 1;
    node->disabled = false;
    return true;
  }
  bool AccessibleHitTest(float, float, int*) const override { return false; }
  void AccessibleInvoke(int action_id) override {
    if (action_id == 40) ++invoked;
  }
  void AccessibleFocus(int action_id) override { focused = action_id; }
  std::wstring AccessibleWindowName() const override { return L"测试窗口"; }
  HWND AccessibleHwnd() const override { return nullptr; }
};

}  // namespace

TEST_CASE(AccessibleProviderExposesNamesRolesStatesAndActions) {
  FakeAccessibleHost host;
  Microsoft::WRL::ComPtr<IAccessible> accessible;
  CHECK(SUCCEEDED(ui::CreateAccessible(&host, &accessible)));
  long count = 0;
  CHECK(SUCCEEDED(accessible->get_accChildCount(&count)));
  CHECK_EQ(count, 2L);
  VARIANT child{};
  VariantInit(&child);
  child.vt = VT_I4;
  child.lVal = 1;
  BSTR name = nullptr;
  CHECK(SUCCEEDED(accessible->get_accName(child, &name)));
  CHECK(std::wstring(name ? name : L"") == std::wstring(L"主按钮"));
  SysFreeString(name);
  VARIANT role{};
  CHECK(SUCCEEDED(accessible->get_accRole(child, &role)));
  CHECK_EQ(role.vt, static_cast<USHORT>(VT_I4));
  CHECK_EQ(role.lVal, static_cast<long>(ROLE_SYSTEM_PUSHBUTTON));
  child.lVal = 2;
  VARIANT state{};
  CHECK(SUCCEEDED(accessible->get_accState(child, &state)));
  CHECK((state.lVal & STATE_SYSTEM_FOCUSED) != 0);
  CHECK((state.lVal & STATE_SYSTEM_SELECTED) != 0);
  CHECK(SUCCEEDED(accessible->accDoDefaultAction(child)));
  // 第二个节点没有默认动作，provider 仍会调用宿主；这里只验证第一个动作。
  child.lVal = 1;
  CHECK(SUCCEEDED(accessible->accDoDefaultAction(child)));
  CHECK_EQ(host.invoked, 1);
  child.lVal = 2;
  CHECK(SUCCEEDED(accessible->accSelect(SELFLAG_TAKEFOCUS, child)));
  CHECK_EQ(host.focused, 41);
}

// 功能：图片后台解码、失败状态、target 上传与 Canvas 只读绘制；绘制不再读文件。
TEST_CASE(ImageAssetServiceDecodesOffThreadAndCanvasDrawsBitmap) {
  const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  struct ComScope { bool owns; ~ComScope() { if (owns) CoUninitialize(); } } scope{
      SUCCEEDED(initialized)};
  gfx::ImageAssetService service;
  service.Start();
  auto asset = service.Request(SourceDir() / L"tests" / L"fixtures" / L"assets" / L"pixel.png",
                               2048);
  for (int i = 0; i < 200 && asset->status() == gfx::ImageAssetState::kPending; ++i) {
    Sleep(10);
  }
  CHECK(asset->status() == gfx::ImageAssetState::kReady);
  CHECK_EQ(asset->pixels.width, 16u);
  CHECK_EQ(asset->pixels.height, 16u);

  auto missing = service.Request(
      SourceDir() / L"tests" / L"fixtures" / L"assets" / L"missing.png", 2048);
  for (int i = 0; i < 200 && missing->status() == gfx::ImageAssetState::kPending; ++i) {
    Sleep(10);
  }
  CHECK(missing->status() == gfx::ImageAssetState::kError);
  CHECK(!missing->error.empty());

  Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
  CHECK(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&wic))));
  Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
  CHECK(SUCCEEDED(wic->CreateBitmap(64, 64, GUID_WICPixelFormat32bppPBGRA,
                                   WICBitmapCacheOnLoad, &bitmap)));
  Microsoft::WRL::ComPtr<ID2D1Factory> factory;
  CHECK(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                    factory.GetAddressOf())));
  Microsoft::WRL::ComPtr<ID2D1RenderTarget> target;
  CHECK(SUCCEEDED(factory->CreateWicBitmapRenderTarget(
      bitmap.Get(), D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE), &target)));
  std::string error;
  auto uploaded = service.AcquireBitmap(asset, target.Get(), &error);
  CHECK(uploaded != nullptr);
  CHECK(service.upload_count() == 1);
  // 再次取得同一 target 的位图不应重复上传。
  CHECK(service.AcquireBitmap(asset, target.Get(), &error).Get() == uploaded.Get());
  CHECK(service.upload_count() == 1);

  ui::Canvas canvas(target.Get(), nullptr, ui::Tokens::Defaults());
  target->BeginDraw();
  canvas.Clear({0, 0, 0, 0});
  CHECK(canvas.DrawBitmap(uploaded.Get(), ui::RectF{0.0f, 0.0f, 32.0f, 16.0f},
                          "contain", 1.0f));
  CHECK(SUCCEEDED(target->EndDraw()));
  WICRect lock_rect{0, 0, 64, 64};
  Microsoft::WRL::ComPtr<IWICBitmapLock> locked;
  CHECK(SUCCEEDED(bitmap->Lock(&lock_rect, WICBitmapLockRead, &locked)));
  UINT stride = 0, length = 0;
  BYTE* pixels = nullptr;
  CHECK(SUCCEEDED(locked->GetStride(&stride)));
  CHECK(SUCCEEDED(locked->GetDataPointer(&length, &pixels)));
  CHECK(length >= stride * 64);
  // 16x16 源图在 32x16 的 contain 区域中居中到 x=8..24。
  CHECK_EQ(static_cast<int>(pixels[8 * stride + 2 * 4 + 3]), 0);
  CHECK_EQ(static_cast<int>(pixels[8 * stride + 12 * 4 + 3]), 255);
  CHECK_EQ(static_cast<int>(pixels[8 * stride + 29 * 4 + 3]), 0);
  service.ReleaseTarget(target.Get());
  service.Stop();
}

#include "motion_tests.inc"

// 在真实窗口消息中检查第一帧。不能靠后续鼠标移动或日程数据更新纠正旧布局。
TEST_CASE(CalendarReflowsOnMaximizeMinimizeAndRestore) {
  const HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
  struct RestoreDevice {
    gfx::RenderDevice* original;
    bool owns;
    ~RestoreDevice() { ui::Window::shared_device=original; if(owns)CoUninitialize(); }
  } restore{ui::Window::shared_device,SUCCEEDED(hr)};
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  ui::Window::shared_device=&device;
  content::Store store;
  config::UserSettings settings;
  app::CalendarWindow view(&store,&settings,{},ui::ThemePreference::kDark,{}, {});
  CHECK(view.Show(nullptr,{40,40,1100,820},96,&error));
  const HWND hwnd=view.hwnd();
  auto check_layout=[&] {
    UpdateWindow(hwnd);
    RECT bounds{};
    CHECK(GetClientRect(hwnd,&bounds));
    const auto& snap=view.snapshot();
    CHECK_NEAR(snap.width,bounds.right*96.f/view.dpi(),.1);
    CHECK_NEAR(snap.height,bounds.bottom*96.f/view.dpi(),.1);
    int cells=0;
    for(const auto& item:snap.elements)
      if(item.action.kind==ui::SnapshotActionKind::kGridCell && item.action.target!="mini") {
        CHECK(item.draw.right<=snap.width+1 && item.draw.bottom<=snap.height+1);
        const auto center=item.draw.Center();
        const ui::SnapshotElement* hit=nullptr;
        CHECK(ui::HitSnapshot(snap,center.x,center.y,&hit) && hit==&item);
        ++cells;
      }
    CHECK_EQ(cells,42);
  };
  UpdateWindow(hwnd);
  ShowWindow(hwnd,SW_MAXIMIZE);
  CHECK(IsZoomed(hwnd));
  check_layout();
  const auto gen=view.snapshot().generation;
  // 标题栏与系统菜单的状态变化可能经停靠栏异步通知。只泵送本窗口的消息，
  // 每次到达目标状态后立即检查布局，不等下一次重排或用户输入。
  auto change_state=[hwnd](WPARAM command,bool minimized){
    const auto deadline=GetTickCount64()+2000;
    CHECK(PostMessageW(hwnd,WM_SYSCOMMAND,command,0));
    while(IsWindow(hwnd) && (IsIconic(hwnd)!=FALSE)!=minimized && GetTickCount64()<deadline){
      MSG msg{};
      if(PeekMessageW(&msg,hwnd,0,0,PM_REMOVE)){
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }else MsgWaitForMultipleObjects(0,nullptr,FALSE,10,QS_ALLINPUT);
    }
    CHECK(IsWindow(hwnd));
    CHECK((IsIconic(hwnd)!=FALSE)==minimized);
  };
  change_state(SC_MINIMIZE,true);
  change_state(SC_RESTORE,false);
  check_layout();
  CHECK(view.snapshot().generation>gen);
  if(IsZoomed(hwnd)) ShowWindow(hwnd,SW_RESTORE);
  check_layout();
  SetWindowPos(hwnd,nullptr,0,0,1200,850,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
  check_layout();
  view.Destroy();
  device.Shutdown();
}

TEST_CASE(BezierRoundedRectUsesRequestedBoundsAndClampsRadius) {
  auto factory = CreateFactory();
  ID2D1PathGeometry* geometry = nullptr;
  CHECK(SUCCEEDED(ui::CreateBezierRoundedRect(
      factory.Get(), D2D1::RectF(10.0f, 20.0f, 110.0f, 80.0f), 18.0f, &geometry)));
  CHECK(geometry != nullptr);
  const D2D1_RECT_F normal = BoundsOf(geometry);
  geometry->Release();
  CHECK_NEAR(normal.left, 10.0, 0.01);
  CHECK_NEAR(normal.top, 20.0, 0.01);
  CHECK_NEAR(normal.right, 110.0, 0.01);
  CHECK_NEAR(normal.bottom, 80.0, 0.01);

  geometry = nullptr;
  CHECK(SUCCEEDED(ui::CreateBezierRoundedRect(
      factory.Get(), D2D1::RectF(0.0f, 0.0f, 80.0f, 40.0f), 500.0f, &geometry)));
  const D2D1_RECT_F clamped = BoundsOf(geometry);
  geometry->Release();
  CHECK_NEAR(clamped.left, 0.0, 0.01);
  CHECK_NEAR(clamped.top, 0.0, 0.01);
  CHECK_NEAR(clamped.right, 80.0, 0.01);
  CHECK_NEAR(clamped.bottom, 40.0, 0.01);

  geometry = nullptr;
  CHECK(SUCCEEDED(ui::CreateBezierRoundedRect(
      factory.Get(), D2D1::RectF(0.0f, 0.0f, 40.0f, 24.0f), 0.0f, &geometry)));
  CHECK(geometry != nullptr);
  const D2D1_RECT_F square = BoundsOf(geometry);
  geometry->Release();
  CHECK_NEAR(square.right, 40.0, 0.01);
  CHECK_NEAR(square.bottom, 24.0, 0.01);
}

TEST_CASE(BezierMaskAndSemanticSizes) {
  auto region=ui::BezierRegion(0,0,160,100,48,48);
  CHECK(region!=nullptr);
  CHECK(!PtInRegion(region,0,0));
  CHECK(PtInRegion(region,6,6));
  CHECK(ui::ContainsRoundedRect(160,100,24,6,6));
  CHECK(!ui::ContainsRoundedRect(160,100,24,1,1));
  ui::CornerMask mask;
  std::vector<uint32_t> pixels(160*100,0xffffffu);
  mask.Apply(pixels.data(),160,100,48);
  CHECK_EQ(pixels.front(),0u);
  CHECK_EQ(pixels[80],0xffffffffu);
  bool partial=false;
  for (int y=0;y<24;++y) for (int x=0;x<24;++x) {
    const auto color=pixels[y*160+x];
    CHECK_EQ(color,pixels[(99-y)*160+159-x]);
    CHECK_EQ(color,(color>>24)*0x01010101u);
    if (color && color!=0xffffffffu) partial=true;
  }
  CHECK(partial);
  DeleteObject(region);
  ui::Typography type;
  CHECK_EQ(type.Size(14),type.body.size);
  CHECK_EQ(type.Size(12),type.caption.size);
  CHECK_EQ(type.Size(30),type.heading.size);
  CHECK_EQ(type.Size(89),89.f);
}

TEST_CASE(BezierRoundedRectRejectsIllegalInputAndClearsOutput) {
  auto factory = CreateFactory();
  ID2D1PathGeometry* geometry = reinterpret_cast<ID2D1PathGeometry*>(0x1);
  CHECK_EQ(ui::CreateBezierRoundedRect(nullptr, D2D1::RectF(0, 0, 10, 10), 2, &geometry),
           E_POINTER);
  CHECK(geometry == nullptr);
  geometry = reinterpret_cast<ID2D1PathGeometry*>(0x1);
  CHECK_EQ(ui::CreateBezierRoundedRect(factory.Get(), D2D1::RectF(0, 0, 10, 10), 2, nullptr),
           E_POINTER);
  CHECK(geometry == reinterpret_cast<ID2D1PathGeometry*>(0x1));
  geometry = reinterpret_cast<ID2D1PathGeometry*>(0x1);
  CHECK_EQ(ui::CreateBezierRoundedRect(factory.Get(), D2D1::RectF(0, 0, 0, 10), 2, &geometry),
           E_INVALIDARG);
  CHECK(geometry == nullptr);
  geometry = reinterpret_cast<ID2D1PathGeometry*>(0x1);
  CHECK_EQ(ui::CreateBezierRoundedRect(factory.Get(), D2D1::RectF(0, 0, 10, 10), -1, &geometry),
           E_INVALIDARG);
  CHECK(geometry == nullptr);
  geometry = reinterpret_cast<ID2D1PathGeometry*>(0x1);
  CHECK_EQ(ui::CreateBezierRoundedRect(
               factory.Get(),
               D2D1::RectF(0, 0, std::numeric_limits<float>::quiet_NaN(), 10), 2, &geometry),
           E_INVALIDARG);
  CHECK(geometry == nullptr);
}

TEST_CASE(GeometryCacheReturnsSameGeometryForSameKey) {
  auto factory = CreateFactory();
  ui::GeometryCache cache(factory.Get());
  auto first = cache.Get(120.0f, 80.0f, 12.0f);
  auto second = cache.Get(120.0f, 80.0f, 12.0f);
  CHECK(first != nullptr);
  CHECK(first.Get() == second.Get());
  CHECK(first.Get() != cache.Get(120.1f, 80.0f, 12.0f).Get());
  CHECK(cache.Get(0.0f, 10.0f, 2.0f) == nullptr);
}

TEST_CASE(DesignTokensLoadAndEnforceUserCurve) {
  ui::Tokens tokens;
  std::string error;
  CHECK(tokens.LoadFromFile(SourceDir() / L"resources" / L"design_tokens.json", &error));
  CHECK_NEAR(tokens.curve_handle, 0.675, 1e-7);
  CHECK_NEAR(tokens.curve_epsilon, 0.000155, 1e-9);
  CHECK_NEAR(tokens.radii.window, 24.0, 0.01);
  CHECK_NEAR(tokens.radii.card, 12.0, 0.01);
  CHECK_NEAR(tokens.sizes.titlebar, 44.0, 0.01);
  CHECK_NEAR(tokens.sizes.traffic_step, 23.0, 0.01);
  CHECK(ui::ContrastRatio(tokens.dark.text, tokens.dark.window) >= 4.5f);
  CHECK(ui::ContrastRatio(tokens.light.text, tokens.light.window) >= 4.5f);
  CHECK(ui::ContrastRatio(tokens.dark.border, tokens.dark.card) >= 3.0f);
  CHECK(ui::ContrastRatio(tokens.light.border, tokens.light.card) >= 3.0f);

  ui::Tokens tampered;
  CHECK(!ui::ParseTokens(
      "{\"schema_version\":1,\"curve\":{\"handle_factor\":0.6,\"epsilon_factor\":0.000155},"
      "\"dark\":{},\"light\":{}}",
      &tampered, &error));
}

// 预览与实际菜单共用布局。通过导出的预乘像素检查轮廓和两种主题的尺寸。
TEST_CASE(Build032MenuOpaqueEdge) {
  ui::Tokens tokens;
  std::string error;
  CHECK(tokens.LoadFromFile(SourceDir() / L"resources" / L"design_tokens.json", &error));
  CHECK_NEAR(tokens.context_menu.radius, 18, .01);
  CHECK_NEAR(tokens.context_menu.row, 30, .01);
  CHECK_NEAR(tokens.context_menu.glass_blur_dip, 5.f, .01);
  CHECK_NEAR(tokens.popup_edge.gaussian_blur_dip, 24.f, .01);
  CHECK_EQ(tokens.context_menu.body.weight, 600);
  const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  struct ComScope { bool owns; ~ComScope() { if (owns) CoUninitialize(); } } scope{SUCCEEDED(hr)};
  Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
  CHECK(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&wic))));
  ui::PopupMenu menu;
  gfx::DecodedPixels dark, light;
  for (bool is_dark : {true, false}) {
    const auto path = WorkDir() / (is_dark ? L"menu-dark.png" : L"menu-light.png");
    CHECK(menu.CapturePreview(path, is_dark, &error, {}, 96));
    auto& pixels = is_dark ? dark : light;
    CHECK(gfx::DecodeImageToBgra(wic.Get(), path, 4096, 4096 * 4096, &pixels, &error));
    CHECK(pixels.width > 100 && pixels.height > 100);
    CHECK_EQ(pixels.bgra[3], 0);
    const auto alpha = [&](UINT x, UINT y) { return pixels.bgra[y * pixels.pitch + x * 4 + 3]; };
    const auto x = pixels.width / 2;
    CHECK_EQ(alpha(x, 6), 255);
    if (!ui::SystemHighContrastEnabled()) {
      const auto blue = [&](UINT col,UINT y){return pixels.bgra[y*pixels.pitch+col*4];};
      CHECK(blue(x,0)>blue(x,6));
      CHECK(blue(x,pixels.height-1)>blue(x,6));
      CHECK(blue(0,pixels.height/2)<blue(x,6));
    }
  }
  CHECK_EQ(dark.width, light.width);
  CHECK_EQ(dark.height, light.height);
  if (!ui::SystemHighContrastEnabled())
    CHECK(dark.bgra[dark.pitch * 6 + dark.width * 2] < light.bgra[light.pitch * 6 + light.width * 2]);
}

// 功能：用两色替身验证真实设备上的壁纸裁块传递及复用边界，不读取桌面内容。
TEST_CASE(Build032MenuMaterials) {
  if (ui::SystemHighContrastEnabled() || !ui::SystemTransparencyEnabled()) return;
  const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  struct ComScope { bool owns; ~ComScope() { if (owns) CoUninitialize(); } } scope{SUCCEEDED(hr)};
  std::string error;
  gfx::RenderDevice device;
  CHECK(device.Initialize(&error));
  struct Restore {
    gfx::RenderDevice* original = ui::Window::shared_device;
    ~Restore() { ui::PopupMenu::SetContextGlass({}); ui::Window::shared_device = original; }
  } restore;
  int frame = 0;
  ui::Window::shared_device = &device;
  auto selected=ui::MenuMaterial::Glass;
  ui::PopupMenu::SetContextGlass([&](const RECT& bounds, float dpi, float radius,
                                     ui::MenuMaterial mode, const ui::Color& fill) {
    CHECK(mode==selected && mode!=ui::MenuMaterial::Solid);
    CHECK(fill.a>0 && fill.a<1);
    CHECK_NEAR(dpi, 96, .01);
    CHECK_NEAR(radius, 18, .01);
    CHECK(bounds.right - bounds.left >= 208);
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> tile;
    CHECK(SUCCEEDED(device.d2d_device()->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&dc)));
    const auto size=D2D1::SizeU(bounds.right-bounds.left,bounds.bottom-bounds.top);
    const auto format=D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED);
    const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,format);
    CHECK(SUCCEEDED(dc->CreateBitmap(size,nullptr,0,props,&tile)));
    dc->SetTarget(tile.Get());
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(++frame == 1 ? D2D1::ColorF::Red : D2D1::ColorF::Blue));
    CHECK(SUCCEEDED(dc->EndDraw()));
    dc->SetTarget(nullptr);
    return tile;
  },[&]{return selected;});
  ui::PopupMenu menu;
  for (int i = 0; i < 2; ++i) {
    selected=i==0?ui::MenuMaterial::Glass:ui::MenuMaterial::Blur;
    const auto path = WorkDir() / (i == 0 ? L"menu-red.png" : L"menu-blue.png");
    CHECK(menu.CapturePreview(path, true, &error, {}, 96));
    CHECK_EQ(frame, i + 1);
    gfx::DecodedPixels pixels;
    CHECK(gfx::DecodeImageToBgra(device.wic_factory(), path, 4096, 4096 * 4096, &pixels, &error));
    const auto* center = pixels.bgra.data() + pixels.pitch * 6 + pixels.width * 2;
    CHECK_EQ(center[3],255);
    CHECK(i == 0 ? center[2] > center[0] + 40 : center[0] > center[2] + 40);
  }
  selected=ui::MenuMaterial::Solid;
  CHECK(menu.CapturePreview(WorkDir()/L"menu-solid.png",true,&error,{},96));
  CHECK_EQ(frame,2);
}

// 以实际常见树形结构覆盖子菜单、勾选、禁用、快捷键与步进器，离屏绘制不触发命令。
TEST_CASE(ContextMenuKeepsCommandTree) {
  const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  struct ComScope { bool owns; ~ComScope() { if (owns) CoUninitialize(); } } scope{SUCCEEDED(hr)};
  Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
  CHECK(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&wic))));
  int count = 2;
  std::vector<ui::MenuItem> tree{
      {L"编辑日历", L"Ctrl+E", 41},
      {L"", L"", 0, false, false, true},
      {L"尺寸", L"", 0, false, false, false,
       {{L"小", L"", 51, false, true}, {L"大", L"", 52, true}}},
      {L"Columns", L"", 61, false, false, false, {}, 0, &count}};
  ui::PopupMenu menu;
  std::string error;
  auto render = [&](const auto& items, UINT dpi, const wchar_t* file) {
    gfx::DecodedPixels pixels;
    CHECK(menu.CapturePreview(WorkDir()/file, true, &error, items, dpi));
    CHECK(gfx::DecodeImageToBgra(wic.Get(), WorkDir()/file, 4096, 4096 * 4096, &pixels, &error));
    return pixels;
  };
  const auto parent = render(tree, 96, L"parent.png");
  CHECK_EQ(parent.height, 2u * 8 + 3 * 30 + 9);
  const auto child = render(tree[2].submenu, 144, L"submenu.png");
  CHECK_EQ(child.height, (2u * 8 + 2 * 30) * 3 / 2);
  CHECK_EQ(count, 2);
  CHECK_EQ(tree[0].command, 41);
  CHECK(tree[0].shortcut == L"Ctrl+E" && tree[1].separator);
  CHECK(tree[2].command == 0 && tree[2].submenu.size() == 2);
  CHECK(tree[2].submenu[0].checked && tree[2].submenu[1].disabled);
  CHECK_EQ(tree[2].submenu[1].command, 52);
  tree[0].label.assign(180, L'W');
  const auto wrapped = render(tree, 96, L"wrapped.png");
  CHECK(wrapped.width <= 620 && wrapped.height > parent.height);
}

TEST_CASE(InsetChromeAndMonitorWorkAreas) {
  auto layout=ui::LayoutChrome(725,ui::Tokens::Defaults(),true);
  CHECK_NEAR(layout.close.Center().x,27,0.01);
  CHECK_NEAR(layout.minimize.Center().x,50,0.01);
  CHECK_NEAR(layout.maximize.Center().x,73,0.01);
  CHECK_NEAR(layout.close.Center().y,26,0.01);
  RECT tile{};
  const RECT work{-1921,40,0,1080};
  CHECK(ui::TileBounds(work,0,800,560,&tile));
  CHECK_EQ(tile.right,-961);
  CHECK(!ui::TileBounds(work,4,800,560,&tile));
  CHECK(ui::TileBounds(work,7,800,500,&tile));
  CHECK_EQ(tile.left,-961);
  CHECK_EQ(tile.top,560);
  CHECK_EQ(tile.bottom,1080);
  CHECK(!ui::TileBounds(work,9,0,0,&tile));
}

TEST_CASE(ChromeLayoutKeepsIndependentTrafficHits) {
  ui::Tokens tokens = ui::Tokens::Defaults();
  const ui::ChromeLayout layout = ui::LayoutChrome(1080.0f, tokens);
  CHECK_NEAR(layout.close.Width(), tokens.sizes.traffic_hit_width, 0.01);
  CHECK_NEAR(layout.close.Height(), tokens.sizes.traffic_hit_height, 0.01);
  CHECK_NEAR((layout.minimize.left + layout.minimize.right) * 0.5 -
                 (layout.close.left + layout.close.right) * 0.5,
             tokens.sizes.traffic_step, 0.01);
  CHECK(ui::HitTestChrome(
            layout, static_cast<float>((layout.close.left + layout.close.right) * 0.5),
            static_cast<float>((layout.close.top + layout.close.bottom) * 0.5)) ==
        ui::ChromeAction::kClose);
  CHECK(ui::HitTestChrome(
            layout, static_cast<float>((layout.minimize.left + layout.minimize.right) * 0.5),
            static_cast<float>((layout.minimize.top + layout.minimize.bottom) * 0.5)) ==
        ui::ChromeAction::kMinimize);
  CHECK(ui::HitTestChrome(
            layout, static_cast<float>((layout.maximize.left + layout.maximize.right) * 0.5),
            static_cast<float>((layout.maximize.top + layout.maximize.bottom) * 0.5)) ==
        ui::ChromeAction::kMaximize);
  CHECK(ui::HitTestChrome(layout, 500.0f, 20.0f) == ui::ChromeAction::kNone);
}

TEST_CASE(ThemePreferenceAndColorParsingAreDeterministic) {
  ui::Tokens tokens = ui::Tokens::Defaults();
  const ui::EffectiveTheme dark = ui::ResolveTheme(tokens, ui::ThemePreference::kDark, "");
  CHECK(dark.dark);
  CHECK_EQ(dark.id, std::string("dark"));
  const ui::EffectiveTheme light = ui::ResolveTheme(tokens, ui::ThemePreference::kLight, "");
  CHECK(!light.dark);
  CHECK_EQ(light.id, std::string("light"));
  ui::Color color;
  CHECK(ui::ParseColor("#0A84FF", &color));
  CHECK_NEAR(color.r, 10.0 / 255.0, 0.0001);
  CHECK_NEAR(color.a, 1.0, 0.0001);
  CHECK(ui::ParseColor("#0A84FF80", &color));
  CHECK_NEAR(color.a, 128.0 / 255.0, 0.0001);
  CHECK(!ui::ParseColor("#XYZ", &color));
  CHECK(!ui::ParseColor("0A84FF", &color));
}

TEST_CASE(UiStandardMeasuresSettingRowsAndStacksNarrowLayouts) {
  const ui::Tokens tokens = ui::Tokens::Defaults();
  const ui_standard::SettingRowMetrics metrics = ui_standard::Metrics(tokens);
  const float control = ui_standard::ControlHeight(tokens);
  CHECK(control >= 20.0f);
  CHECK(ui_standard::ControlHeight(tokens, ui_standard::ControlTier::kSmall) < control);
  CHECK(ui_standard::ControlHeight(tokens, ui_standard::ControlTier::kLarge) > control);

  const ui_standard::RowLayout wide =
      ui_standard::LayoutSettingRow(720.0f, metrics, 20.0f, control);
  CHECK(!wide.stacked);
  CHECK(wide.height >= metrics.min_height);
  CHECK(wide.text.right < wide.action.left);
  CHECK(wide.action.right <= 720.0f - metrics.padding + 0.001f);

  const ui_standard::RowLayout narrow =
      ui_standard::LayoutSettingRow(300.0f, metrics, 44.0f, control);
  CHECK(narrow.stacked);
  CHECK(narrow.action.top >= narrow.text.bottom);
  CHECK(narrow.height >= narrow.action.bottom);

  const ui_standard::RowLayout invalid =
      ui_standard::LayoutSettingRow(-1.0f, metrics, 20.0f, control);
  CHECK_EQ(invalid.height, 0.0f);
  CHECK(invalid.text.Width() == 0.0f);

  const ui::Palette& palette = tokens.dark;
  CHECK_NEAR(ui_standard::ResolveColor(palette, ui_standard::ColorRole::kError).r,
             palette.error.r, 0.0001);
  CHECK_NEAR(ui_standard::ResolveText(tokens, ui_standard::TextRole::kTitle).size,
             tokens.typography.title.size, 0.001);
}

TEST_CASE(MaximizeUsesCurrentMonitorWorkArea) {
  MONITORINFO monitor{};
  monitor.rcMonitor = {-1920, -200, 0, 880};
  monitor.rcWork = {-1880, -168, 0, 786};
  MINMAXINFO limits{};
  CHECK(ui::MaximizeBounds(monitor, &limits));
  CHECK_EQ(limits.ptMaxPosition.x, 40L);
  CHECK_EQ(limits.ptMaxPosition.y, 32L);
  CHECK_EQ(limits.ptMaxSize.x, 1880L);
  CHECK_EQ(limits.ptMaxSize.y, 954L);
  monitor.rcWork = monitor.rcMonitor;
  CHECK(ui::MaximizeBounds(monitor, &limits));
  CHECK_EQ(limits.ptMaxPosition.y, 0L);
  CHECK_EQ(limits.ptMaxSize.y, 1080L);
  monitor.rcWork = {};
  CHECK(!ui::MaximizeBounds(monitor, &limits));
}
