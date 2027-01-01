// 卡片只消费 UI 线程发布的行情和瓦片。视觉位置和点击区域共用坐标。
void BuildAtlas(scene::Scene* out, const SceneContext& context, const Frame& f,
                std::vector<widget::HitRegion>* hits) {
  const auto& spec = *context.widget;
  auto& m = atlas::Model();
  const double w = f.width, h = f.height,
               p = std::clamp(std::min(w, h) * .09, 7., 18.);
  auto label = [&](double x, double y, double a, double b, std::string s,
                   double size, scene::Color ink, const char* align = "left",
                   int weight = 600) {
    AddText(out, x, y, a, b, s, size, weight, align, ink, f.family, false);
  };
  if (spec.type == config::WidgetType::kMap) {
    auto v = m.maps[spec.id];
    atlas::LocalizeSample(v.place);
    const scene::Color black{.09f, .1f, .12f, 1}, white{1, 1, 1, .91f},
        red{1, .15f, .1f, 1};
    AddCardHit(hits, 0, 0, w, h, "atlas.open", i18n::T(i18n::S::kTypeMap));
    AddRoundRect(out, 0, 0, w, h, f.radius, {.86f, .91f, .92f, 1});
    bool any = false;
    atlas::Visit(v, w, h, [&](double x, double y, atlas::Image img) {
      if (!img) return;
      any = true;
      scene::Command cmd;
      cmd.op = scene::Op::kImage;
      cmd.image_data = img;
      cmd.x = round(x);
      cmd.y = round(y);
      cmd.width = cmd.height = 256;
      out->commands.push_back(cmd);
    });
    double cx = w / 2, cy = h / 2;
    if (!v.place.name.empty()) {
    AddCircle(out, cx, cy, 3, {0, 0, 0, .24f});
    for (int i = 0; i < 10; i++)
      AddCircle(out, cx, cy - i - 2, i * .5 + .5, red);
    AddCircle(out, cx, cy - 15, 7, red);
    AddCircle(out, cx, cy - 15, 2.8, white);
    }
    bool wide = w > 190, large = h > 205;
    double a = std::min(w - 45., wide ? 181. : 114.), b = wide && large ? 61
                                                          : wide        ? 41
                                                                        : 24;
    double top = wide && !large ? h - b - 10 : 9;
    AddRoundRect(out, 9, top, a, b, 14, white);
    label(16, top, a - 14, 23, v.place.name.empty() ? i18n::T(i18n::S::kTypeMap) : v.place.name, wide ? 15 : 12, black, "center");
    if (wide) {
      if (large) label(18, top + 22, a - 18, 17, v.place.address, 11, black);
      label(16, top + b - 19, a - 12, 17,
            atlas::Number(v.place.lat, 4) + "°, " +
                atlas::Number(v.place.lon, 4) + "°",
            10, black, "center", 400);
    }
    const char* names[] = {"plus", "minus", "home", "mode"};
    const char* marks[] = {"+", "−", "⌖", "▱"};
    double d = std::min(32., (h - 12) / 4);
    for (int i = 0; i < 4; i++) {
      double x = w - d - 6, y = h - 6 - d * (i == 0 ? 2 : i == 1 ? 1 : i + 1);
      AddCircle(out, x + d / 2, y + d / 2, d * .46, white);
      label(x, y, d, d, marks[i], d * .6, black, "center");
      AddCardHit(hits, x, y, d, d, std::string("atlas.") + names[i], marks[i]);
    }
    const char* source[] = {"© OSM", "© CARTO · OSM", "© MeMo · OSM", "© Esri"};
    if (!any)
      label(4, cy + 3, w - 36, 18, i18n::T(i18n::S::kAtlasCardsLoadingMapOffline), 10, black, "center");
    if (wide && !large) {
      AddRoundRect(out, 10, 7, 106, 15, 7, white);
      label(12, 7, 102, 15, (m.amap?i18n::T(i18n::S::kAtlasCardsAmap):source[v.mode]), 9, black, "center");
    } else {
      AddRoundRect(out, 8, h - 20, w - 51, 15, 6, white);
      label(9, h - 20, w - 53, 15,
            std::string((m.amap?i18n::T(i18n::S::kAtlasCardsAmap):source[v.mode])) + "  Z" + std::to_string(v.zoom), 9,
            black, "center");
    }
    return;
  }
  auto ink = PrimaryText(spec, *context.theme),
       dim = MutedText(spec, *context.theme);
  const bool list = spec.alternate_style;
  const int count =
      list ? std::min(int(m.Watch().size()),
                      std::clamp(int((h - 8) / 33), 1, spec.span_rows * 2 - 1))
           : 1;
  if (!count) {
    label(p, 0, w - 2 * p, h, i18n::T(i18n::S::kAtlasCardsAddStock), 13, ink, "center");
    AddCardHit(hits, 0, 0, w, h, "quote:", i18n::T(i18n::S::kTypeStocks));
    return;
  }
  double row = list ? (h - 8) / count : h;
  for (int i = 0; i < count; i++) {
    auto code = list ? m.Watch()[i] : m.Symbol(spec.id);
    const auto& q = m.quotes[code];
    double y = list ? 4 + i * row : p - 3;
    AddCardHit(hits, 0, list ? i * row + 4 : 0, w, row, "quote:" + code, code);
    double diff = q.price - q.base;
    scene::Color trend = diff > 0 ? scene::Color{1, .23f, .2f, 1}
                                  : scene::Color{.17f, .79f, .34f, 1};
    if (!q.price) trend = dim;
    auto price =
        q.price ? atlas::Number(q.price, q.price > 10000 ? 0 : 2) : "—";
    auto change = q.price   ? atlas::Number(diff, 2, true)
                  : q.stale ? i18n::T(i18n::S::kCommonUnavailable)
                            : i18n::T(i18n::S::kAtlasCardsLoading);
    auto rate =
        q.price ? atlas::Number(diff / q.base * 100, 2, true) + "%" : "";
    double inner = w - 2 * p, sz = std::clamp(inner / 10, 10., 15.),
           bh = list ? row / 2 : sz + 2;
    double textw = list && w > 190 ? inner * .46 : inner * .55;
    auto name = code == "^DJI" && w < 200 ? "DOW" : atlas::Name(code);
    label(p, y, 11, bh, diff > 0 ? "▲" : diff < 0 ? "▼" : "·", 10, trend);
    label(p + 11, y, textw - 10, bh, name, sz, ink);
    label(p, y + bh, textw, bh, q.stale ? i18n::T(i18n::S::kAtlasCardsLastQuote) : q.date.empty()?q.name:q.date+"  "+q.name, sz * .82, dim);
    label(p + inner * .52, y, inner * .48, bh, list ? price : change, sz * .94,
          list ? ink : trend, "right");
    label(p + inner * .52, y + bh, inner * .48, bh, list ? change : rate,
          sz * .84, trend, "right");
    if (list && i)
      widget::AddLine(out, p, y, w - p, y, .6, {.6f, .6f, .6f, .4f});
    bool split = w > h * 1.45 && h >= 116 && inner >= 190,
         details = inner > 206 && h > 205;
    double x = p, top = y + 2 * bh + 6, bottom = h - p - std::min(38., h * .25),
           width = inner;
    if (list) {
      if (w < 191) continue;
      x = p + .48 * inner;
      width = .22 * inner;
      top = y + row * .24;
      bottom = y + row * .8;
    } else {
      if (split || details) {
        const char* keys[] = {i18n::T(i18n::S::kAtlasCardsOpen), i18n::T(i18n::S::kAtlasCardsHigh), i18n::T(i18n::S::kAtlasCardsLow),
                              i18n::T(i18n::S::kAtlasCardsVolume), i18n::T(i18n::S::kAtlasCards52WHigh), i18n::T(i18n::S::kAtlasCards52WLow)};
        double vals[] = {q.open,   q.high,     q.low,
                         q.volume, q.yearHigh, q.yearLow};
        double col = inner * .48;
        // 横卡给大号现价独立留行，统计区只使用标题与现价之间的空间。
        double step =
            details
                ? 18.
                : std::min(18., (h - p - std::min(35., h * .21) - top - 3) / 3);
        for (int j = 0; j < (details ? 6 : 3); j++) {
          double l = p + (j / 3) * (inner - col), t = top + j % 3 * step;
          label(l, t, col * .46, step, keys[j], 10, dim);
          label(l + col * .36, t, col * .64, step,
                vals[j] ? atlas::Number(vals[j], j == 3 ? 0 : 2) : "—", 10, dim,
                "right");
        }
        if (details) top += step * 3 + 3;
      }
      double ph = split ? std::min(35., h * .21) : std::min(40., h * .25);
      label(p, details ? top : h - p - ph, split ? inner * .53 : inner, ph,
            price, std::min(ph * .87, inner * (split ? .12 : .22)), ink,
            split || details ? "left" : "right", 500);
      if (details) {
        top += ph + 6;
        bottom = h - p - 12;
      } else if (split) {
        x = w / 2 + 6;
        width = inner * .5 - 6;
        bottom = h - p - 11;
      }
    }
    if (q.prices.size() < 2 || bottom <= top) continue;
    auto [lo, hi] = std::minmax_element(q.prices.begin(), q.prices.end());
    double range = std::max(.001, *hi - *lo);
    auto py = [&](double value) {
      return bottom - (value - *lo) / range * (bottom - top);
    };
    int steps = std::min(int(width), int(q.prices.size() - 1));
    if (!list && (split || details))
      for (int j = 0; j < 3; j++) {
        double xx = x + width * (j * 2 + 1) / 6;
        widget::AddLine(out, xx, top, xx, bottom, .7, {.55f, .55f, .55f, .38f});
        label(xx - 17, bottom, 34, 13,
              q.times[(q.times.size() - 1) * (j * 2 + 1) / 6], 9, dim,
              "center");
      }
    if (q.base >= *lo && q.base <= *hi)
      for (double l = x; l < x + width - 2; l += 4)
        widget::AddLine(out, l, py(q.base), l + 2, py(q.base), .6, trend);
    double last = py(q.prices.front());
    const auto area=out->commands.size();
    scene::Command shade;
    shade.op=scene::Op::kRect;
    shade.x=x; shade.y=top; shade.width=width; shade.height=bottom-top;
    shade.color={trend.r,trend.g,trend.b,.32f};
    shade.chart_points={float(x),float(last)};
    out->commands.push_back(std::move(shade));
    for (int j = 1; j <= steps; j++) {
      double xx = x + width * j / steps,
             yy = py(q.prices[j * (q.prices.size() - 1) / steps]);
      out->commands[area].chart_points.push_back(float(xx));
      out->commands[area].chart_points.push_back(float(yy));
      widget::AddLine(out, xx - width / steps, last, xx, yy, 1.4, trend);
      last = yy;
    }
  }
}
