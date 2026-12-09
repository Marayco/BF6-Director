// Windows of their own over the workspace, like the controls of an effect in a compositor.

#include <algorithm>
#include <cmath>

#include "core/motion.h"
#include "imgui_internal.h"
#include "ui/director_ui.h"

namespace bf6d::ui {

namespace {

// Draws what a window drew this frame at `scale` of its size about `origin`, `alpha` as solid:
// its points and the rectangles they are clipped to alike, so what shows is the window itself
// made smaller, its shadow (which lies outside it, in the same list) with it. The windows inside
// it draw into lists of their own (Dear ImGui's DC.ChildWindows) and go the same way.
void DrawOpening(ImGuiWindow* window, ImVec2 origin, float scale, float alpha) {
  ImDrawList* list = window->DrawList;
  for (ImDrawVert& vertex : list->VtxBuffer) {
    vertex.pos.x = origin.x + (vertex.pos.x - origin.x) * scale;
    vertex.pos.y = origin.y + (vertex.pos.y - origin.y) * scale;
  }
  for (ImDrawCmd& command : list->CmdBuffer) {
    ImVec4& clip = command.ClipRect;
    clip.x = origin.x + (clip.x - origin.x) * scale;
    clip.y = origin.y + (clip.y - origin.y) * scale;
    clip.z = origin.x + (clip.z - origin.x) * scale;
    clip.w = origin.y + (clip.w - origin.y) * scale;
  }
  Fade(list, 0, alpha);
  for (ImGuiWindow* child : window->DC.ChildWindows) DrawOpening(child, origin, scale, alpha);
}

}  // namespace

bool DirectorUi::BeginPopOut(const char* id, const char* title, ImVec2 first_size, ImVec2 smallest, bool* open,
                             bool focus, Rect* content, const ImVec2* anchor, const ImVec2* from) {
  const ImVec2 first(std::min(first_size.x, in_->width), std::min(first_size.y, in_->height));
  // One that may be no smaller than it first is has just that size, whatever that becomes while
  // it is open (the catalog: as big as its cards make it), and is not sized by hand.
  const bool fixed = first_size.x == smallest.x && first_size.y == smallest.y;
  ImGui::SetNextWindowSize(first, fixed ? ImGuiCond_Always : ImGuiCond_FirstUseEver);
  if (anchor) {
    // Each time it opens, beside what opened it, and wholly on the screen. One of a fixed size
    // goes there again when that place moves: the editor's size changed under it.
    PopOutOpening& known = openings_[ImHashStr(id)];   // a window's id is the hash of its name
    const bool moved = fixed && (known.anchor.x != anchor->x || known.anchor.y != anchor->y);
    known.anchor = *anchor;
    const float x = std::max(0.0f, std::min(anchor->x, in_->width) - first.x);
    const float y = std::max(0.0f, std::min(anchor->y, in_->height - first.y));
    ImGui::SetNextWindowPos(ImVec2(x, y), moved ? ImGuiCond_Always : ImGuiCond_Appearing);
  } else {
    // The first time it opens it stands over the middle of the picture, wholly on the screen
    // (2026-12-09: in a short window Settings opened with its title above the screen's top); after
    // that, where the person left it, at the size they gave it.
    const Rect place = FirstPlace(layout_, in_->width, in_->height, first.x, first.y);
    ImGui::SetNextWindowPos(ImVec2(place.x, place.y), ImGuiCond_FirstUseEver);
  }
  if (!fixed) {
    ImGui::SetNextWindowSizeConstraints(smallest, ImVec2(std::max(smallest.x, in_->width), std::max(smallest.y, in_->height)));
  }
  if (focus) ImGui::SetNextWindowFocus();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
  // Its grip is drawn here, not by Dear ImGui: Dear ImGui only keeps the place to grab.
  for (const ImGuiCol slot : {ImGuiCol_ResizeGrip, ImGuiCol_ResizeGripHovered, ImGuiCol_ResizeGripActive}) {
    ImGui::PushStyleColor(slot, ImVec4(0, 0, 0, 0));
  }
  ImGui::Begin(id, nullptr,
               ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
                   ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                   (fixed ? ImGuiWindowFlags_NoResize : 0));
  ImGui::PopStyleColor(3);
  ImGui::PopStyleVar(3);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));

  // As it opens it pops out of what opened it; EndPopOut draws it so. A window that was open
  // already and only comes to the front again does not.
  PopOutOpening& opening = openings_[ImGui::GetCurrentWindowRead()->ID];
  if (ImGui::IsWindowAppearing()) {
    opening.seconds = settings_.motion ? 0.0f : kOpenSeconds;
    opening.from_button = from != nullptr;
    if (from) opening.from = *from;
  }
  opening.seconds = OpeningTime(opening.seconds, in_->dt);

  const ImVec2 pos = ImGui::GetWindowPos();
  const ImVec2 size = ImGui::GetWindowSize();
  const ImVec2 min = pos;
  const ImVec2 max(pos.x + size.x, pos.y + size.y);
  ImDrawList* list = ImGui::GetWindowDrawList();
  // It floats: its shadow falls on the workspace around it.
  list->PushClipRect(ImVec2(0, 0), ImVec2(in_->width, in_->height), false);
  SoftShadowOutside(list, min, max, px(11), px(30), 205);
  list->PopClipRect();
  Raised(list, min, max, px(11), Hex(0x2E2E2E), Hex(0x232323));

  // The title strip: what it is, and the way to close it.
  const float strip = px(46);
  list->AddText(fonts_.title, fonts_.title->FontSize, ImVec2(min.x + px(16), min.y + std::round((strip - fonts_.title->FontSize) * 0.5f)),
                color::kText, title);
  if (IconButton("##close", Icon::Close, ImVec2(max.x - px(40), min.y + std::round((strip - px(28)) * 0.5f)), px(28),
                 "Close", "Esc")) {
    *open = false;
  }
  EtchH(list, min.x + px(12), max.x - px(12), min.y + strip);

  // The grip it is sized by, in its lower right corner.
  if (!fixed) {
    const ImVec2 corner(max.x - px(5), max.y - px(5));
    const ImU32 grip = WithAlpha(color::kTextFaint, 150);
    for (int i = 1; i <= 3; ++i) {
      const float reach = px(4.0f * static_cast<float>(i));
      list->AddLine(ImVec2(corner.x - reach, corner.y), ImVec2(corner.x, corner.y - reach), grip, std::max(1.0f, Pixel()));
    }
  }

  content->x = min.x + px(14);
  content->y = min.y + strip + px(10);
  content->w = size.x - px(28);
  content->h = size.y - strip - px(24);
  // What it draws from here on are its own rows: EndPopOut measures how far they reach.
  opening.name = id[0] == '#' && id[1] == '#' ? id + 2 : id;
  opening.content = *content;
  opening.first_vertex = list->VtxBuffer.Size;
  return content->w > 0 && content->h > 0;
}

void DirectorUi::EndPopOut() {
  ImGui::PopStyleVar();
  // While it opens, all it drew is drawn smaller and fainter about the point it comes out of: the
  // point of it nearest the button that opened it, or its middle. The pointer finds its controls
  // where they will be once it is open.
  ImGuiWindow* window = ImGui::GetCurrentWindowRead();
  const auto opening = openings_.find(window->ID);
  if (opening != openings_.end() && !opening->second.name.empty()) {
    // How far its rows reached past the content's left, right and bottom edges, before an
    // opening makes all it drew smaller.
    const Rect& c = opening->second.content;
    const ImVector<ImDrawVert>& points = window->DrawList->VtxBuffer;
    Spill spill;
    for (int i = std::max(0, opening->second.first_vertex); i < points.Size; ++i) {
      const ImVec2 p = points[i].pos;
      spill.left = std::max(spill.left, c.x - p.x);
      spill.right = std::max(spill.right, p.x - c.right());
      spill.bottom = std::max(spill.bottom, p.y - c.bottom());
    }
    spills_[opening->second.name] = spill;
  }
  if (settings_.motion && opening != openings_.end()) {
    const Opening look = OpeningAt(opening->second.seconds);
    if (!look.done()) {
      const ImVec2 min = window->Pos;
      const ImVec2 max(min.x + window->Size.x, min.y + window->Size.y);
      const ImVec2 origin = opening->second.from_button ? ImClamp(opening->second.from, min, max)
                                                        : ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
      DrawOpening(window, origin, look.scale, look.alpha);
    }
  }
  ImGui::End();
}

void DirectorUi::NoteBox(const std::string& name) {
  const ImVec2 min = ImGui::GetItemRectMin();
  const ImVec2 max = ImGui::GetItemRectMax();
  boxes_[name] = Rect{min.x, min.y, max.x - min.x, max.y - min.y};
}

void DirectorUi::NotePopOut(Knob which, bool open) {
  const auto at = std::find(popouts_.begin(), popouts_.end(), which);
  if (at != popouts_.end()) popouts_.erase(at);
  if (open) popouts_.push_back(which);
}

}  // namespace bf6d::ui
