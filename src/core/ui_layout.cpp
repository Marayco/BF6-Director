#include "core/ui_layout.h"

#include <algorithm>
#include <cmath>

namespace bf6d {
namespace {

float Clamp(float value, float low, float high) { return std::max(low, std::min(high, value)); }

}  // namespace

float AutoScale(float window_height) {
  const float steps = std::round(window_height / 1080.0f / 0.05f);
  return Clamp(steps * 0.05f, 0.8f, 2.5f);
}

Layout ComputeLayout(float width, float height, float scale, const PanelState& panels) {
  Layout out;
  out.scale = scale;
  width = std::floor(std::max(0.0f, width));
  height = std::floor(std::max(0.0f, height));
  if (panels.clean) {
    out.picture = {0, 0, width, height};
    return out;
  }
  const auto px = [scale](float units) { return std::round(units * scale); };

  float top = std::min(px(44), height);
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

  const float middle = height - top - status - timeline;
  out.top = {0, 0, width, top};
  out.status = {0, height - status, width, status};
  out.timeline = {0, height - status - timeline, width, timeline};
  out.left = {0, top, left, middle};
  out.right = {width - right, top, right, middle};
  out.picture = {left, top, width - left - right, middle};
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

}  // namespace bf6d
