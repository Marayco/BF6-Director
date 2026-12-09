#include "core/ui_layout.h"

#include <algorithm>
#include <cmath>

namespace bf6d {
namespace {

float Clamp(float value, float low, float high) { return std::max(low, std::min(high, value)); }

// The room's scales come in steps, so a window a few pixels larger or smaller does not make the
// fonts again.
constexpr float kScaleStep = 0.05f;
// The side panels together take at most this share of the width; the picture keeps the rest.
constexpr float kSidesShare = 0.55f;
// The timeline takes at most this share of the height under the top bar.
constexpr float kTimelineShare = 0.6f;

// One device pixel at scale 1, two from 1.5: the width of a seam (ui::Pixel).
float SeamPixel(float scale) { return scale >= 1.5f ? std::round(scale) : 1.0f; }
// How far a panel's edge can be taken hold of beyond its seam (the window's sides have as much,
// DirectorUi::DrawWindowEdges).
float GripPixels(float scale) { return std::max(4.0f, std::round(5.0f * scale)); }

// The monitor in a picture's region: the region less `inset` pixels on each side, cut to
// `aspect` when one is given.
Rect MonitorIn(const Rect& area, float inset, float aspect) {
  const Rect inner = {area.x + inset, area.y + inset, std::max(0.0f, area.w - 2 * inset),
                      std::max(0.0f, area.h - 2 * inset)};
  return aspect > 0 ? FitAspect(inner, aspect) : inner;
}

// Widens the narrowest cells, all to one level, until together they fill `width`; cells wider
// than that level keep their width. With whole cells and a whole width every cell stays whole:
// the pixels the level leaves over go one each to the first cells raised.
void WidenNarrowest(std::vector<float>* cells, float width) {
  std::vector<float>& c = *cells;
  float used = 0;
  for (const float v : c) used += v;
  if (c.empty() || used >= width) return;
  std::vector<float> sorted = c;
  std::sort(sorted.begin(), sorted.end());
  size_t raised = sorted.size();   // the narrowest cells, which go to the level
  float kept = 0;                  // the width of the cells that keep theirs
  float level = width / static_cast<float>(raised);
  while (raised > 1 && level < sorted[raised - 1]) {
    kept += sorted[raised - 1];
    --raised;
    level = (width - kept) / static_cast<float>(raised);
  }
  const float whole = std::floor(level);
  float left_over = width - kept - whole * static_cast<float>(raised);
  for (float& v : c) {
    if (v > level) continue;
    v = whole;
    if (left_over >= 1) {
      v += 1;
      left_over -= 1;
    }
  }
}

}  // namespace

float DpiScale(unsigned dpi) {
  return static_cast<float>(dpi == 0 ? kBaseDpi : dpi) / static_cast<float>(kBaseDpi);
}

float RoomScale(float width, float height) {
  if (!(width > 0) || !(height > 0)) return kMinScale;
  // The tighter side decides. A hair over the step counts as the step, so a window exactly the
  // room's size is not a step smaller for a float's rounding.
  const float fit = std::min(width / kRoomWidth, height / kRoomHeight);
  return Clamp(std::floor(fit / kScaleStep + 1e-3f) * kScaleStep, kMinScale, kMaxScale);
}

Layout ComputeLayout(float width, float height, float scale, const PanelState& panels, float aspect, float pad) {
  Layout out;
  out.scale = scale;
  width = std::floor(std::max(0.0f, width));
  height = std::floor(std::max(0.0f, height));
  if (panels.clean) {
    out.picture = {0, 0, width, height};
    out.monitor = MonitorIn(out.picture, 0, aspect);
    return out;
  }
  const auto px = [scale](float units) { return std::round(units * scale); };
  // A size the person gave, in pixels, held at the panel's least; 0 for none.
  const auto sized = [&](bool shown, float units, float least) {
    return shown && units > 0 ? px(Clamp(units, least, kPanelMost)) : 0.0f;
  };
  const float sized_left = sized(panels.left, panels.sized.left, kOutlinerLeast);
  const float sized_right = sized(panels.right, panels.sized.right, kPropertiesLeast);
  const float sized_timeline = sized(panels.timeline, panels.sized.timeline, kTimelineLeast);

  // The top bar is the window's title bar in the game, so it is as thin as the caption Windows 11
  // gives a window.
  float top = std::min(px(32), height);
  float status = std::min(px(26), height - top);
  float timeline = panels.timeline ? std::round(Clamp(0.25f * height, px(200), px(300))) : px(40);
  float left = panels.left ? std::round(Clamp(0.15f * width, px(240), px(280))) : 0;
  float right = panels.right ? std::round(Clamp(0.18f * width, px(300), px(360))) : 0;
  if (sized_left > 0) left = sized_left;
  if (sized_right > 0) right = sized_right;
  if (sized_timeline > 0) timeline = sized_timeline;

  // A small window: the panels give way before the picture does. The widths the person gave go
  // first, down to their least, so that a side the layout sizes keeps its own.
  const float max_sides = std::floor(width * kSidesShare);
  if (left + right > max_sides && (sized_left > 0 || sized_right > 0)) {
    const float give_left = sized_left > 0 ? std::max(0.0f, left - px(kOutlinerLeast)) : 0.0f;
    const float give_right = sized_right > 0 ? std::max(0.0f, right - px(kPropertiesLeast)) : 0.0f;
    const float can = give_left + give_right;
    if (can > 0) {
      const float taken = std::min(left + right - max_sides, can);
      const float from_left = std::round(taken * give_left / can);
      left -= from_left;
      right -= taken - from_left;
    }
  }
  if (left + right > max_sides && left + right > 0) {
    const float ratio = max_sides / (left + right);
    left = std::floor(left * ratio);
    right = std::floor(right * ratio);
  }
  const float max_timeline = std::max(px(40), std::floor((height - top - status) * kTimelineShare));
  timeline = std::max(0.0f, std::min({timeline, max_timeline, height - top - status}));

  // Cut to the frame's aspect: the monitor, `pad` in from each side, fills the picture's
  // region. The timeline gives or takes the height first; the side panels take the width the
  // picture cannot use when the timeline is at its smallest. A window too tall for its width
  // keeps bars above and below: nothing narrows to make room. Only what the layout sizes gives
  // or takes: a size the person gave stays.
  if (aspect > 0) {
    const float margin = px(pad) * 2;
    const float room = std::max(0.0f, height - top - status);   // shared by the picture and the timeline
    const float across = width - left - right;
    if (panels.timeline && sized_timeline <= 0 && across > margin) {
      const float wanted = std::round((across - margin) / aspect) + margin;
      const float smallest = std::min(px(140), max_timeline);
      timeline = std::min(Clamp(room - wanted, smallest, max_timeline), room);
    }
    const float tall = room - timeline;
    if (tall > margin) {
      const float fit = std::round((tall - margin) * aspect) + margin;
      const float spare = across - fit;
      const bool grow_left = left > 0 && sized_left <= 0;
      const bool grow_right = right > 0 && sized_right <= 0;
      if (spare > 0 && grow_left && grow_right) {
        const float half = std::floor(spare / 2);
        left += half;
        right += spare - half;
      } else if (spare > 0 && grow_left) {
        left += spare;
      } else if (spare > 0 && grow_right) {
        right += spare;
      }
    }
  }

  const float middle = height - top - status - timeline;
  out.top = {0, 0, width, top};
  out.status = {0, height - status, width, status};
  out.timeline = {0, height - status - timeline, width, timeline};
  out.left = {0, top, left, middle};
  out.right = {width - right, top, right, middle};
  out.picture = {left, top, width - left - right, middle};
  out.monitor = MonitorIn(out.picture, px(pad), aspect);
  return out;
}

Rect SplitterBand(const Layout& layout, const PanelState& panels, Splitter which) {
  if (panels.clean) return {};
  const float pixel = SeamPixel(layout.scale);
  const float grip = GripPixels(layout.scale);
  switch (which) {
    case Splitter::Left:
      if (!panels.left || layout.left.w <= 0) return {};
      return {layout.left.right() - pixel, layout.left.y, grip + pixel, layout.left.h};
    case Splitter::Right:
      if (!panels.right || layout.right.w <= 0) return {};
      return {layout.right.x - grip, layout.right.y, grip + pixel, layout.right.h};
    case Splitter::Timeline:
      if (!panels.timeline || layout.timeline.h <= 0) return {};
      return {layout.timeline.x, layout.timeline.y, layout.timeline.w, std::min(grip + pixel, layout.timeline.h)};
    case Splitter::None:
      break;
  }
  return {};
}

float SplitterSize(Splitter which, float edge, const Layout& now, float width, float height) {
  const float scale = now.scale > 0 ? now.scale : 1.0f;
  const auto px = [scale](float units) { return std::round(units * scale); };
  const float sides = std::floor(std::floor(std::max(0.0f, width)) * kSidesShare);
  float wanted = 0;
  float least = 0;
  float most = 0;
  switch (which) {
    case Splitter::Left:
      wanted = edge - now.left.x;
      least = px(kOutlinerLeast);
      most = std::min(px(kPanelMost), sides - now.right.w);
      break;
    case Splitter::Right:
      wanted = now.right.right() - edge;
      least = px(kPropertiesLeast);
      most = std::min(px(kPanelMost), sides - now.left.w);
      break;
    case Splitter::Timeline: {
      wanted = now.timeline.bottom() - edge;
      least = px(kTimelineLeast);
      const float under_top = std::floor(std::max(0.0f, height)) - now.top.h - now.status.h;
      most = std::min(px(kPanelMost), std::max(px(40), std::floor(under_top * kTimelineShare)));
      break;
    }
    case Splitter::None:
      return 0;
  }
  return std::round(Clamp(std::round(wanted), least, most) / scale);
}

TopBarPlaces PlaceTopBar(const TopBarParts& p) {
  TopBarPlaces out;
  const float pills = p.record + p.cine + p.camera + p.gap * 3;
  out.views = p.views_left - p.margin - p.start - pills >= p.search_least;
  const float limit = (out.views ? p.views_left : p.history_left) - p.margin;
  out.search_w = std::max(p.search_least, std::min(p.search_most, std::floor(limit - p.start - pills)));
  const float leftmost = p.start + p.record + p.gap;   // the search field's, with Record before it
  out.search_x = std::round((p.width - out.search_w) * 0.5f);
  if (out.search_x < leftmost) out.search_x = leftmost;
  const float overrun = out.search_x + out.search_w + p.gap + p.cine + p.gap + p.camera - limit;
  if (overrun > 0) out.search_x = std::max(leftmost, out.search_x - overrun);
  return out;
}

Rect FirstPlace(const Layout& layout, float width, float height, float w, float h) {
  w = std::max(0.0f, std::min(w, width));
  h = std::max(0.0f, std::min(h, height));
  const Rect& picture = layout.picture;
  const float top = h <= height - layout.top.bottom() ? layout.top.bottom() : 0.0f;
  const float x = Clamp(std::round(picture.x + (picture.w - w) * 0.5f), 0.0f, width - w);
  const float y = Clamp(std::round(picture.y + (picture.h - h) * 0.5f), top, height - h);
  return {x, y, w, h};
}

float SheetHeight(const std::vector<float>& heights, int columns, float chrome) {
  const size_t count = heights.size();
  const size_t across = static_cast<size_t>(std::max(1, columns));
  const size_t per_column = std::max<size_t>(1, (count + across - 1) / across);
  float tallest = 0;
  for (size_t first = 0; first < count; first += per_column) {
    float column = 0;
    for (size_t g = first; g < std::min(count, first + per_column); ++g) column += heights[g];
    tallest = std::max(tallest, column);
  }
  return chrome + tallest;
}

int SheetColumns(const std::vector<float>& heights, int most, float chrome, float room) {
  if (most <= 1) return 1;
  if (most >= 3 && SheetHeight(heights, 2, chrome) > room) return 3;
  return 2;
}

Rect FitAspect(const Rect& area, float aspect) {
  if (area.w <= 0 || area.h <= 0 || aspect <= 0) return {area.x, area.y, 0, 0};
  float w = area.w;
  float h = std::round(w / aspect);
  if (h > area.h) {
    h = area.h;
    w = std::round(h * aspect);
  }
  return {area.x + std::floor((area.w - w) / 2), area.y + std::floor((area.h - h) / 2), w, h};
}

std::vector<float> TabCells(const float* words, int count, float width, float room_most, float room_least) {
  if (words == nullptr || count <= 0) return {};
  const size_t n = static_cast<size_t>(count);
  const float total = std::max(0.0f, width);
  const float whole = std::floor(total);
  const float most = std::ceil(std::max(0.0f, room_most));
  const float least = std::min(most, std::ceil(std::max(0.0f, room_least)));
  std::vector<float> word(n);
  float sum = 0;
  for (size_t i = 0; i < n; ++i) {
    word[i] = std::ceil(std::max(0.0f, words[i]));
    sum += word[i];
  }
  // The same room either side of every word, as much as fits up to the most.
  const float room = std::min(most, std::floor((whole - sum) / (2.0f * static_cast<float>(n))));
  std::vector<float> cells(n);
  if (room >= least) {
    for (size_t i = 0; i < n; ++i) cells[i] = word[i] + 2 * room;
    WidenNarrowest(&cells, whole);
  } else {
    // Not even the least room fits: every cell shrinks in proportion to what it needs. The
    // edges are rounded rather than the widths, so the cells still fill the strip.
    float need = 0;
    for (size_t i = 0; i < n; ++i) need += word[i] + 2 * least;
    float edge = 0;
    float before = 0;
    for (size_t i = 0; i < n; ++i) {
      before += word[i] + 2 * least;
      const float next = i + 1 == n ? whole : std::round(whole * before / need);
      cells[i] = next - edge;
      edge = next;
    }
  }
  cells.back() += total - whole;
  return cells;
}

float CellsNeed(const float* words, int count, float room) {
  if (words == nullptr || count <= 0) return 0;
  float need = 0;
  for (int i = 0; i < count; ++i) need += std::ceil(std::max(0.0f, words[i]));
  return need + 2.0f * std::ceil(std::max(0.0f, room)) * static_cast<float>(count);
}

}  // namespace bf6d

namespace bf6d {

int NearestChoice(const float* values, int count, float value) {
  if (count <= 0 || !std::isfinite(value)) return -1;
  int nearest = 0;
  for (int i = 1; i < count; ++i) {
    if (std::fabs(values[i] - value) < std::fabs(values[nearest] - value)) nearest = i;
  }
  return nearest;
}

}  // namespace bf6d
