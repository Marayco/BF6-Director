#include "ui/record_badge.h"

#include <cmath>
#include <string>

#include "core/take.h"

namespace bf6d::ui {

void DrawRecordBadge(const Fonts& fonts, float width, float height, float scale, double seconds) {
  ImFont* font = fonts.title ? fonts.title : fonts.body;
  if (!font || width <= 0 || height <= 0) return;
  const auto px = [scale](float units) { return std::round(units * scale); };
  const std::string clock = TakeClock(seconds);
  const char* rec = "REC";
  ImFont* small = fonts.body ? fonts.body : font;
  const float rec_w = small->CalcTextSizeA(small->FontSize, 10000.0f, 0.0f, rec).x;
  // The clock's width is that of its widest digits, so the badge holds still while it runs.
  std::string widest = clock;
  for (char& c : widest) {
    if (c >= '0' && c <= '9') c = '0';
  }
  const float clock_w = font->CalcTextSizeA(font->FontSize, 10000.0f, 0.0f, widest.c_str()).x;
  const float pad = px(12);
  const float dot = px(6);
  const float h = font->FontSize + px(14);
  const float w = pad + dot * 2 + px(9) + rec_w + px(10) + clock_w + pad;
  const float margin = px(18);
  const ImVec2 min(std::round(width - margin - w), margin);
  const ImVec2 max(min.x + w, min.y + h);

  ImDrawList* list = ImGui::GetForegroundDrawList();
  list->AddRectFilled(ImVec2(min.x + px(1), min.y + px(2)), ImVec2(max.x + px(1), max.y + px(2)), Hex(0x000000, 90),
                      h * 0.5f);
  list->AddRectFilled(min, max, Hex(0x141414, 215), h * 0.5f);
  list->AddRect(min, max, Hex(0xFFFFFF, 26), h * 0.5f, 0, std::fmax(1.0f, px(1)));
  // The dot breathes once a second, never quite out.
  const float phase = static_cast<float>(std::fmod(seconds, 1.0));
  const float glow = 0.55f + 0.45f * std::cos(phase * 6.2831853f);
  const ImVec2 centre(min.x + pad + dot, min.y + h * 0.5f);
  list->AddCircleFilled(centre, dot + px(3), WithAlpha(color::kRecord, static_cast<uint32_t>(60 * glow)), 24);
  list->AddCircleFilled(centre, dot, WithAlpha(color::kRecord, static_cast<uint32_t>(150 + 105 * glow)), 24);
  float x = centre.x + dot + px(9);
  list->AddText(small, small->FontSize, ImVec2(x, std::round(min.y + (h - small->FontSize) * 0.5f)), color::kRecord, rec);
  x += rec_w + px(10);
  list->AddText(font, font->FontSize, ImVec2(x, std::round(min.y + (h - font->FontSize) * 0.5f)), color::kText, clock.c_str());
}

}  // namespace bf6d::ui
