// The film as a file: New, Open, Save and Save as, from the File menu and their keys. Films
// are kept in Documents\BF6 Director\Films (ui/files.h), one .bf6film file each
// (core/film_io.h). The dialogs are the editor's own, drawn like its other panels: a Windows
// file dialog would stop the game's frames while it is up.

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/file_names.h"
#include "core/film_io.h"
#include "imgui_internal.h"
#include "ui/director_ui.h"
#include "ui/files.h"
#include "ui/ui_parts.h"

namespace bf6d::ui {
namespace {

ImVec2 Min(const Rect& r) { return ImVec2(r.x, r.y); }

}  // namespace

std::string DirectorUi::FilmName() const {
  const std::string& title = doc_->film().title;
  return title.empty() ? std::string("Untitled film") : title;
}

void DirectorUi::AskToSave(AfterSave then) {
  if (!doc_->dirty()) {
    Then(then);
    return;
  }
  CloseFilmDialog();
  unsaved_then_ = then;
  unsaved_question_ = true;
}

void DirectorUi::Then(AfterSave then) {
  switch (then) {
    case AfterSave::Nothing:
      return;
    case AfterSave::NewFilm:
      StopPlayback();
      *doc_ = Document(GameFilm());
      Notify("A new film.", 1);
      return;
    case AfterSave::OpenChosen: {
      const std::string path = open_path_;
      open_path_.clear();
      ReadFilm(path);
      return;
    }
  }
}

void DirectorUi::NewFilm() { AskToSave(AfterSave::NewFilm); }

void DirectorUi::OpenFilm() {
  saved_films_ = SavedFilms();
  saved_chosen_ = saved_films_.empty() ? -1 : 0;
  // The film open now is not offered again at the top: the next one down is chosen instead.
  if (saved_films_.size() > 1 && saved_films_[0].path == doc_->file_path()) saved_chosen_ = 1;
  film_dialog_ = FilmDialog::Open;
  film_dialog_focus_ = true;
}

void DirectorUi::SaveFilm() {
  if (doc_->file_path().empty()) {
    SaveFilmAs(AfterSave::Nothing);
    return;
  }
  WriteFilm(doc_->file_path());
}

void DirectorUi::SaveFilmAs(AfterSave then) {
  strncpy_s(save_name_, FilmName().c_str(), _TRUNCATE);
  replace_armed_ = false;
  after_save_ = then;
  film_dialog_ = FilmDialog::SaveAs;
  film_dialog_focus_ = true;
}

void DirectorUi::CloseFilmDialog() {
  film_dialog_ = FilmDialog::None;
  replace_armed_ = false;
}

bool DirectorUi::WriteFilm(const std::string& path) {
  std::string error;
  if (!WriteText(path, FilmToText(doc_->film()), &error)) {
    Notify("The film was not saved: " + error + ".", 2);
    return false;
  }
  doc_->MarkSaved();
  doc_->SetFilePath(path);
  Notify("Saved " + FilmName() + ".", 1);
  return true;
}

bool DirectorUi::ReadFilm(const std::string& path) {
  std::string text;
  std::string error;
  Film film;
  if (!ReadText(path, &text, &error) || !FilmFromText(text, &film, &error)) {
    Notify("That film did not open: " + error + ".", 2);
    return false;
  }
  StopPlayback();
  *doc_ = Document(std::move(film));
  doc_->SetFilePath(path);
  Notify("Opened " + FilmName() + ".", 1);
  return true;
}

void DirectorUi::ShowFilmsFolder() {
  const std::string folder = FilmsFolder();
  std::string error;
  if (folder.empty()) {
    Notify("Windows did not say where your Documents folder is.", 2);
  } else if (!ShowFolder(folder, &error)) {
    Notify("The folder did not open: " + error + ".", 2);
  }
}

// The panel of a dialog over a dimmed workspace, in the middle of the window, a little above
// it. Returns its rectangle; call ImGui::End when done.
Rect DirectorUi::BeginDialog(const char* id, float width, float height) {
  width = std::min(width, in_->width - px(40));
  height = std::min(height, in_->height - px(40));
  const Rect panel{std::round((in_->width - width) * 0.5f), std::round(std::max(px(20), (in_->height - height) * 0.42f)),
                   width, height};
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(ImVec2(in_->width, in_->height));
  ImGui::Begin(id, nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
  ImDrawList* list = ImGui::GetWindowDrawList();
  list->AddRectFilled(ImVec2(0, 0), ImVec2(in_->width, in_->height), IM_COL32(0, 0, 0, 125));
  const ImVec2 min = Min(panel);
  const ImVec2 max(panel.right(), panel.bottom());
  SoftShadowOutside(list, min, max, px(11), px(34), 215);
  Raised(list, min, max, px(11), Hex(0x323232), Hex(0x252525));
  return panel;
}

// A button of a dialog. `kind`: 0 plain, 1 the one Enter presses (the accent, a little darker),
// 2 one that removes or replaces something (red).
bool DirectorUi::DialogButton(const char* label, ImVec2 min, float width, int kind, bool enabled) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float height = px(32);
  ImGui::SetCursorScreenPos(min);
  const bool clicked = ImGui::InvisibleButton(label, ImVec2(width, height)) && enabled;
  const bool hovered = enabled && ImGui::IsItemHovered();
  const bool held = enabled && ImGui::IsItemActive();
  const ImVec2 max(min.x + width, min.y + height);
  SoftShadow(list, min, max, px(6), px(3), 110);
  // White letters, unless the accent chosen is too light for them (core/accent.h LettersOn).
  ImU32 letters = IM_COL32_WHITE;
  if (kind != 0 && enabled) {
    const uint32_t fill = AccentFill(settings_.accent);
    if (kind == 1) letters = Hex(LettersOn(fill));
    const ImU32 base = kind == 2 ? color::kRecord : Hex(fill);
    const ImU32 top = held ? Shade(base, 0.62f) : hovered ? Blend(base, IM_COL32_WHITE, 0.1f) : base;
    Raised(list, min, max, px(6), top, Shade(top, 0.8f));
  } else {
    ButtonFace(list, min, max, px(6), held ? Face::Held : hovered ? Face::Hover : Face::Rest);
  }
  const char* end = ImGui::FindRenderedTextEnd(label);
  const float label_width = fonts_.body->CalcTextSizeA(fonts_.body->FontSize, FLT_MAX, 0, label, end).x;
  list->AddText(fonts_.body, fonts_.body->FontSize,
                ImVec2(std::round(min.x + (width - label_width) * 0.5f),
                       std::round(min.y + (height - fonts_.body->FontSize) * 0.5f) + (held ? Pixel() : 0.0f)),
                !enabled ? color::kTextFaint : kind != 0 ? letters : color::kText, label, end);
  return clicked;
}

float DirectorUi::DialogButtonWidth(const char* label) const {
  const char* end = ImGui::FindRenderedTextEnd(label);
  return std::max(px(92), fonts_.body->CalcTextSizeA(fonts_.body->FontSize, FLT_MAX, 0, label, end).x + px(32));
}

void DirectorUi::DrawFilmDialog() {
  if (film_dialog_ == FilmDialog::None) return;
  const bool open = film_dialog_ == FilmDialog::Open;
  const float pad = px(20);
  const Rect panel = BeginDialog("##film-dialog", open ? px(560) : px(480), open ? px(470) : px(214));
  ImDrawList* list = ImGui::GetWindowDrawList();
  float y = panel.y + pad;
  list->AddText(fonts_.title, fonts_.title->FontSize, ImVec2(panel.x + pad, y), color::kText,
                open ? "Open a film" : "Save the film as");
  y += fonts_.title->FontSize + px(6);
  const std::string where = "In Documents\\BF6 Director\\Films";
  list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(panel.x + pad, y), color::kTextFaint, where.c_str());
  y += fonts_.caption->FontSize + px(14);
  const float button_y = panel.bottom() - pad - px(32);
  const float inner_w = panel.w - pad * 2;
  bool accept = false;
  bool cancel = false;

  if (open) {
    // The films, the one saved last first.
    const ImVec2 box_min(panel.x + pad, y);
    const ImVec2 box_max(panel.right() - pad, button_y - px(16));
    Recessed(list, box_min, box_max, px(6), color::kInset);
    if (saved_films_.empty()) {
      const char* none = "No films saved yet. File, Save the film as... keeps the one you are making.";
      list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(box_min.x + px(14), box_min.y + px(14)), color::kTextDim,
                    none, nullptr, box_max.x - box_min.x - px(28));
    } else {
      ImGui::SetCursorScreenPos(ImVec2(box_min.x + px(4), box_min.y + px(4)));
      ImGui::BeginChild("##films", ImVec2(box_max.x - box_min.x - px(8), box_max.y - box_min.y - px(8)), false,
                        ImGuiWindowFlags_NoBackground);
      ImDrawList* rows = ImGui::GetWindowDrawList();
      const float row_h = px(40);
      const float row_w = ImGui::GetContentRegionAvail().x;
      for (int i = 0; i < static_cast<int>(saved_films_.size()); ++i) {
        const SavedFilm& film = saved_films_[static_cast<size_t>(i)];
        const ImVec2 row_min = ImGui::GetCursorScreenPos();
        const ImVec2 row_max(row_min.x + row_w, row_min.y + row_h);
        ImGui::PushID(i);
        const bool clicked = ImGui::InvisibleButton("##film", ImVec2(row_w, row_h));
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        if (clicked) saved_chosen_ = i;
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
          saved_chosen_ = i;
          accept = true;
        }
        RowPlate(rows, row_min, row_max, saved_chosen_ == i, hovered);
        const std::string when = WhenText(film.modified) + (film.path == doc_->file_path() ? ", open now" : "");
        const float when_w = TextWidth(fonts_.caption, when);
        DrawTextFit(rows, fonts_.body, ImVec2(row_min.x + px(12), row_min.y + std::round((row_h - fonts_.body->FontSize) * 0.5f)),
                    row_w - when_w - px(36), color::kText, film.name);
        rows->AddText(fonts_.caption, fonts_.caption->FontSize,
                      ImVec2(row_max.x - px(12) - when_w, row_min.y + std::round((row_h - fonts_.caption->FontSize) * 0.5f)),
                      color::kTextFaint, when.c_str());
      }
      ImGui::EndChild();
    }
    // Show the folder at the left; Cancel and Open at the right.
    const float folder_w = DialogButtonWidth("Show the folder");
    if (DialogButton("Show the folder", ImVec2(panel.x + pad, button_y), folder_w, 0)) ShowFilmsFolder();
    const float open_w = DialogButtonWidth("Open");
    const float cancel_w = DialogButtonWidth("Cancel##open");
    const ImVec2 open_min(panel.right() - pad - open_w, button_y);
    const bool chosen = saved_chosen_ >= 0 && saved_chosen_ < static_cast<int>(saved_films_.size());
    if (DialogButton("Open", open_min, open_w, 1, chosen)) accept = true;
    if (DialogButton("Cancel##open", ImVec2(open_min.x - px(10) - cancel_w, button_y), cancel_w, 0)) cancel = true;
    if (chosen && ImGui::IsKeyPressed(ImGuiKey_Enter, false)) accept = true;
    if (chosen && accept) {
      open_path_ = saved_films_[static_cast<size_t>(saved_chosen_)].path;
      CloseFilmDialog();
      ImGui::End();
      AskToSave(AfterSave::OpenChosen);
      return;
    }
  } else {
    // The name, as the film is called and its file named.
    const ImVec2 field_min(panel.x + pad, y);
    const ImVec2 field_max(panel.right() - pad, y + px(34));
    Recessed(list, field_min, field_max, px(6), color::kInsetHover);
    ImGui::SetCursorScreenPos(field_min);
    PushWellStyle(px(10), px(34));
    ImGui::SetNextItemWidth(inner_w);
    if (film_dialog_focus_) ImGui::SetKeyboardFocusHere();
    if (ImGui::InputText("##save-name", save_name_, sizeof(save_name_), ImGuiInputTextFlags_AutoSelectAll)) {
      replace_armed_ = false;
    }
    const bool typing_name = ImGui::IsItemActive();
    PopWellStyle();
    if (typing_name) FocusRim(list, field_min, field_max, px(6));
    y = field_max.y + px(10);
    const std::string file = SafeFileName(save_name_) + kFilmExtension;
    const std::string folder = FilmsFolder();
    const std::string path = folder.empty() ? std::string() : folder + "\\" + file;
    const bool exists = !path.empty() && path != doc_->file_path() && FileExists(path);
    const std::string note = exists ? "A film named " + SafeFileName(save_name_) + " is there already." : "Saved as " + file;
    DrawTextFit(list, fonts_.caption, ImVec2(panel.x + pad, y), inner_w, exists ? color::Accent() : color::kTextFaint, note);
    const char* save_label = exists && replace_armed_ ? "Replace it" : "Save";
    const float save_w = DialogButtonWidth(save_label);
    const float cancel_w = DialogButtonWidth("Cancel##save");
    const ImVec2 save_min(panel.right() - pad - save_w, button_y);
    const bool ok = !path.empty();
    bool save = DialogButton(save_label, save_min, save_w, exists && replace_armed_ ? 2 : 1, ok);
    if (DialogButton("Cancel##save", ImVec2(save_min.x - px(10) - cancel_w, button_y), cancel_w, 0)) cancel = true;
    if (ok && ImGui::IsKeyPressed(ImGuiKey_Enter, false)) save = true;
    if (save) {
      if (exists && !replace_armed_) {
        replace_armed_ = true;   // the first press says it is there; the second replaces it
      } else {
        std::string name = save_name_;
        const size_t first = name.find_first_not_of(' ');
        name = first == std::string::npos ? std::string() : name.substr(first);
        while (!name.empty() && name.back() == ' ') name.pop_back();
        if (!name.empty() && name != doc_->film().title) doc_->EditFilm("Name the film")->title = name;
        if (WriteFilm(path)) {
          const AfterSave then = after_save_;
          after_save_ = AfterSave::Nothing;
          CloseFilmDialog();
          ImGui::End();
          Then(then);
          return;
        }
      }
    }
  }
  film_dialog_focus_ = false;
  const bool outside =
      ImGui::IsMouseClicked(0) && !ImGui::IsMouseHoveringRect(Min(panel), ImVec2(panel.right(), panel.bottom()), false);
  ImGui::End();
  if (cancel || outside) {
    after_save_ = AfterSave::Nothing;
    open_path_.clear();
    CloseFilmDialog();
  }
}

void DirectorUi::DrawUnsavedQuestion() {
  if (!unsaved_question_) return;
  const float pad = px(20);
  const std::string title = "Save the changes to " + FilmName() + "?";
  const char* body = "Changes that are not saved are lost.";
  const Rect panel = BeginDialog("##unsaved-question", px(470), px(150));
  ImDrawList* list = ImGui::GetWindowDrawList();
  float y = panel.y + pad;
  DrawTextFit(list, fonts_.title, ImVec2(panel.x + pad, y), panel.w - pad * 2, color::kText, title);
  y += fonts_.title->FontSize + px(10);
  list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(panel.x + pad, y), color::kTextDim, body);
  const float button_y = panel.bottom() - pad - px(32);
  const float save_w = DialogButtonWidth("Save");
  const float drop_w = DialogButtonWidth("Don't save");
  const float cancel_w = DialogButtonWidth("Cancel##unsaved");
  const ImVec2 save_min(panel.right() - pad - save_w, button_y);
  const ImVec2 drop_min(save_min.x - px(10) - drop_w, button_y);
  const bool save = DialogButton("Save", save_min, save_w, 1) || ImGui::IsKeyPressed(ImGuiKey_Enter, false);
  const bool drop = DialogButton("Don't save", drop_min, drop_w, 2);
  const bool cancel = DialogButton("Cancel##unsaved", ImVec2(drop_min.x - px(10) - cancel_w, button_y), cancel_w, 0);
  const bool outside =
      ImGui::IsMouseClicked(0) && !ImGui::IsMouseHoveringRect(Min(panel), ImVec2(panel.right(), panel.bottom()), false);
  ImGui::End();
  const AfterSave then = unsaved_then_;
  if (save) {
    unsaved_question_ = false;
    if (doc_->file_path().empty()) {
      SaveFilmAs(then);   // the rest follows once it is saved
    } else if (WriteFilm(doc_->file_path())) {
      Then(then);
    }
  } else if (drop) {
    unsaved_question_ = false;
    Then(then);
  } else if (cancel || outside) {
    unsaved_question_ = false;
    open_path_.clear();
  }
}

}  // namespace bf6d::ui
