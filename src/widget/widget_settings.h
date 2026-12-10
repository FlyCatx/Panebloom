#pragma once

// 功能：新组件的类型化参数描述。管理界面据此生成表单，不在页面里硬编码每个
// 组件的键；值仍保存在每实例 settings 对象中，读写都经过边界校验。
// 线程：纯函数，只操作内存对象。

#include <string>
#include <vector>

#include "config/config.h"
#include "i18n/localization.h"

namespace dw::widget {

enum class FieldType { kText, kNumber, kBool, kChoice };

struct Field {
  const char* key = "";
  i18n::S label = i18n::S::kCommonSettings;
  FieldType type = FieldType::kText;
  double minimum = 0.0;
  double maximum = 0.0;
  int maximum_length = 128;
  const char* const* choices = nullptr;
  int choice_count = 0;
  const char* default_value = "";
};

const std::vector<Field>& Fields(config::WidgetType type);
bool HasSettingsPreview(config::WidgetType type);
bool CanResetSettings(config::WidgetType type);
bool ResetSettings(config::Widget* widget);

// 功能：列表型设置的列定义。当前覆盖链接、日程、习惯和课程表；管理界面按列
// 生成输入框，提交时按列写回数组对象。
struct ListField {
  const char* key = "";
  i18n::S label = i18n::S::kCommonSettings;
  bool numeric = false;
  int maximum_length = 128;
};

struct ListSpec {
  const char* array_key = "";
  int maximum_items = 16;
  std::vector<ListField> fields;
};

const ListSpec* List(config::WidgetType type);

// 功能：读取字段当前显示值。数字不带多余小数，布尔为 "1"/"0"。
std::string FieldValue(const config::Widget& widget, const Field& field);
// 功能：写入字段并验证上下界；失败不修改 settings_json。
bool SetFieldValue(config::Widget* widget, const Field& field, const std::string& value,
                   std::string* error);

}  // namespace dw::widget
