#pragma once
#include "ui/window.h"
#include "workspace/tools/calculator_model.h"
#include <functional>
namespace dw::app {
class CalculatorWindow final:public ui::Window {
 public:
  friend struct WorkspacePreview;
  calc::Model model;
  std::function<void(const std::string&)> copy;
 private:
  struct Key {ui::RectF rect;std::string code;};
  std::vector<Key> keys_;
  bool menu_=false,history_=false,binary_=true,unicode_=false;
  int offset_=0;
  std::string hot_;
  ULONGLONG started_=0;
  float reveal_=1,from_=0;
  LRESULT OnMessage(UINT,WPARAM,LPARAM) override;
  void Fit();
  void Press(std::string key);
  void OnPaint(ui::Canvas& c) override;
  bool HeaderControl(float x,float y) const override;
  bool OnMouseDown(float x,float y,int button) override;
  void OnMouseMove(float x,float y,bool) override;
  void OnMouseWheel(float,float,int delta) override;
  bool OnKeyDown(UINT key,UINT,UINT) override;
};
}
