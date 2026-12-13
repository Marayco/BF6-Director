#include "ui/ui_parts.h"
#include "core/cast.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "ui/ui_style.h"

namespace bf6d::ui {

std::string Format(const char* format, double value) {
  char text[48];
  std::snprintf(text, sizeof(text), format, value);
  return text;
}

bool InputString(const char* id, std::string* text, ImGuiInputTextFlags flags) {
  char buffer[256];
  strncpy_s(buffer, text->c_str(), _TRUNCATE);
  if (!ImGui::InputText(id, buffer, sizeof(buffer), flags)) return false;
  *text = buffer;
  return true;
}

void PushWellStyle(float pad_x, float height) {
  for (const ImGuiCol slot : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive}) {
    ImGui::PushStyleColor(slot, ImVec4(0, 0, 0, 0));
  }
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(pad_x, std::round((height - ImGui::GetFontSize()) * 0.5f)));
}

void PopWellStyle() {
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(3);
}

void FocusRim(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding) {
  list->AddRect(min, max, WithAlpha(color::Accent(), 170), rounding, 0, Pixel());
}

void Note(ImFont* font, float x, float y, float width, const char* text) {
  Note(font, x, y, width, text, color::kTextFaint);
}

std::vector<std::vector<ImVec2>> ProjectPath(const CameraView& view, float aspect, const Rect& area,
                                             const std::vector<WalkPoint>& path) {
  std::vector<std::vector<ImVec2>> runs;
  for (size_t i = 1; i < path.size(); ++i) {
    float uv[4];
    if (!PictureSegment(view, aspect, path[i - 1].data(), path[i].data(), uv)) continue;
    const ImVec2 a(area.x + area.w * uv[0], area.y + area.h * uv[1]);
    const ImVec2 b(area.x + area.w * uv[2], area.y + area.h * uv[3]);
    if (a.x == b.x && a.y == b.y) continue;
    if (runs.empty() || runs.back().back().x != a.x || runs.back().back().y != a.y) runs.push_back({a});
    runs.back().push_back(b);
  }
  return runs;
}

void GlowPath(ImDrawList* list, const std::vector<std::vector<ImVec2>>& runs, ImU32 line, float width, bool lit, float scale) {
  const auto px = [scale](float units) { return std::round(units * scale); };
  // The glow under it.
  const ImU32 wash = lit ? color::Accent() : IM_COL32(255, 255, 255, 255);
  constexpr float kGlow[][2] = {{24.0f, 9.0f}, {16.0f, 14.0f}, {10.0f, 22.0f}, {6.0f, 32.0f}};
  for (const std::vector<ImVec2>& run : runs) {
    if (run.size() < 2) continue;
    const int n = static_cast<int>(run.size());
    for (const auto& glow : kGlow) {
      const uint32_t alpha = static_cast<uint32_t>(glow[1] * (lit ? 1.0f : 0.6f));
      list->AddPolyline(run.data(), n, WithAlpha(wash, alpha), ImDrawFlags_None, px(glow[0]) + width);
    }
    list->AddPolyline(run.data(), n, IM_COL32(0, 0, 0, 120), ImDrawFlags_None, width + px(2));
    list->AddPolyline(run.data(), n, line, ImDrawFlags_None, width);
  }
}

void FadePathVertices(ImDrawList* list, int first) {
  constexpr float kOpacity = 0.30f;
  for (int i = first; i < list->VtxBuffer.Size; ++i) {
    ImU32& colour = list->VtxBuffer[i].col;
    colour = WithAlpha(colour, static_cast<uint32_t>((colour >> IM_COL32_A_SHIFT) * kOpacity));
  }
}

void Note(ImFont* font, float x, float y, float width, const char* text, ImU32 colour) {
  ImGui::SetCursorScreenPos(ImVec2(x, y));
  ImGui::PushFont(font);
  ImGui::PushStyleColor(ImGuiCol_Text, colour);
  ImGui::PushTextWrapPos(x + width - ImGui::GetWindowPos().x);
  ImGui::TextUnformatted(text);
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

// A key: a small lit diamond with a dark rim, so it reads on any lane.
void KeyDiamond(ImDrawList* list, ImVec2 c, float r, ImU32 fill) {
  // The rim is drawn in device pixels, as the seams are, so it stays crisp at every scale.
  const float rim = Pixel();
  list->AddQuadFilled(ImVec2(c.x, c.y - r - rim), ImVec2(c.x + r + rim, c.y), ImVec2(c.x, c.y + r + rim),
                      ImVec2(c.x - r - rim, c.y), Hex(0x080808));
  list->AddQuadFilled(ImVec2(c.x, c.y - r + rim), ImVec2(c.x + r - rim, c.y), ImVec2(c.x, c.y + r - rim),
                      ImVec2(c.x - r + rim, c.y), fill);
  list->AddTriangleFilled(ImVec2(c.x, c.y - r + rim), ImVec2(c.x + r - rim, c.y), ImVec2(c.x - r + rim, c.y),
                          Hex(0xFFFFFF, 46));
}

}  // namespace bf6d::ui
