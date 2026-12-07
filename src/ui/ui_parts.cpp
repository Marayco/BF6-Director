#include "ui/ui_parts.h"

#include <cmath>
#include <cstdio>
#include <cstring>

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

}  // namespace bf6d::ui
