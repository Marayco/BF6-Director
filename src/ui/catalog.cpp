// The catalog, "Select your actor": what + opens. A small window beside the outliner holds the
// kinds of soldier the level can make as cards, each with his portrait once he has been seen and,
// in its corner, how many of his kind the film has; under them the name of the one chosen, Select
// and Back. The cards' pictures come with the editor (core/portrait_pack.h). The eye beside the
// name stands the one chosen in front of the camera, in the game's own picture, for as long as the
// catalog is open: off unless the person switches it on.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "core/cast.h"
#include "core/portrait.h"
#include "imgui_internal.h"
#include "ui/director_ui.h"
#include "ui/ui_parts.h"

namespace bf6d::ui {
namespace {

// A head and shoulders, for a soldier not seen yet.
void Silhouette(ImDrawList* list, ImVec2 min, ImVec2 max, ImU32 colour) {
  const float w = max.x - min.x, h = max.y - min.y;
  const float middle = min.x + w * 0.5f;
  const float head = w * 0.17f;
  const ImVec2 centre(middle, min.y + h * 0.40f);
  list->PushClipRect(min, max, true);
  list->AddCircleFilled(centre, head, colour, 32);
  const float shoulders = w * 0.36f;
  const float top = centre.y + head * 1.3f;
  list->PathClear();
  list->PathArcTo(ImVec2(middle, top + shoulders), shoulders, IM_PI, IM_PI * 2.0f, 24);
  list->PathLineTo(ImVec2(middle + shoulders, max.y));
  list->PathLineTo(ImVec2(middle - shoulders, max.y));
  list->PathFillConvex(colour);
  list->PopClipRect();
}

ImVec2 Min(const Rect& r) { return ImVec2(r.x, r.y); }
ImVec2 Max(const Rect& r) { return ImVec2(r.right(), r.bottom()); }

}  // namespace

void DirectorUi::OpenCatalog() {
  kinds_ = host_->SoldierKinds();
  kinds_read_at_ = ImGui::GetTime();
  if (!kinds_.empty() || !host_->StageState().scanning) catalog_wanted_until_ = -1;
  if (kinds_.empty()) {
    if (host_->StageState().scanning) {
      // The catalog opens by itself once they are read (DrawCatalog).
      if (catalog_wanted_until_ < ImGui::GetTime()) {
        Notify("Reading the level's soldiers...");
        catalog_wanted_until_ = ImGui::GetTime() + 20.0;
      }
      return;
    }
    BeginPlacing(0, "Soldier", {});   // a level whose soldiers name no kit: the ordinary soldier
    return;
  }
  // The one chosen stands in the picture only when the person asked for that (the catalog's eye).
  if (settings_.catalog_preview && host_->BoothState().can) {
    std::string error;
    if (!host_->OpenBooth(&error)) {
      Notify(error + ".", 2);
      return;
    }
  }
  StopPlayback();
  if (following_) EndFollowing(true);
  if (vehicle_following_) EndVehicleFollowing(true);   // vehicles_ui.cpp: it would turn as the pointer goes over the cards
  if (dragging_) doc_->EndGesture();
  dragging_ = false;
  palette_open_ = false;
  menu_open_ = -1;
  CloseVehiclePicker();       // one picker beside the outliner at a time
  EndPlacingVehicle(true);
  catalog_open_ = true;
  catalog_age_ = 0;
  catalog_asked_at_ = -1;
  catalog_told_ = 0;
  catalog_in_view_ = -1;
  catalog_index_ = std::max(0, std::min(catalog_index_, static_cast<int>(kinds_.size()) - 1));
}

void DirectorUi::CloseCatalog() {
  if (!catalog_open_) return;
  catalog_open_ = false;
  catalog_rect_ = catalog_cards_ = catalog_chosen_ = Rect{};
  host_->CloseBooth();
}

void DirectorUi::ChooseInCatalog(int index) {
  const int count = static_cast<int>(kinds_.size());
  if (count == 0) return;
  catalog_index_ = ((index % count) + count) % count;
}

// The one chosen goes on to be placed: he is made, and the pointer carries him over the picture.
void DirectorUi::SelectFromCatalog() {
  if (kinds_.empty()) return;
  const SoldierKind kind = kinds_[static_cast<size_t>(std::max(0, std::min(catalog_index_, static_cast<int>(kinds_.size()) - 1)))];
  if (!kind.ready) {
    Notify(kind.name + " cannot be made right now: the place of the level that makes him is busy.", 2);
    return;
  }
  CloseCatalog();
  BeginPlacing(kind.id, kind.name, kind.kit);
}

// The one chosen stands in the game's own picture, in front of the camera: a lit ring on the
// ground under him, and his outline while he is on his way.
void DirectorUi::DrawBoothInPicture() {
  if (monitor_.w <= 0 || monitor_.h <= 0 || kinds_.empty()) return;
  const BoothNow booth = host_->BoothState();
  CameraView view;
  if (!booth.can || !booth.open || !host_->View(&view)) return;
  const SoldierKind& chosen = kinds_[static_cast<size_t>(std::max(0, std::min(catalog_index_, static_cast<int>(kinds_.size()) - 1)))];
  const float aspect = monitor_.w / monitor_.h;
  const bool standing = booth.standing && booth.kind == chosen.id;
  ImDrawList* list = ImGui::GetWindowDrawList();
  list->PushClipRect(Min(monitor_), Max(monitor_), true);
  const auto on_monitor = [&](float u, float v) { return ImVec2(monitor_.x + u * monitor_.w, monitor_.y + v * monitor_.h); };
  constexpr int kSegments = 48;
  float ring[kSegments * 2];
  ImVec2 points[kSegments];
  if (RingInPicture(view, aspect, booth.feet, 0.62f, kSegments, ring)) {
    for (int i = 0; i < kSegments; ++i) points[i] = on_monitor(ring[i * 2], ring[i * 2 + 1]);
    list->AddConvexPolyFilled(points, kSegments, WithAlpha(color::Accent(), standing ? 34u : 18u));
    list->AddPolyline(points, kSegments, WithAlpha(color::Accent(), standing ? 230u : 120u), ImDrawFlags_Closed, px(2));
  }
  if (RingInPicture(view, aspect, booth.feet, 0.86f, kSegments, ring)) {
    for (int i = 0; i < kSegments; ++i) points[i] = on_monitor(ring[i * 2], ring[i * 2 + 1]);
    list->AddPolyline(points, kSegments, WithAlpha(color::Accent(), standing ? 80u : 40u), ImDrawFlags_Closed, Pixel());
  }
  if (!standing) {
    Figure figure;
    if (FigureInPicture(view, aspect, booth.feet, &figure) && figure.body.size() >= 6) {
      std::vector<ImVec2> body;
      for (size_t i = 0; i + 1 < figure.body.size(); i += 2) body.push_back(on_monitor(figure.body[i], figure.body[i + 1]));
      const ImU32 line = WithAlpha(color::Accent(), 150);
      list->AddPolyline(body.data(), static_cast<int>(body.size()), line, ImDrawFlags_Closed, px(2));
      list->AddCircle(on_monitor(figure.head[0], figure.head[1]), std::max(px(2), figure.head_radius * monitor_.h), line, 24, px(2));
    }
  }
  list->PopClipRect();
}

// A small window beside the outliner: the cards, what is known of the one chosen, Select and Back.
// The picture stays the game's, with the one chosen standing in it.
void DirectorUi::DrawCatalog() {
  // Asked for while the level's soldiers were still being read: it opens when they are.
  if (!catalog_open_ && catalog_wanted_until_ >= ImGui::GetTime() && ImGui::GetTime() - kinds_read_at_ > 0.5 && !placing_) {
    OpenCatalog();
  }
  if (!catalog_open_) return;
  // A film that plays has the camera: the catalog gives way.
  if (doc_->playing()) {
    CloseCatalog();
    return;
  }
  const double now = ImGui::GetTime();
  if (now - kinds_read_at_ > 0.5) {
    const uint64_t chosen = catalog_index_ < static_cast<int>(kinds_.size()) ? kinds_[static_cast<size_t>(catalog_index_)].id : 0;
    kinds_ = host_->SoldierKinds();
    kinds_read_at_ = now;
    for (size_t i = 0; i < kinds_.size(); ++i) {
      if (kinds_[i].id == chosen) catalog_index_ = static_cast<int>(i);
    }
  }
  if (kinds_.empty()) {
    CloseCatalog();
    return;
  }
  const int count = static_cast<int>(kinds_.size());
  catalog_index_ = std::max(0, std::min(catalog_index_, count - 1));
  const bool first = catalog_age_ == 0;
  catalog_age_ += std::max(in_->dt, 1e-4f);

  // Its keys, while nothing is being typed: the arrows choose, Enter selects, Esc goes back.
  constexpr int kAcross = 4;
  if (!ImGui::GetIO().WantTextInput) {
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      CloseCatalog();
      return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
      SelectFromCatalog();
      if (!catalog_open_) return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) ChooseInCatalog(catalog_index_ + 1);
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true)) ChooseInCatalog(catalog_index_ - 1);
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true) && catalog_index_ + kAcross < count) catalog_index_ += kAcross;
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true) && catalog_index_ - kAcross >= 0) catalog_index_ -= kAcross;
  }

  // The booth shows the one chosen: asked for when another stands there, not while one is on his way.
  const SoldierKind& chosen = kinds_[static_cast<size_t>(catalog_index_)];
  const BoothNow booth = host_->BoothState();
  if (booth.can && booth.open && !booth.busy && booth.kind != chosen.id && now - catalog_asked_at_ > 0.25) {
    host_->ShowInBooth(chosen.id);
    catalog_asked_at_ = now;
  }

  // How big it is: as wide as four cards, as tall as its rows of them and what stands under them. A
  // size below the editor's own: its cards and the room between them at 0.85 of what the editor's
  // scale makes of them, the name under them in the body face.
  const auto small = [this](float units) { return px(units * 0.85f); };
  const float strip = px(46);
  const float width = small(336);
  const float inner = width - px(28);
  const float gap = small(8);
  const float card_w = std::floor((inner - gap * static_cast<float>(kAcross - 1)) / static_cast<float>(kAcross));
  const float card_h = std::round(card_w * 1.25f);
  const int rows = (count + kAcross - 1) / kAcross;
  const float cards_w = static_cast<float>(kAcross) * (card_w + gap) - gap;
  const float grid_h = static_cast<float>(rows) * (card_h + gap) - gap;
  // It shows no more rows of cards than the window has room for between the top of the picture
  // and the status line, and never fewer than two: the others are scrolled to (the wheel, the
  // bar beside the cards, the arrow keys).
  const float around = strip + px(10) + small(12) + fonts_.body->FontSize + small(12) + px(32) + px(14);
  const float top = layout_.picture.y + px(10);
  const float foot = (layout_.status.h > 0 ? layout_.status.y : in_->height) - px(8);
  const int room = static_cast<int>(std::floor((foot - top - around + gap) / (card_h + gap)));
  const int in_view = std::min(rows, std::max(2, room));
  const bool scrolls = in_view < rows;
  const float cards_h = static_cast<float>(in_view) * (card_h + gap) - gap;
  const float height = around + cards_h;
  const ImVec2 anchor((layout_.left.w > 0 ? layout_.left.right() : 0.0f) + px(10) + width, top);

  bool open = true;
  bool select = false;
  Rect content;
  if (BeginPopOut("##catalog", "Select your actor", ImVec2(width, height), ImVec2(width, height), &open, first, &content,
                  &anchor, nullptr)) {
    ImDrawList* list = ImGui::GetWindowDrawList();
    catalog_rect_ = Rect{ImGui::GetWindowPos().x, ImGui::GetWindowPos().y, ImGui::GetWindowSize().x, ImGui::GetWindowSize().y};
    catalog_cards_ = Rect{content.x, content.y, cards_w, cards_h};
    // --- the cards, in a room of their own that scrolls when there are more rows than it shows ---
    // The room reaches `gap` past the cards on every side, for the glow around the one chosen,
    // and when it scrolls as far right as its bar goes, in the window's margin.
    ImGui::SetCursorScreenPos(ImVec2(content.x - gap, content.y - gap));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, px(6));
    ImGui::BeginChild("##cards", ImVec2(scrolls ? gap + inner + px(11) : cards_w + gap * 2, cards_h + gap * 2), false,
                      ImGuiWindowFlags_NoBackground |
                          (scrolls ? 0 : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse));
    ImGui::PopStyleVar();
    ImDrawList* cards = ImGui::GetWindowDrawList();
    const ImVec2 first_card(ImGui::GetCursorScreenPos().x + gap, ImGui::GetCursorScreenPos().y + gap);   // moves as it scrolls
    for (int i = 0; i < count; ++i) {
      const SoldierKind& kind = kinds_[static_cast<size_t>(i)];
      const ImVec2 min(first_card.x + static_cast<float>(i % kAcross) * (card_w + gap),
                       first_card.y + static_cast<float>(i / kAcross) * (card_h + gap));
      const ImVec2 max(min.x + card_w, min.y + card_h);
      ImGui::PushID(i);
      ImGui::SetCursorScreenPos(min);
      if (ImGui::InvisibleButton("##card", ImVec2(card_w, card_h))) catalog_index_ = i;
      const bool hovered = ImGui::IsItemHovered();
      const bool twice = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
      const ImGuiID card = ImGui::GetItemID();
      if (hovered) {
        Tooltip(kind.name + (kind.ready ? "" : " (the place of the level that makes him is busy)") +
                    (kind.in_film == 1 ? ": 1 in the film" : kind.in_film > 1 ? ": " + std::to_string(kind.in_film) + " in the film" : ""),
                "");
      }
      ImGui::PopID();
      const bool is_chosen = i == catalog_index_;
      if (is_chosen) catalog_chosen_ = Rect{min.x, min.y, card_w, card_h};
      const float lit = Eased(card, is_chosen ? 1.0f : hovered ? 0.5f : 0.0f, 0.1f);
      if (is_chosen) Glow(cards, min, max, px(6), px(9), color::Accent(), 70);
      Recessed(cards, min, max, px(6), Hex(0x141414));
      const ImVec2 face_min(min.x + Pixel(), min.y + Pixel());
      const ImVec2 face_max(max.x - Pixel(), max.y - Pixel());
      float uv0[2], uv1[2];
      if (in_->portraits && PortraitCell(kind.portrait, uv0, uv1)) {
        cards->AddImageRounded(in_->portraits, face_min, face_max, ImVec2(uv0[0], uv0[1]), ImVec2(uv1[0], uv1[1]),
                               Blend(Hex(0xB4B4B4), IM_COL32_WHITE, lit), px(5));
      } else {
        Silhouette(cards, face_min, face_max, Blend(Hex(0x262626), Hex(0x343434), lit));
      }
      if (!kind.ready) cards->AddRectFilled(face_min, face_max, Hex(0x0C0C0C, 150), px(5));
      if (is_chosen) {
        cards->AddRect(min, max, color::Accent(), px(6), 0, std::max(1.0f, px(2)));
      } else if (lit > 0.01f) {
        cards->AddRect(min, max, WithAlpha(IM_COL32_WHITE, static_cast<unsigned>(70.0f * lit)), px(6), 0, Pixel());
      }
      // How many of his kind the film has: a number in the corner of his icon.
      if (kind.in_film > 0) {
        const std::string number = std::to_string(kind.in_film);
        const float radius = small(9);
        const ImVec2 centre(max.x - radius - px(3), min.y + radius + px(3));
        const float half = std::max(0.0f, (TextWidth(fonts_.caption, number) - radius) * 0.5f);
        cards->AddRectFilled(ImVec2(centre.x - radius - half * 2.0f, centre.y - radius), ImVec2(centre.x + radius, centre.y + radius),
                             color::Accent(), radius);
        cards->AddText(fonts_.caption, fonts_.caption->FontSize,
                       ImVec2(std::round(centre.x - half - TextWidth(fonts_.caption, number) * 0.5f),
                              std::round(centre.y - fonts_.caption->FontSize * 0.5f)),
                       Hex(0x141414), number.c_str());
      }
      if (twice) select = true;
    }
    // As far down as the last row goes, and `gap` under it as there is above the first.
    ImGui::SetCursorScreenPos(ImVec2(first_card.x, first_card.y + grid_h));
    ImGui::Dummy(ImVec2(cards_w, gap));
    // The one chosen comes into view when another was chosen (a key, a click on a card half in
    // view) and when the catalog opens; the wheel and the bar are free to leave him.
    if (scrolls && catalog_index_ != catalog_in_view_) {
      const float row_top = static_cast<float>(catalog_index_ / kAcross) * (card_h + gap);
      if (row_top < ImGui::GetScrollY()) {
        ImGui::SetScrollY(row_top);
      } else if (row_top + card_h > ImGui::GetScrollY() + cards_h) {
        ImGui::SetScrollY(row_top + card_h - cards_h);
      }
    }
    catalog_in_view_ = catalog_index_;
    ImGui::EndChild();
    if (select) {
      SelectFromCatalog();
      if (!catalog_open_) {
        EndPopOut();
        return;
      }
    }

    // --- the one chosen: his name (and, when he could not be shown, why) ---
    const float name_y = content.y + cards_h + small(12);
    const bool failed = booth.failed && booth.kind == chosen.id;
    // At the end of the line, the eye: whether the one chosen stands in the picture, in front of
    // the camera, while he is chosen. Off unless the person switches it on; kept with the settings.
    const float eye = booth.can ? px(22) : 0.0f;
    DrawTextFit(list, fonts_.body, ImVec2(content.x, name_y), inner - (eye > 0 ? eye + px(6) : 0.0f),
                failed || !chosen.ready ? color::kTextDim : color::kText, chosen.name);
    if (failed && catalog_told_ != chosen.id) {
      catalog_told_ = chosen.id;
      Notify(booth.note.empty() ? chosen.name + " could not be brought in front of the camera." : booth.note, 2);
    }
    if (eye > 0) {
      const bool shown = settings_.catalog_preview;
      const ImVec2 eye_pos(content.x + inner - eye, std::round(name_y + (fonts_.body->FontSize - eye) * 0.5f));
      if (IconButton("##catalog-eye", shown ? Icon::Eye : Icon::EyeOff, eye_pos, eye,
                     shown ? "The one chosen stands in the picture. Click to leave the picture as it is."
                           : "Show the one chosen in the picture, in front of the camera",
                     {}, shown, shown ? color::Accent() : 0)) {
        std::string error;
        bool done = true;
        if (shown) {
          host_->CloseBooth();
        } else {
          done = host_->OpenBooth(&error);
          if (!done) Notify(error + ".", 2);
        }
        if (done) {
          Settings settings = settings_;
          settings.catalog_preview = !shown;
          ChangeSettings(settings);
          catalog_asked_at_ = -1;
          catalog_told_ = 0;
        }
      }
    }
    // --- Back and Select, at the foot ---
    const float button_y = content.bottom() - px(32) + px(4);
    const float back = DialogButtonWidth("Back");
    if (DialogButton("Back", ImVec2(content.x, button_y), back, 0)) open = false;
    if (open && DialogButton("Select", ImVec2(content.x + back + px(8), button_y), inner - back - px(8), 1, chosen.ready)) {
      SelectFromCatalog();
      if (!catalog_open_) {
        EndPopOut();
        return;
      }
    }
  }
  EndPopOut();
  if (!open) CloseCatalog();
}

}  // namespace bf6d::ui