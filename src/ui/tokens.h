#pragma once

#include <algorithm>
#include <filesystem>
#include <string>

#include "ui/types.h"

namespace dw::ui {

// 功能：一组与主题无关的字体参数。字号单位为 DIP。
struct TypeStyle {
  float size = 14.0f;
  int weight = 400;
};

struct Typography {
  std::string cjk_family = "Microsoft YaHei";
  std::string latin_family = "Microsoft YaHei";
  TypeStyle body{13.0f, 400};
  TypeStyle caption{12.0f, 400};
  TypeStyle section{16.0f, 600};
  TypeStyle title{22.0f, 600};
  TypeStyle micro{10.f, 400};
  TypeStyle heading{32.f, 700};

  // 常规界面限定六级。图标和大号数据读数由各自布局控制。
  float Size(float requested) const {
    if (requested<9 || requested>35) return requested;
    if (requested<11) return micro.size;
    if (requested<12.5f) return caption.size;
    if (requested<15) return body.size;
    if (requested<19) return section.size;
    if (requested<27) return title.size;
    return heading.size;
  }
};

// 功能：右键菜单各层的排版、半透明中性底色和前景。尺寸均为 DIP。
struct ContextMenuStyle {
  float radius = 18, row = 30, padding = 8, side = 16, check = 16;
  float separator = 17, hover_inset = 5, min_width = 208;
  std::string family = "Microsoft YaHei UI";
  TypeStyle body{14, 600};
  struct Colors { Color fill, text, hover, divider; };
  Colors dark{{44/255.f,44/255.f,48/255.f,166/255.f}, {1,1,1,1},
              {1,1,1,33/255.f}, {1,1,1,56/255.f}};
  Colors light{{247/255.f,248/255.f,251/255.f,174/255.f}, {32/255.f,33/255.f,37/255.f,1},
               {18/255.f,21/255.f,28/255.f,25/255.f}, {34/255.f,36/255.f,42/255.f,43/255.f}};
  float glass_blur_dip = 5.f;
};

// 功能：各类弹出层共用的边光上限及其向内衰减距离。
struct PopupEdgeStyle {
  float gaussian_blur_dip = 24.f;
  float picker_edge = .14f;
  float highlight = .34155f, side = .29f, glow = .0845f, depth = 5;
};

struct Radii {
  float window = 24.0f;
  float card = 12.0f;
  float control = 8.0f;
  float menu = 10.0f;
};

struct Sizes {
  float titlebar = 44.0f;
  float sidebar = 215.0f;
  float sidebar_compact = 215.0f;
  float control = 32.0f;
  float setting_row_min = 56.0f;
  float traffic_dot = 14.0f;
  float traffic_step = 23.0f;
  float traffic_hit_width = 20.0f;
  float traffic_hit_height = 24.0f;
  float margin = 24.0f;
  float card_padding = 16.0f;
  float gap = 16.0f;
  float radius = 8.0f;
};

// 功能：桌面卡片的留白、文字层级、封面和主要操作尺寸，单位为 DIP。
struct WidgetCardTokens {
  struct Foreground { Color text, secondary, accent; };
  Foreground dark, light;
  float date_size = 72, temperature_size = 43;
  struct Surfaces {
    Color paper{255/255.f, 255/255.f, 255/255.f, 245/255.f};
    Color charcoal{66/255.f, 67/255.f, 67/255.f, 245/255.f};
    Color red{236/255.f, 69/255.f, 69/255.f, 255/255.f};
    Color night{19/255.f, 31/255.f, 66/255.f, 242/255.f};
    Color blue{41/255.f, 124/255.f, 194/255.f, 242/255.f};
    Color sky{98/255.f, 166/255.f, 218/255.f, 242/255.f};
    Color rain{40/255.f, 40/255.f, 51/255.f, 248/255.f};
    Color storm{57/255.f, 57/255.f, 68/255.f, 248/255.f};
    Color orange{1.f, 152/255.f, 45/255.f, 1.f};
    Color sun{254/255.f, 208/255.f, 0, 1};
    Color ice{113/255.f, 218/255.f, 255/255.f, 255/255.f};
    Color mint{129/255.f, 218/255.f, 209/255.f, 255/255.f};
    Color up{250/255.f, 96/255.f, 83/255.f, 255/255.f};
    Color down{90/255.f, 201/255.f, 106/255.f, 255/255.f};
    Color white{255/255.f, 255/255.f, 255/255.f, 255/255.f};
    Color mist{226/255.f, 235/255.f, 247/255.f, 255/255.f};
    Color graph{48/255.f, 48/255.f, 51/255.f, 247/255.f};
    Color ink{18/255.f, 18/255.f, 21/255.f, 255/255.f};
    Color gray{119/255.f, 119/255.f, 125/255.f, 255/255.f};
  } surfaces;
  Typography typography;
  float glass_dark = 0.30f;
  float glass_light = 0.22f;
  float glass_tinted = 0.7f;
  float glass_weather = 0.82f;
  float glass_plain = 0.6f;
  float phase_tint = 0.22f;
  float radius = 26;
  float inset = 16;
  float compact_inset = 6;
  float gap = 6;
  float primary_text = 44;
  float title_text = 16;
  float detail_text = 11;
  float control = 30;
  float cover_radius = 8;
};

struct Palette {
  Color window;
  Color sidebar;
  Color card;
  Color card_hover;
  Color control;
  Color hover;
  Color pressed;
  Color text;
  Color secondary;
  Color disabled;
  Color border;
  Color accent;
  Color focus;
  Color error;
  Color success;
  Color warning;
  Color selected;
  Color divider;
  Color shadow;
  Color white;
};

struct TrafficColors {
  Color close;
  Color minimize;
  Color maximize;
  Color inactive;
};

struct Motion {
  int hover_ms = 100;
  int toggle_ms = 140;
  int reduced_ms = 0;
};

// 玻璃上下高光、内发光、衰减距离、侧边强度。
struct GlassEdgeStyle {
  float rim=.4807f, inner=.182f, width_dip=5.f, side=.36f;
};

// 功能：运行期类型化设计参数。JSON 只在启动时解析一次，绘制代码只读取该结构。
// 所有权：值类型；全局单例由 LoadTokensOnce 管理。
struct Tokens {
  int schema_version = 1;
  float curve_handle = 0.675f;
  float curve_epsilon = 0.000155f;
  float spacing[6] = {4.0f, 8.0f, 12.0f, 16.0f, 24.0f, 32.0f};
  Radii radii;
  ContextMenuStyle context_menu;
  PopupEdgeStyle popup_edge;
  Sizes sizes;
  Typography typography;
  WidgetCardTokens widget_card;
  struct WeatherStyle {
    float city=24, temperature=56, extremes=34, radius=16;
    Color panel{.14f,.16f,.18f,.62f}, accent{.38f,.84f,.90f,1};
  } weather;
  Palette dark;
  Palette light;
  TrafficColors traffic;
  Motion motion;
  GlassEdgeStyle glass_edge;

  // 功能：从 design_tokens.json 读取并校验首版参数。
  // 失败：保留调用前内容，返回 false 并写入可读错误。
  bool LoadFromFile(const std::filesystem::path& path, std::string* error);

  // 功能：编译期默认值，内容与随包 design_tokens.json 的必需字段一致。
  static Tokens Defaults();
};

// 功能：进程内只加载一次 tokens；路径不存在或解析失败时使用 Defaults。
// 线程：首次调用由 std::once_flag 串行化，之后只读。
const Tokens& LoadTokensOnce(const std::filesystem::path& path, std::string* warning);

// 功能：为测试和预览提供不经过单例的解析入口。
bool ParseTokens(const std::string& json, Tokens* tokens, std::string* error);

}  // namespace dw::ui
