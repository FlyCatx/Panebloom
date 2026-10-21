#include "support/test_harness.h"

#include <cstddef>

#include "desktop_widget/plugin/widget_plugin.h"
using namespace test;



TEST_CASE(PluginAbiLayoutIsStableOnX64) {
  CHECK_EQ(sizeof(WRect), static_cast<size_t>(16));
  CHECK_EQ(sizeof(WColor), static_cast<size_t>(16));
  CHECK_EQ(sizeof(WTextStyle), static_cast<size_t>(48));
  CHECK_EQ(sizeof(WHostAPI), static_cast<size_t>(88));
  CHECK_EQ(sizeof(WCreateInfo), static_cast<size_t>(40));
  CHECK_EQ(sizeof(WFrame), static_cast<size_t>(32));
  CHECK_EQ(sizeof(WDataValue), static_cast<size_t>(40));
  CHECK_EQ(sizeof(WEvent), static_cast<size_t>(24));
  CHECK_EQ(sizeof(WPluginAPI), static_cast<size_t>(80));
  CHECK_EQ(offsetof(WPluginAPI, plugin_id), static_cast<size_t>(16));
  CHECK_EQ(offsetof(WPluginAPI, create), static_cast<size_t>(24));
  CHECK_EQ(offsetof(WPluginAPI, resize), static_cast<size_t>(48));
  CHECK_EQ(offsetof(WPluginAPI, configure), static_cast<size_t>(72));
  CHECK_EQ(W_OK, 0);
  CHECK_EQ(W_E_ABI, -1);
}

TEST_CASE(PluginEntryNameIsStable) {
  CHECK_EQ(std::string(WIDGET_PLUGIN_ENTRY_NAME), std::string("widget_get_plugin"));
  CHECK_EQ(WIDGET_PLUGIN_ABI_MAJOR, 1u);
}
