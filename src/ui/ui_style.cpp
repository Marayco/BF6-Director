#include "ui/ui_style.h"

#include <windows.h>

#include <algorithm>
#include <cmath>

#include "core/timecode.h"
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

}  // namespace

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
  style.PopupBorderSize = 1;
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
  c[ImGuiCol_TextSelectedBg] = v(Hex(0xFFB224, 90));
  c[ImGuiCol_NavHighlight] = v(color::kAccent);
  c[ImGuiCol_Separator] = v(color::kLine);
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

void Lamp(ImDrawList* list, ImVec2 center, float radius, ImU32 colour, bool lit) {
  if (!lit) {
    list->AddCircleFilled(center, radius, Shade(colour, 0.38f), 20);
    list->AddCircle(center, radius, IM_COL32(0, 0, 0, 170), 20, g_pixel);
    return;
  }
  for (int i = 3; i >= 1; --i) {
    list->AddCircleFilled(center, radius * (1.0f + 0.6f * static_cast<float>(i)), WithAlpha(colour, 24), 24);
  }
  list->AddCircleFilled(center, radius, colour, 20);
  list->AddCircleFilled(ImVec2(center.x - radius * 0.28f, center.y - radius * 0.32f), radius * 0.36f,
                        IM_COL32(255, 255, 255, 130), 12);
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

float TextWidth(ImFont* font, const std::string& text) {
  return font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, text.c_str(), text.c_str() + text.size()).x;
}

void DrawTextFit(ImDrawList* list, ImFont* font, ImVec2 pos, float max_width, ImU32 colour,
                 const std::string& text) {
  if (max_width <= 0 || text.empty()) return;
  if (TextWidth(font, text) <= max_width) {
    list->AddText(font, font->FontSize, pos, colour, text.c_str(), text.c_str() + text.size());
    return;
  }
  static const char ellipsis[] = "\xE2\x80\xA6";
  const float room = max_width - TextWidth(font, ellipsis);
  size_t keep = text.size();
  while (keep > 0) {
    // Step back over a whole UTF-8 sequence, never into the middle of one.
    do {
      --keep;
    } while (keep > 0 && (static_cast<unsigned char>(text[keep]) & 0xC0) == 0x80);
    if (TextWidth(font, text.substr(0, keep)) <= room) break;
  }
  while (keep > 0 && text[keep - 1] == ' ') --keep;
  const std::string cut = text.substr(0, keep) + ellipsis;
  list->AddText(font, font->FontSize, pos, colour, cut.c_str(), cut.c_str() + cut.size());
}

// --- icons ---------------------------------------------------------------------------------
// Drawn as vectors on a 16-unit grid, so they stay sharp at every scale and need no atlas.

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
    case Icon::PanelBottom: {
      // A thin frame, so the filled side is what the eye reads.
      list->AddRect(p(2.5f, 3.5f), p(13.5f, 12.5f), colour, u * 1.5f, 0, std::max(1.0f, std::round(u)));
      if (icon == Icon::PanelLeft) list->AddRectFilled(p(2.5f, 3.5f), p(6.5f, 12.5f), colour, u);
      if (icon == Icon::PanelRight) list->AddRectFilled(p(9.5f, 3.5f), p(13.5f, 12.5f), colour, u);
      if (icon == Icon::PanelBottom) list->AddRectFilled(p(2.5f, 9), p(13.5f, 12.5f), colour, u);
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
  }
}

// --- timecode slate -------------------------------------------------------------------------

namespace {

float DigitWidth(float height) { return std::round(height * 0.54f); }
float DigitGap(float height) { return std::round(height * 0.16f); }
float ColonWidth(float height) { return std::round(height * 0.26f); }

void DrawSegment(ImDrawList* list, ImVec2 a, ImVec2 b, float thickness, ImU32 colour) {
  // A bar with pointed ends, as on a seven-segment display.
  const float h = thickness * 0.5f;
  if (a.y == b.y) {
    const ImVec2 points[6] = {{a.x, a.y}, {a.x + h, a.y - h}, {b.x - h, a.y - h},
                              {b.x, a.y}, {b.x - h, a.y + h}, {a.x + h, a.y + h}};
    list->AddConvexPolyFilled(points, 6, colour);
  } else {
    const ImVec2 points[6] = {{a.x, a.y}, {a.x + h, a.y + h}, {a.x + h, b.y - h},
                              {a.x, b.y}, {a.x - h, b.y - h}, {a.x - h, a.y + h}};
    list->AddConvexPolyFilled(points, 6, colour);
  }
}

}  // namespace

float SlateWidth(const std::string& text, float height) {
  float width = 0;
  for (const char c : text) width += (c == ':' ? ColonWidth(height) : DigitWidth(height)) + DigitGap(height);
  return width > 0 ? width - DigitGap(height) : 0;
}

void DrawSlate(ImDrawList* list, ImVec2 top_left, float height, const std::string& text, ImU32 lit,
               ImU32 unlit, ImU32 glow) {
  const float thickness = std::max(2.0f, std::round(height * 0.15f));
  const float w = DigitWidth(height);
  const float inset = thickness * 0.5f;
  // Two passes: first the light the lit segments throw on the glass, then the segments.
  for (int pass = glow ? 0 : 1; pass < 2; ++pass) {
    float x = top_left.x;
    for (const char c : text) {
      if (c == ':') {
        const float cx = x + ColonWidth(height) * 0.5f;
        const float r = thickness * (pass == 0 ? 1.35f : 0.55f);
        const ImU32 colour = pass == 0 ? glow : lit;
        list->AddCircleFilled(ImVec2(cx, top_left.y + height * 0.32f), r, colour, 12);
        list->AddCircleFilled(ImVec2(cx, top_left.y + height * 0.68f), r, colour, 12);
        x += ColonWidth(height) + DigitGap(height);
        continue;
      }
      const float left = x + inset;
      const float right = x + w - inset;
      const float top = top_left.y + inset;
      const float middle = top_left.y + height * 0.5f;
      const float bottom = top_left.y + height - inset;
      const float gap = std::max(0.5f, thickness * 0.08f);
      const uint8_t mask = SevenSegment(c);
      const auto segment = [&](int bit, ImVec2 a, ImVec2 b) {
        const bool on = ((mask >> bit) & 1) != 0;
        if (pass == 0) {
          if (on) DrawSegment(list, a, b, thickness * 2.2f, glow);
        } else {
          DrawSegment(list, a, b, thickness, on ? lit : unlit);
        }
      };
      segment(0, ImVec2(left + gap, top), ImVec2(right - gap, top));
      segment(1, ImVec2(right, top + gap), ImVec2(right, middle - gap));
      segment(2, ImVec2(right, middle + gap), ImVec2(right, bottom - gap));
      segment(3, ImVec2(left + gap, bottom), ImVec2(right - gap, bottom));
      segment(4, ImVec2(left, middle + gap), ImVec2(left, bottom - gap));
      segment(5, ImVec2(left, top + gap), ImVec2(left, middle - gap));
      segment(6, ImVec2(left + gap, middle), ImVec2(right - gap, middle));
      x += w + DigitGap(height);
    }
  }
}

}  // namespace bf6d::ui
