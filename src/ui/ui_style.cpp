#include "ui/ui_style.h"

#include <windows.h>

#include <algorithm>
#include <cmath>

#include "core/accent.h"
#include "core/vehicle_kinds.h"
#include "imgui_internal.h"

namespace bf6d::ui {
namespace {

constexpr float kPi = 3.14159265f;

std::string FontPath(const char* file) {
  char windows[MAX_PATH]{};
  const UINT n = GetWindowsDirectoryA(windows, static_cast<UINT>(sizeof(windows)));
  if (n == 0 || n >= sizeof(windows)) return {};
  std::string path = std::string(windows) + "\\Fonts\\" + file;
  return GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES ? std::string() : path;
}

ImVec2 Add(ImVec2 a, ImVec2 b) { return ImVec2(a.x + b.x, a.y + b.y); }

ImU32 g_accent = Hex(kDefaultAccent);

// The stock widgets' colours that follow the accent.
void StyleAccent(ImGuiStyle* style) {
  style->Colors[ImGuiCol_TextSelectedBg] = ImGui::ColorConvertU32ToFloat4(WithAlpha(g_accent, 90));
  style->Colors[ImGuiCol_NavHighlight] = ImGui::ColorConvertU32ToFloat4(g_accent);
}

}  // namespace

ImU32 color::Accent() { return g_accent; }

void SetAccent(uint32_t rgb) {
  g_accent = Hex(rgb & 0xFFFFFFu);
  if (ImGui::GetCurrentContext()) StyleAccent(&ImGui::GetStyle());
}

ImU32 Tape(int index, uint32_t alpha) {
  static const uint32_t tapes[kTapeCount] = {
      0xF2793D,  // orange
      0xEC5C9E,  // pink
      0xA07BF2,  // violet
      0x4C9AF0,  // blue
      0x35C2B7,  // teal
      0x9BCB4B,  // lime
      0xB8B8B8,  // grey: the world
      0xD9B98A,  // sand
  };
  const int i = ((index % kTapeCount) + kTapeCount) % kTapeCount;
  return Hex(tapes[i], alpha);
}

Fonts LoadFonts(ImGuiIO& io, float scale) {
  // Latin, plus the dashes, the ellipsis and the multiplication sign the interface uses.
  static const ImWchar ranges[] = {0x0020, 0x00FF, 0x2013, 0x2014, 0x2026, 0x2026, 0};
  std::string path = FontPath("bahnschrift.ttf");
  if (path.empty()) path = FontPath("segoeui.ttf");

  Fonts fonts;
  const auto load = [&](float size) -> ImFont* {
    ImFontConfig config;
    config.OversampleH = 2;
    config.OversampleV = 2;
    config.PixelSnapH = true;
    const float pixels = std::round(size * scale);
    if (!path.empty()) {
      if (ImFont* font = io.Fonts->AddFontFromFileTTF(path.c_str(), pixels, &config, ranges)) return font;
    }
    config.SizePixels = pixels;
    return io.Fonts->AddFontDefault(&config);
  };
  fonts.body = load(15.0f);
  fonts.caption = load(13.0f);
  fonts.title = load(19.0f);
  fonts.display = load(30.0f);
  io.FontDefault = fonts.body;
  return fonts;
}

void ApplyStyle(float scale) {
  SetPixel(scale);
  ImGuiStyle style;
  style.WindowPadding = ImVec2(0, 0);
  style.WindowBorderSize = 0;
  style.WindowRounding = 0;
  style.ChildBorderSize = 0;
  style.PopupRounding = 8;
  style.FramePadding = ImVec2(8, 5);
  style.FrameRounding = 5;
  style.FrameBorderSize = 0;
  style.ItemSpacing = ImVec2(8, 6);
  style.ItemInnerSpacing = ImVec2(6, 4);
  style.ScrollbarSize = 10;
  style.ScrollbarRounding = 5;
  style.GrabMinSize = 10;
  style.GrabRounding = 3;
  style.DisabledAlpha = 1.0f;   // the editor dims locked controls itself, all of them alike
  style.ScaleAllSizes(scale);
  // ScaleAllSizes leaves border widths alone. The rim of popups and tooltips is a seam like
  // every other, so it is as wide as one.
  style.PopupBorderSize = Pixel();

  ImVec4* c = style.Colors;
  const auto v = [](ImU32 colour) { return ImGui::ColorConvertU32ToFloat4(colour); };
  c[ImGuiCol_Text] = v(color::kText);
  c[ImGuiCol_TextDisabled] = v(color::kTextFaint);
  c[ImGuiCol_WindowBg] = v(color::kPanel);
  c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_PopupBg] = v(Hex(0x2B2B2B));
  c[ImGuiCol_Border] = v(color::kSeam);
  c[ImGuiCol_FrameBg] = v(color::kInset);
  c[ImGuiCol_FrameBgHovered] = v(color::kInsetHover);
  c[ImGuiCol_FrameBgActive] = v(color::kInsetHover);
  c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_ScrollbarGrab] = v(color::kLine);
  c[ImGuiCol_ScrollbarGrabHovered] = v(color::kLineStrong);
  c[ImGuiCol_ScrollbarGrabActive] = v(color::kTextFaint);
  c[ImGuiCol_Header] = v(color::kLine);
  c[ImGuiCol_HeaderHovered] = v(color::kLine);
  c[ImGuiCol_HeaderActive] = v(color::kLineStrong);
  c[ImGuiCol_Separator] = v(color::kLine);
  StyleAccent(&style);
  ImGui::GetStyle() = style;
}

// --- depth -----------------------------------------------------------------------------------

namespace {
float g_pixel = 1.0f;
float g_scale = 1.0f;

ImU32 Channels(ImU32 colour, float r, float g, float b) {
  const auto pack = [](float value) { return static_cast<ImU32>(std::max(0.0f, std::min(255.0f, std::round(value)))); };
  return IM_COL32(pack(r), pack(g), pack(b), (colour >> IM_COL32_A_SHIFT) & 255);
}
float Red(ImU32 c) { return static_cast<float>((c >> IM_COL32_R_SHIFT) & 255); }
float Green(ImU32 c) { return static_cast<float>((c >> IM_COL32_G_SHIFT) & 255); }
float Blue(ImU32 c) { return static_cast<float>((c >> IM_COL32_B_SHIFT) & 255); }
}  // namespace

void SetPixel(float scale) {
  g_scale = scale;
  g_pixel = scale >= 1.5f ? std::round(scale) : 1.0f;
}

float Pixel() { return g_pixel; }

ImU32 Shade(ImU32 colour, float factor) {
  return Channels(colour, Red(colour) * factor, Green(colour) * factor, Blue(colour) * factor);
}

ImU32 Blend(ImU32 a, ImU32 b, float t) {
  return Channels(a, Red(a) + (Red(b) - Red(a)) * t, Green(a) + (Green(b) - Green(a)) * t,
                  Blue(a) + (Blue(b) - Blue(a)) * t);
}

void HLine(ImDrawList* list, float x0, float x1, float y, ImU32 colour) {
  list->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + g_pixel), colour);
}

void VLine(ImDrawList* list, float x, float y0, float y1, ImU32 colour) {
  list->AddRectFilled(ImVec2(x, y0), ImVec2(x + g_pixel, y1), colour);
}

void EtchH(ImDrawList* list, float x0, float x1, float y) {
  HLine(list, x0, x1, y, IM_COL32(0, 0, 0, 150));
  HLine(list, x0, x1, y + g_pixel, IM_COL32(255, 255, 255, 14));
}

void EtchV(ImDrawList* list, float x, float y0, float y1) {
  VLine(list, x, y0, y1, IM_COL32(0, 0, 0, 150));
  VLine(list, x + g_pixel, y0, y1, IM_COL32(255, 255, 255, 14));
}

void FillV(ImDrawList* list, ImVec2 min, ImVec2 max, ImU32 top, ImU32 bottom, float rounding, ImDrawFlags flags) {
  if (max.x <= min.x || max.y <= min.y) return;
  const int first = list->VtxBuffer.Size;
  list->AddRectFilled(min, max, top, rounding, flags);
  if (top != bottom) {
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, first, list->VtxBuffer.Size, min, ImVec2(min.x, max.y), top, bottom);
  }
}

void Raised(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, ImU32 top, ImU32 bottom, ImDrawFlags flags) {
  list->AddRectFilled(min, max, color::kSeam, rounding, flags);
  const ImVec2 a(min.x + g_pixel, min.y + g_pixel);
  const ImVec2 b(max.x - g_pixel, max.y - g_pixel);
  if (b.x <= a.x || b.y <= a.y) return;
  const float inner = std::max(0.0f, rounding - g_pixel);
  FillV(list, a, b, top, bottom, inner, flags);
  // Light along the top edge, dying away down the sides.
  const int first = list->VtxBuffer.Size;
  list->AddRect(a, b, top, inner, flags, g_pixel);
  ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, first, list->VtxBuffer.Size, a, ImVec2(a.x, b.y),
                                                Blend(top, IM_COL32_WHITE, 0.17f), bottom);
}

void Recessed(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, ImU32 fill, ImDrawFlags flags) {
  // Light on the lip under the recess, then the seam, then the floor.
  list->AddRectFilled(ImVec2(min.x, min.y + g_pixel), ImVec2(max.x, max.y + g_pixel), IM_COL32(255, 255, 255, 15), rounding, flags);
  list->AddRectFilled(min, max, color::kSeam, rounding, flags);
  const ImVec2 a(min.x + g_pixel, min.y + g_pixel);
  const ImVec2 b(max.x - g_pixel, max.y - g_pixel);
  if (b.x <= a.x || b.y <= a.y) return;
  const float inner = std::max(0.0f, rounding - g_pixel);
  list->AddRectFilled(a, b, fill, inner, flags);
  // The rim above shades the top of the floor.
  const float band = std::min((b.y - a.y) * 0.5f, std::max(inner + 1.0f, std::round(5.0f * g_scale)));
  if (band >= inner + 1.0f) {
    const ImDrawFlags all = (flags & ImDrawFlags_RoundCornersMask_) == 0 ? ImDrawFlags_RoundCornersAll : flags;
    ImDrawFlags top = all & ImDrawFlags_RoundCornersTop;
    if (top == 0) top = ImDrawFlags_RoundCornersNone;
    FillV(list, a, ImVec2(b.x, a.y + band), Shade(fill, 0.42f), fill, inner, top);
  }
}

void Swatch(ImDrawList* list, ImVec2 centre, float half, uint32_t rgb, ImVec2* min_out, ImVec2* max_out) {
  const ImVec2 min(std::round(centre.x - half), std::round(centre.y - half));
  const ImVec2 max(min.x + half * 2, min.y + half * 2);
  const float rounding = std::round(half * 0.5f);   // the same shape at every size
  // A seam around it, and the colour lit a little toward its top, as a raised surface is.
  list->AddRectFilled(ImVec2(min.x - g_pixel, min.y - g_pixel), ImVec2(max.x + g_pixel, max.y + g_pixel), color::kSeam,
                      rounding + g_pixel);
  FillV(list, min, max, Blend(Hex(rgb), IM_COL32_WHITE, 0.14f), Shade(Hex(rgb), 0.9f), rounding);
  if (min_out) *min_out = min;
  if (max_out) *max_out = max;
}

void ButtonFace(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, Face face, ImDrawFlags flags) {
  switch (face) {
    case Face::Rest:
      Raised(list, min, max, rounding, Hex(0x434343), Hex(0x323232), flags);
      break;
    case Face::Hover:
      Raised(list, min, max, rounding, Hex(0x505050), Hex(0x3C3C3C), flags);
      break;
    case Face::On:
      Raised(list, min, max, rounding, Hex(0x666666), Hex(0x4E4E4E), flags);
      break;
    case Face::Held: {
      // Pushed in: darker, shaded from above, no light on the edge.
      list->AddRectFilled(min, max, color::kSeam, rounding, flags);
      FillV(list, ImVec2(min.x + g_pixel, min.y + g_pixel), ImVec2(max.x - g_pixel, max.y - g_pixel), Hex(0x222222),
            Hex(0x2D2D2D), std::max(0.0f, rounding - g_pixel), flags);
      break;
    }
  }
}

void ButtonFaceLit(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, float lit, ImDrawFlags flags) {
  const float t = std::max(0.0f, std::min(1.0f, lit));
  Raised(list, min, max, rounding, Blend(Hex(0x434343), Hex(0x505050), t), Blend(Hex(0x323232), Hex(0x3C3C3C), t), flags);
}

void SoftShadow(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, float size, uint32_t alpha) {
  const int layers = std::max(3, std::min(12, static_cast<int>(size / g_pixel / 1.5f)));
  const float drop = size * 0.3f;
  const ImU32 colour = IM_COL32(0, 0, 0, std::max(1u, alpha / static_cast<uint32_t>(layers)));
  for (int i = 1; i <= layers; ++i) {
    const float grow = size * static_cast<float>(i) / static_cast<float>(layers);
    list->AddRectFilled(ImVec2(min.x - grow, min.y - grow + drop), ImVec2(max.x + grow, max.y + grow + drop), colour,
                        rounding + grow);
  }
}

void SoftShadowOutside(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, float size, uint32_t alpha) {
  // The surface hides all of the shadow under it but the slivers its rounded corners leave,
  // which reach rounding * (1 - 1 / sqrt(2)) in along the diagonal. A hole that far in from
  // each side, in whole pixels, is never seen, so the shadow is drawn only in the four bands
  // around it, each clipped to its band: outside the hole it is the same shadow, layer for
  // layer, and the layers no longer fill the inside of the surface over and over.
  const float corner = std::ceil(std::max(0.0f, rounding) * 0.2929f);
  const ImVec2 hole_min(std::ceil(min.x + corner), std::ceil(min.y + corner));
  const ImVec2 hole_max(std::floor(max.x - corner), std::floor(max.y - corner));
  if (hole_max.x <= hole_min.x || hole_max.y <= hole_min.y) {
    SoftShadow(list, min, max, rounding, size, alpha);
    return;
  }
  // Past the reach of the largest layer, its drop and its smoothed edge.
  const float drop = size * 0.3f;
  const ImVec2 outer_min(std::floor(min.x - size - 2.0f), std::floor(min.y - size + drop - 2.0f));
  const ImVec2 outer_max(std::ceil(max.x + size + 2.0f), std::ceil(max.y + size + drop + 2.0f));
  const ImVec2 bands[4][2] = {
      {outer_min, ImVec2(outer_max.x, hole_min.y)},                       // above
      {ImVec2(outer_min.x, hole_max.y), outer_max},                       // below
      {ImVec2(outer_min.x, hole_min.y), ImVec2(hole_min.x, hole_max.y)},  // left
      {ImVec2(hole_max.x, hole_min.y), ImVec2(outer_max.x, hole_max.y)},  // right
  };
  for (const auto& band : bands) {
    if (band[1].x <= band[0].x || band[1].y <= band[0].y) continue;
    list->PushClipRect(band[0], band[1], true);
    SoftShadow(list, min, max, rounding, size, alpha);
    list->PopClipRect();
  }
}

void Glow(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, float size, ImU32 colour, uint32_t alpha) {
  const int layers = std::max(3, std::min(10, static_cast<int>(size / g_pixel / 1.5f)));
  const ImU32 layer = WithAlpha(colour, std::max(1u, alpha / static_cast<uint32_t>(layers)));
  for (int i = 1; i <= layers; ++i) {
    const float grow = size * static_cast<float>(i) / static_cast<float>(layers);
    list->AddRectFilled(ImVec2(min.x - grow, min.y - grow), ImVec2(max.x + grow, max.y + grow), layer, rounding + grow);
  }
}

void EdgeShadow(ImDrawList* list, ImVec2 min, ImVec2 max, Side side, uint32_t alpha) {
  if (max.x <= min.x || max.y <= min.y) return;
  // Two ramps, one half the reach of the other, so the shadow is densest right at the edge.
  for (int pass = 0; pass < 2; ++pass) {
    const ImU32 dark = IM_COL32(0, 0, 0, pass == 0 ? alpha * 55 / 100 : alpha * 45 / 100);
    const ImU32 clear = IM_COL32(0, 0, 0, 0);
    ImVec2 a = min;
    ImVec2 b = max;
    const float cut = pass == 0 ? 1.0f : 0.45f;
    switch (side) {
      case Side::Top:
        b.y = min.y + (max.y - min.y) * cut;
        list->AddRectFilledMultiColor(a, b, dark, dark, clear, clear);
        break;
      case Side::Bottom:
        a.y = max.y - (max.y - min.y) * cut;
        list->AddRectFilledMultiColor(a, b, clear, clear, dark, dark);
        break;
      case Side::Left:
        b.x = min.x + (max.x - min.x) * cut;
        list->AddRectFilledMultiColor(a, b, dark, clear, clear, dark);
        break;
      case Side::Right:
        a.x = max.x - (max.x - min.x) * cut;
        list->AddRectFilledMultiColor(a, b, clear, dark, dark, clear);
        break;
    }
  }
}

void Glass(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, uint32_t alpha) {
  SoftShadow(list, min, max, rounding, std::round(4.0f * g_scale), 90);
  list->AddRectFilled(min, max, IM_COL32(10, 10, 10, alpha), rounding);
  list->AddRect(min, max, IM_COL32(255, 255, 255, 26), rounding, 0, g_pixel);
}

void Fade(ImDrawList* list, int first, float alpha) {
  if (alpha >= 1.0f) return;
  for (int i = first; i < list->VtxBuffer.Size; ++i) {
    ImU32& colour = list->VtxBuffer[i].col;
    const ImU32 a = static_cast<ImU32>(static_cast<float>((colour >> IM_COL32_A_SHIFT) & 255) * std::max(0.0f, alpha));
    colour = (colour & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
  }
}

void Shift(ImDrawList* list, int first, ImVec2 by) {
  if (by.x == 0 && by.y == 0) return;
  for (int i = first; i < list->VtxBuffer.Size; ++i) {
    list->VtxBuffer[i].pos.x += by.x;
    list->VtxBuffer[i].pos.y += by.y;
  }
}

float TextWidth(ImFont* font, const std::string& text) {
  return font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, text.c_str(), text.c_str() + text.size()).x;
}

void DrawTextFit(ImDrawList* list, ImFont* font, ImVec2 pos, float max_width, ImU32 colour,
                 const std::string& text) {
  if (max_width <= 0 || text.empty()) return;
  static const char ellipsis[] = "\xE2\x80\xA6";
  const float room = max_width - TextWidth(font, ellipsis);
  // One pass over the characters, adding up their advances as Dear ImGui measures a line
  // (ImFont::CalcTextSizeA): the width of the text, and where it must end to leave room for the
  // ellipsis. The end only ever falls between whole UTF-8 sequences.
  const char* const begin = text.c_str();
  const char* const end = begin + text.size();
  const char* keep = begin;   // the text before it fits with the ellipsis after it
  bool past = false;          // the text has gone past that room: `keep` stays
  float widest = 0;
  float line = 0;
  for (const char* at = begin; at < end;) {
    unsigned int c = static_cast<unsigned char>(*at);
    if (c < 0x80) {
      at += 1;
    } else {
      at += ImTextCharFromUtf8(&c, at, end);
      if (c == 0) break;
    }
    if (c == '\n') {
      widest = std::max(widest, line);
      line = 0;
    } else if (c != '\r') {
      line += static_cast<int>(c) < font->IndexAdvanceX.Size ? font->IndexAdvanceX.Data[c] : font->FallbackAdvanceX;
    }
    if (line > room) past = true;
    if (!past) keep = at;
  }
  widest = std::max(widest, line);
  if (widest <= max_width) {
    list->AddText(font, font->FontSize, pos, colour, begin, end);
    return;
  }
  while (keep > begin && keep[-1] == ' ') --keep;
  const std::string cut = std::string(begin, keep) + ellipsis;
  list->AddText(font, font->FontSize, pos, colour, cut.c_str(), cut.c_str() + cut.size());
}

// --- icons ---------------------------------------------------------------------------------
// Drawn as vectors on a 16-unit grid, so they stay sharp at every scale and need no atlas.

Icon VehicleIcon(const std::string& kit) {
  VehicleKind kind;
  if (!ParseVehicleKind(kit, &kind)) return Icon::Vehicle;
  switch (kind.group) {
    case VehicleGroup::Tanks: return Icon::Tank;
    case VehicleGroup::Helicopters: return Icon::Helicopter;
    case VehicleGroup::Jets: return Icon::Jet;
    case VehicleGroup::Cars: return Icon::Car;
    case VehicleGroup::Guns: return Icon::Stationary;
    case VehicleGroup::Other:
      if (kind.model == "Drone") return Icon::Drone;
      return kind.model == "RHIB" ? Icon::Boat : Icon::Vehicle;
  }
  return Icon::Vehicle;
}

void DrawIcon(ImDrawList* list, Icon icon, ImVec2 center, float size, ImU32 colour) {
  const float u = size / 16.0f;
  const float stroke = std::max(1.0f, std::round(u * 1.5f));
  const auto p = [&](float x, float y) { return ImVec2(center.x + (x - 8.0f) * u, center.y + (y - 8.0f) * u); };
  switch (icon) {
    case Icon::Play:
      list->AddTriangleFilled(p(4.5f, 3), p(4.5f, 13), p(13, 8), colour);
      break;
    case Icon::Pause:
      list->AddRectFilled(p(4, 3), p(7, 13), colour, u);
      list->AddRectFilled(p(9, 3), p(12, 13), colour, u);
      break;
    case Icon::Stop:
      list->AddRectFilled(p(4, 4), p(12, 12), colour, u * 1.5f);
      break;
    case Icon::StepBack:
      list->AddTriangleFilled(p(11.5f, 3.5f), p(11.5f, 12.5f), p(5, 8), colour);
      list->AddRectFilled(p(3, 3.5f), p(4.6f, 12.5f), colour);
      break;
    case Icon::StepForward:
      list->AddTriangleFilled(p(4.5f, 3.5f), p(4.5f, 12.5f), p(11, 8), colour);
      list->AddRectFilled(p(11.4f, 3.5f), p(13, 12.5f), colour);
      break;
    case Icon::ToStart:
      list->AddRectFilled(p(2.5f, 3.5f), p(4.1f, 12.5f), colour);
      list->AddTriangleFilled(p(9, 3.5f), p(9, 12.5f), p(4.4f, 8), colour);
      list->AddTriangleFilled(p(13.6f, 3.5f), p(13.6f, 12.5f), p(9, 8), colour);
      break;
    case Icon::ToEnd:
      list->AddTriangleFilled(p(2.4f, 3.5f), p(2.4f, 12.5f), p(7, 8), colour);
      list->AddTriangleFilled(p(7, 3.5f), p(7, 12.5f), p(11.6f, 8), colour);
      list->AddRectFilled(p(11.9f, 3.5f), p(13.5f, 12.5f), colour);
      break;
    case Icon::Record:
      list->AddCircleFilled(p(8, 8), 4.6f * u, colour, 24);
      break;
    case Icon::Key:
      list->AddQuadFilled(p(8, 2.5f), p(13.5f, 8), p(8, 13.5f), p(2.5f, 8), colour);
      break;
    case Icon::Plus:
      list->AddLine(p(8, 3.5f), p(8, 12.5f), colour, stroke);
      list->AddLine(p(3.5f, 8), p(12.5f, 8), colour, stroke);
      break;
    case Icon::Close:
      list->AddLine(p(4, 4), p(12, 12), colour, stroke);
      list->AddLine(p(12, 4), p(4, 12), colour, stroke);
      break;
    case Icon::Minimise:
      // A bar as wide as the close cross, on the middle line: the window goes down to a strip.
      list->AddLine(p(4, 8.5f), p(12, 8.5f), colour, stroke);
      break;
    case Icon::Search:
      list->AddCircle(p(7, 7), 4.0f * u, colour, 24, stroke);
      list->AddLine(p(10, 10), p(13.5f, 13.5f), colour, stroke);
      break;
    case Icon::Undo:
    case Icon::Redo: {
      // Two thirds of a circle, open at the bottom, with an arrow head where it starts:
      // on the left and turning back for undo, mirrored for redo.
      const float mirror = icon == Icon::Undo ? 1.0f : -1.0f;
      const ImVec2 c = p(8, 8.4f);
      const float r = 4.6f * u;
      list->PathClear();
      for (int i = 0; i <= 18; ++i) {
        const float a = -kPi + (kPi * 1.35f) * (static_cast<float>(i) / 18.0f);
        list->PathLineTo(ImVec2(c.x + mirror * std::cos(a) * r, c.y + std::sin(a) * r));
      }
      list->PathStroke(colour, 0, stroke);
      const ImVec2 tip = ImVec2(c.x - mirror * r, c.y + 2.6f * u);
      list->AddTriangleFilled(ImVec2(tip.x - 2.9f * u, tip.y - 3.0f * u), ImVec2(tip.x + 2.9f * u, tip.y - 3.0f * u),
                              tip, colour);
      break;
    }
    case Icon::Eye:
    case Icon::EyeOff: {
      list->PathClear();
      for (int i = 0; i <= 12; ++i) {
        const float t = static_cast<float>(i) / 12.0f;
        list->PathLineTo(p(2 + 12 * t, 8 - 4.2f * std::sin(t * kPi)));
      }
      for (int i = 0; i <= 12; ++i) {
        const float t = static_cast<float>(i) / 12.0f;
        list->PathLineTo(p(14 - 12 * t, 8 + 4.2f * std::sin(t * kPi)));
      }
      list->PathStroke(colour, ImDrawFlags_Closed, stroke);
      list->AddCircleFilled(p(8, 8), 1.9f * u, colour, 16);
      if (icon == Icon::EyeOff) list->AddLine(p(3, 13), p(13, 3), colour, stroke);
      break;
    }
    case Icon::Lock:
    case Icon::Unlock: {
      list->AddRectFilled(p(4, 7.5f), p(12, 13.5f), colour, u * 1.2f);
      list->PathClear();
      const float open = icon == Icon::Unlock ? -3.0f : 0.0f;
      list->PathLineTo(p(5.6f + open, 7.5f));
      list->PathLineTo(p(5.6f + open, 5.4f));
      list->PathArcTo(p(8 + open, 5.4f), 2.4f * u, kPi, kPi * 2.0f, 10);
      list->PathLineTo(p(10.4f + open, 7.5f));
      list->PathStroke(colour, 0, stroke);
      break;
    }
    case Icon::PanelLeft:
    case Icon::PanelRight:
    case Icon::PanelBottom:
    case Icon::PanelNone: {
      // A thin frame, so the filled side is what the eye reads. Its corners sit on whole pixels:
      // at the top bar's small sizes (12 px at 0.85) a frame between pixels reads as a soft ring.
      const auto snap = [&](float x, float y) {
        const ImVec2 v = p(x, y);
        return ImVec2(std::round(v.x), std::round(v.y));
      };
      list->AddRect(snap(2.5f, 3.5f), snap(13.5f, 12.5f), colour, u * 1.5f, 0, std::max(1.0f, std::round(u)));
      if (icon == Icon::PanelLeft) list->AddRectFilled(snap(2.5f, 3.5f), snap(7.5f, 12.5f), colour, u);
      if (icon == Icon::PanelRight) list->AddRectFilled(snap(8.5f, 3.5f), snap(13.5f, 12.5f), colour, u);
      if (icon == Icon::PanelBottom) list->AddRectFilled(snap(2.5f, 8.5f), snap(13.5f, 12.5f), colour, u);
      break;
    }
    case Icon::Expand: {
      const float corners[4][2] = {{3, 3}, {13, 3}, {13, 13}, {3, 13}};
      for (const auto& corner : corners) {
        const float dx = corner[0] < 8 ? 3.5f : -3.5f;
        const float dy = corner[1] < 8 ? 3.5f : -3.5f;
        list->AddLine(p(corner[0], corner[1]), p(corner[0] + dx, corner[1]), colour, stroke);
        list->AddLine(p(corner[0], corner[1]), p(corner[0], corner[1] + dy), colour, stroke);
      }
      break;
    }
    case Icon::Actor:
      list->AddCircleFilled(p(8, 4.8f), 2.6f * u, colour, 16);
      list->PathClear();
      list->PathLineTo(p(3, 13.5f));
      list->PathLineTo(p(3.6f, 10.2f));
      list->PathLineTo(p(6, 8.6f));
      list->PathLineTo(p(10, 8.6f));
      list->PathLineTo(p(12.4f, 10.2f));
      list->PathLineTo(p(13, 13.5f));
      list->PathFillConvex(colour);
      break;
    case Icon::Vehicle:
      list->AddCircle(p(8, 8), 5.5f * u, colour, 16, stroke);
      list->AddCircleFilled(p(8, 8), 1.6f * u, colour, 8);
      break;
    case Icon::Tank:
      list->AddRectFilled(p(2, 7.5f), p(14, 10), colour, u);
      list->AddRectFilled(p(4, 4), p(10, 8), colour, u * 1.5f);
      list->AddLine(p(9, 5.5f), p(15, 5.5f), colour, stroke);
      list->AddRect(p(2.5f, 10), p(13.5f, 13), colour, 1.5f * u, 0, u * 1.4f);
      break;
    case Icon::Jet:
      list->AddTriangleFilled(p(8, 0.5f), p(9.6f, 7), p(6.4f, 7), colour);
      list->AddRectFilled(p(6.5f, 6), p(9.5f, 13), colour);
      list->AddTriangleFilled(p(8, 4), p(15, 10), p(1, 10), colour);
      list->AddTriangleFilled(p(8, 10), p(12, 14.5f), p(4, 14.5f), colour);
      break;
    case Icon::Car:
      list->AddQuad(p(3, 8), p(5, 4), p(10, 4), p(13, 8), colour, 1.5f * u);
      list->AddRectFilled(p(1, 7.5f), p(15, 11.5f), colour, 1.5f * u);
      for (float x : {4.0f, 12.0f}) list->AddCircleFilled(p(x, 11.5f), 1.7f * u, colour, 10);
      break;
    case Icon::Boat:
      list->AddQuadFilled(p(1, 8), p(15, 7), p(12, 12), p(4, 12), colour);
      list->AddRectFilled(p(5, 4), p(10, 8), colour, u);
      list->AddLine(p(2, 14), p(14, 14), colour, u);
      break;
    case Icon::Drone:
      list->AddLine(p(4, 4), p(12, 12), colour, stroke);
      list->AddLine(p(4, 12), p(12, 4), colour, stroke);
      for (float x : {3.5f, 12.5f}) {
        for (float y : {3.5f, 12.5f}) list->AddCircle(p(x, y), 2.0f * u, colour, 12, u * 1.4f);
      }
      break;
    case Icon::Stationary:
      list->AddRectFilled(p(2, 4), p(9, 8), colour, u);
      list->AddLine(p(8, 5.5f), p(15, 5.5f), colour, stroke);
      list->AddLine(p(7, 7), p(3, 13), colour, stroke);
      list->AddLine(p(7, 7), p(11, 13), colour, stroke);
      break;
    case Icon::Helicopter:
      // A helicopter in profile: rotor, cabin, tail boom, skid.
      list->AddLine(p(2, 3.6f), p(13, 3.6f), colour, stroke);
      list->AddLine(p(7.5f, 3.6f), p(7.5f, 5.6f), colour, stroke);
      list->AddRectFilled(p(4, 5.6f), p(10.5f, 10.4f), colour, u * 2.2f);
      list->AddTriangleFilled(p(10, 6.6f), p(14.5f, 7.6f), p(10, 9.2f), colour);
      list->AddLine(p(14.3f, 5.6f), p(14.3f, 8.6f), colour, stroke);
      list->AddLine(p(3.4f, 12.6f), p(11.4f, 12.6f), colour, stroke);
      list->AddLine(p(5.6f, 10.4f), p(5.6f, 12.6f), colour, stroke);
      list->AddLine(p(9, 10.4f), p(9, 12.6f), colour, stroke);
      break;
    case Icon::Camera:
      list->AddRectFilled(p(2, 5), p(10.5f, 12), colour, u * 1.4f);
      list->AddTriangleFilled(p(10.5f, 8.5f), p(14.2f, 5.6f), p(14.2f, 11.4f), colour);
      list->AddRectFilled(p(3.4f, 3), p(7, 5.4f), colour, u);
      break;
    case Icon::World: {
      list->AddCircleFilled(p(8, 8), 2.8f * u, colour, 20);
      for (int i = 0; i < 8; ++i) {
        const float a = static_cast<float>(i) * kPi / 4.0f;
        list->AddLine(Add(p(8, 8), ImVec2(std::cos(a) * 4.4f * u, std::sin(a) * 4.4f * u)),
                      Add(p(8, 8), ImVec2(std::cos(a) * 6.4f * u, std::sin(a) * 6.4f * u)), colour, stroke);
      }
      break;
    }
    case Icon::Star:
    case Icon::StarOutline: {
      // Five points round the middle, a little low so it sits on the line as a letter does.
      ImVec2 points[10];
      for (int i = 0; i < 10; ++i) {
        const float angle = -1.5707963f + static_cast<float>(i) * 0.6283185f;
        const float r = (i % 2 == 0 ? 6.2f : 2.6f) * u;
        points[i] = ImVec2(center.x + std::cos(angle) * r, center.y + 0.6f * u + std::sin(angle) * r);
      }
      if (icon == Icon::Star) {
        // Filled as a fan from the middle: the outline is not convex.
        for (int i = 0; i < 10; ++i) {
          list->AddTriangleFilled(ImVec2(center.x, center.y + 0.6f * u), points[i], points[(i + 1) % 10], colour);
        }
      } else {
        list->AddPolyline(points, 10, colour, ImDrawFlags_Closed, std::max(1.0f, stroke * 0.8f));
      }
      break;
    }
    case Icon::Light:
      // A bulb: the glass, its neck and the cap under it.
      list->AddCircleFilled(p(8, 6.4f), 4.3f * u, colour, 20);
      list->AddQuadFilled(p(5.6f, 9.2f), p(10.4f, 9.2f), p(9.6f, 11.4f), p(6.4f, 11.4f), colour);
      list->AddRectFilled(p(6.3f, 12.1f), p(9.7f, 13.9f), colour, u * 0.6f);
      break;
    case Icon::Shot:
      // A clapper: board and angled sticks.
      list->AddRectFilled(p(2.5f, 6.8f), p(13.5f, 13), colour, u * 1.2f);
      list->AddQuadFilled(p(2.5f, 5.8f), p(3.3f, 3.2f), p(13.6f, 2.4f), p(13.4f, 4.6f), colour);
      break;
    case Icon::Look:
      // The contrast disc: a ring with one half filled.
      list->AddCircle(p(8, 8), 5.6f * u, colour, 24, stroke);
      list->PathClear();
      list->PathArcTo(p(8, 8), 5.6f * u, -kPi * 0.5f, kPi * 0.5f, 14);
      list->PathFillConvex(colour);
      break;
    case Icon::Sliders: {
      // Three faders, each set somewhere else: the settings of something.
      const float rows[3][2] = {{4.0f, 10.5f}, {8.0f, 5.0f}, {12.0f, 9.0f}};
      for (const auto& row : rows) {
        list->AddLine(p(2.5f, row[0]), p(13.5f, row[0]), colour, stroke);
        list->AddCircleFilled(p(row[1], row[0]), 1.9f * u, colour, 12);
      }
      break;
    }
    case Icon::FullScreen:
    case Icon::LeaveFullScreen: {
      // Four corners of a frame, as wide as the close cross: pointing out, the picture takes
      // the whole screen; pointing in, it goes back into its window. Pointing in, the corners
      // keep a gap between them: at 7 and 9 they met in the middle and read as a plus (the
      // person, 2026-12-07: "Why is the full screen button a plus ?").
      const bool out = icon == Icon::FullScreen;
      const float a = out ? 4.0f : 6.5f;    // the corner's point, on the near side
      const float b = out ? 7.0f : 3.5f;    // its arms' ends
      const float c = out ? 12.0f : 9.5f;   // the far side
      const float d = out ? 9.0f : 12.5f;
      const ImVec2 corners[4][3] = {{p(a, b), p(a, a), p(b, a)},
                                    {p(d, a), p(c, a), p(c, b)},
                                    {p(c, d), p(c, c), p(d, c)},
                                    {p(b, c), p(a, c), p(a, d)}};
      for (const auto& corner : corners) list->AddPolyline(corner, 3, colour, ImDrawFlags_None, stroke);
      break;
    }
  }
}

// --- digits that keep still ------------------------------------------------------------------

namespace {

// The widest digit of `font`, as it sets them.
float DigitAdvance(ImFont* font) {
  float widest = 0;
  for (char c = '0'; c <= '9'; ++c) widest = std::max(widest, font->GetCharAdvance(static_cast<ImWchar>(c)));
  return widest;
}

}  // namespace

float DigitsWidth(ImFont* font, const std::string& text) {
  const float digit = DigitAdvance(font);
  float width = 0;
  for (const char c : text) width += c >= '0' && c <= '9' ? digit : font->GetCharAdvance(static_cast<ImWchar>(c));
  return width;
}

void DrawDigits(ImDrawList* list, ImFont* font, ImVec2 pos, ImU32 colour, const std::string& text) {
  const float digit = DigitAdvance(font);
  float x = pos.x;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    const float own = font->GetCharAdvance(static_cast<ImWchar>(c));
    const float cell = c >= '0' && c <= '9' ? digit : own;
    // Each digit in the middle of a cell as wide as the widest.
    list->AddText(font, font->FontSize, ImVec2(std::round(x + (cell - own) * 0.5f), pos.y), colour, text.c_str() + i,
                  text.c_str() + i + 1);
    x += cell;
  }
}

}  // namespace bf6d::ui
