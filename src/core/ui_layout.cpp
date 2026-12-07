#include "core/ui_layout.h"

#include <algorithm>
#include <cmath>

namespace bf6d {
namespace {

float Clamp(float value, float low, float high) { return std::max(low, std::min(high, value)); }

// The editor is drawn for this window at scale 1.
constexpr float kReferenceWidth = 1920.0f;
constexpr float kReferenceHeight = 1080.0f;
// Scales come in steps, so a window a few pixels larger or smaller does not make the fonts again.
constexpr float kScaleStep = 0.05f;
// At 0.7 the smallest face, the 13-unit caption, is 9 pixels, body text 11 and titles 13. One
// step lower the captions drop to 8 pixels and blur, and the status line and the ruler are
// set in captions.
constexpr float kMinScale = 0.7f;
// The fonts are rasterised at the scale: above this the atlas grows large for little gain.
constexpr float kMaxScale = 2.5f;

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

float AutoScale(float width, float height) {
  // The tighter side decides, so a narrow or a very wide window keeps the 1080p proportions.
  const float fit = std::min(width / kReferenceWidth, height / kReferenceHeight);
  return Clamp(std::round(fit / kScaleStep) * kScaleStep, kMinScale, kMaxScale);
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

  // The top bar is the window's title bar in the game, so it is as thin as the caption Windows
  // 11 gives a window (user, 2026-12-07: at 44 units it was "EXTREMELY thick").
  float top = std::min(px(32), height);
  float status = std::min(px(26), height - top);
  float timeline = panels.timeline ? std::round(Clamp(0.25f * height, px(200), px(300))) : px(40);
  float left = panels.left ? std::round(Clamp(0.15f * width, px(240), px(280))) : 0;
  float right = panels.right ? std::round(Clamp(0.18f * width, px(300), px(360))) : 0;

  // A small window: the panels give way before the picture does.
  const float max_sides = std::floor(width * 0.55f);
  if (left + right > max_sides && left + right > 0) {
    const float ratio = max_sides / (left + right);
    left = std::floor(left * ratio);
    right = std::floor(right * ratio);
  }
  const float max_timeline = std::max(px(40), std::floor((height - top - status) * 0.6f));
  timeline = std::max(0.0f, std::min({timeline, max_timeline, height - top - status}));

  // Cut to the frame's aspect: the monitor, `pad` in from each side, fills the picture's
  // region. The timeline gives or takes the height first; the side panels take the width the
  // picture cannot use when the timeline is at its smallest. A window too tall for its width
  // keeps bars above and below: nothing narrows to make room.
  if (aspect > 0) {
    const float margin = px(pad) * 2;
    const float room = std::max(0.0f, height - top - status);   // shared by the picture and the timeline
    const float across = width - left - right;
    if (panels.timeline && across > margin) {
      const float wanted = std::round((across - margin) / aspect) + margin;
      const float smallest = std::min(px(140), max_timeline);
      timeline = std::min(Clamp(room - wanted, smallest, max_timeline), room);
    }
    const float tall = room - timeline;
    if (tall > margin) {
      const float fit = std::round((tall - margin) * aspect) + margin;
      const float spare = across - fit;
      if (spare > 0 && left > 0 && right > 0) {
        const float half = std::floor(spare / 2);
        left += half;
        right += spare - half;
      } else if (spare > 0 && left > 0) {
        left += spare;
      } else if (spare > 0 && right > 0) {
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
