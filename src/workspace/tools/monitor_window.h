#include "widget/usage.h"
#pragma once
// 监控面板仅消费采样线程快照。使用时间由 UI
// 线程串行累计和清空，不保存路径或标题。
#include <array>
#include <future>
#include <deque>
#include "data/data.h"
#include "system/system_services.h"
#include "ui/window.h"

namespace dw::app {
UsageSummary ReadUsage(int ago=0);

void ToggleUsage();
int UsageCategory(const std::string& name);
void SetUsageCategory(const std::string& name,int category);
class MonitorWindow final : public ui::Window {
 public:
  MonitorWindow(data::Service& source, system::AudioService* audio,
                system::BrightnessService* brightness);
  void Update(std::shared_ptr<const data::Snapshot> sample);
  void Sync(bool locked);
  void Flush();
  void SetActivity(bool enabled) { activity_=enabled; if(hwnd()) Invalidate(); }
  ~MonitorWindow() override;
  friend struct WorkspacePreview;
  friend UsageSummary ReadUsage(int);
  friend void ToggleUsage();
  friend int UsageCategory(const std::string&);
  friend void SetUsageCategory(const std::string&,int);
  std::map<std::string,int> categories_;

 protected:
  void OnLocaleChanged() override;
  void OnPaint(ui::Canvas& c) override;
  bool OnMouseDown(float x, float y, int button) override;
  void OnMouseMove(float x, float y, bool down) override;
  void OnMouseWheel(float, float, int delta) override;
  bool OnKeyDown(UINT key, UINT, UINT) override;
  void OnCloseView();
  void OnDestroyed() override { OnCloseView(); }
  void OnMinimized() override { OnCloseView(); }
  void OnRestored() override { Sync(locked_); }

 private:
  data::Service& source_;
  system::AudioService* audio_;
  system::BrightnessService* brightness_;
  std::shared_ptr<const data::Snapshot> sample_;
  std::vector<data::Bucket> series_;
  std::map<std::string, int64_t> usage_;
  std::filesystem::path file_;
  using Icon=std::shared_ptr<const scene::HostImage>;
  std::map<std::string,Icon> icons_;
  std::future<Icon> pending_icon_;
  std::string icon_name_;
  void RequestIcon(const std::string& name,const wchar_t* file);
  bool tracking_ = false, locked_ = false;
  int64_t last_ = 0, save_ = 0;
  int page_ = 0, scale_ = 0, scroll_ = 0, cursor_ = -1;
  ui::RectF plot_{};
  bool per_cpu_=false;
  std::deque<std::pair<int64_t,std::vector<double>>> live_;
  LRESULT OnMessage(UINT,WPARAM,LPARAM) override;
  std::string status_;
  using Identity=std::pair<uint32_t,uint64_t>;
  bool activity_=true,mine_=false,descending_=true;
  int metric_=0,column_=1;
  Identity selection_{};
  std::string filter_;
  struct TaskHit { ui::RectF rect; int action; Identity identity; };
  std::vector<TaskHit> taskHits_;
  bool HeaderControl(float x,float y) const override {
    if(page_==9)for(const auto& hit:taskHits_)if(hit.rect.Contains(x,y))return true;
    return false;
  }
  void PaintTasks(ui::Canvas& c);
  void TaskAction(int action,Identity id);
  void OnMouseDoubleClick(float x,float y) override;
  void Query();
};
}  // namespace dw::app
