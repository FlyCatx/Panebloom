#pragma once

// 功能：内置组件注册表。组件库、尺寸菜单、默认尺寸、分类和迁移都读取同一
// 张表，避免管理界面与序列化各维护一份类型清单。
// 所有权：进程级只读表；不拥有窗口、内容或设备资源。线程：初始化后只读。

#include <string>
#include <vector>

#include "config/config.h"
#include "i18n/localization.h"
#include "layout/grid.h"

namespace dw::widget {

enum class Category {
  kTime,
  kProductivity,
  kSystem,
  kTools,
  kGames,
  kContainers,
  kVisual,
  kLegacy,
};

struct WidgetDefinition {
  config::WidgetType type = config::WidgetType::kText;
  const char* type_name = "text";
  i18n::S name = i18n::S::kTypeText;
  Category category = Category::kLegacy;
  std::vector<layout::Span> spans;
  layout::Span default_span{2, 2};
  // 旧版自由尺寸组件保留读取能力，但新添加时仍走网格。
  bool legacy = false;
};

const std::vector<WidgetDefinition>& All();
const WidgetDefinition* Find(config::WidgetType type);
const WidgetDefinition* FindByName(const std::string& type_name);
bool Preset(config::WidgetType type, const layout::Span& span);
bool Supports(config::WidgetType type, const layout::Span& span);
layout::Span DefaultSpan(config::WidgetType type);
const char* CategoryName(Category category);
i18n::S CategoryLabel(Category category);
std::vector<Category> Categories();
// 功能：注册表与序列化类型名的最终一致性检查；测试使用。
bool ValidateRegistry(std::string* error);

}  // namespace dw::widget
