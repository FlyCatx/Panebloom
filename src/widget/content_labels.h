#pragma once
// 本地化初始示例的显示名称，不回写用户数据。用户改名后沿用原文。
#include "content/content_store.h"
#include "i18n/localization.h"

namespace dw::app {
inline std::string DefaultLabel(const std::string& value, i18n::S key) {
  if (value == i18n::Raw(key, i18n::Locale::kZhCN) || value == i18n::Raw(key, i18n::Locale::kEnUS))
    return i18n::T(key);
  return value;
}
inline std::string CategoryLabel(const content::CalendarCategory& category) {
  if (category.source == "local" && category.id == "personal")
    return DefaultLabel(category.name, i18n::S::kWorkspacesPersonal);
  if (category.source == "local" && category.id == "work")
    return DefaultLabel(category.name, i18n::S::kAtlasPanelWork);
  return category.name;
}
inline std::string ListLabel(const content::TaskList& list) {
  if (list.revision <= 2 && list.created_at == list.updated_at)
    return DefaultLabel(list.name, i18n::S::kTodoDefaultList);
  return list.name;
}
}  // namespace dw::app
