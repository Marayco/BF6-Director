// How an actor's picked clip is performed, on the Actor page: its speed, its direction, where in
// its cue it begins, and a freeze frame. core/performance.h ClipMoment says which moment of the cue
// each setting shows; the director poses the actor there.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>

#include "core/anim_names.h"
#include "core/performance.h"
#include "ui/director_ui.h"
#include "ui/ui_parts.h"

namespace bf6d::ui {
namespace {

constexpr const char* kShapeGesture = "time-clip";
constexpr double kAskAgainSeconds = 2.0;   // a cue's length not known yet is asked again after this

// "0.5x", "2x", "1.25x"
std::string SpeedText(float speed) {
  char text[32];
  std::snprintf(text, sizeof(text), "%gx", static_cast<double>(speed));
  return text;
}

// "0.50 s"
std::string SecondsText(int sixtieths) { return Format("%.2f s", static_cast<double>(sixtieths) / 60.0); }

}  // namespace

std::string ClipTimingText(const Clip& clip) {
  std::string text;
  const auto add = [&](const std::string& part) { text += (text.empty() ? "" : ", ") + part; };
  if (clip.hold) {
    add("frozen" + (clip.in > 0 ? " at " + SecondsText(clip.in) : std::string()));
    return text;
  }
  if (ClipSpeed(clip.speed) != 1.0f) add(SpeedText(ClipSpeed(clip.speed)));
  if (clip.reverse) add("reversed");
  if (clip.in > 0) add("from " + SecondsText(clip.in));
  return text;
}

void DirectorUi::PickClip(int item_id, int index) {
  PickActor(item_id, false);
  clip_item_ = item_id;
  clip_index_ = index;
  clip_last_ = -1;
  clip_focus_ = true;
  walk_focus_ = false;
  actor_focus_ = false;
}

int DirectorUi::CueSixtiethsOf(const std::string& label) {
  const double now = ImGui::GetTime();
  const auto known = cue_sixtieths_.find(label);
  if (known != cue_sixtieths_.end() && (known->second.first > 0 || now - known->second.second < kAskAgainSeconds)) {
    return known->second.first;
  }
  int found = 0;
  if (IsClipPath(label)) {
    for (const AnimInfo& clip : host_->Animations(label, 8).shown) {
      if (clip.name == label && clip.sixtieths > 0) found = clip.sixtieths;
    }
  } else {
    for (const StageCue& cue : host_->StageCues()) {
      if (cue.name == label && cue.seconds > 0) found = static_cast<int>(std::lround(cue.seconds * 60.0f));
    }
  }
  cue_sixtieths_[label] = {found, now};
  return found;
}

void DirectorUi::StoreClip(int item_id, int index, const Clip& clip, const char* label, const char* gesture) {
  const char* step = gesture && *gesture ? gesture : "store-clip";
  if (Item* edit = doc_->EditItem(item_id, label, step)) {
    if (index >= 0 && index < static_cast<int>(edit->clips.size())) edit->clips[static_cast<size_t>(index)] = clip;
  }
  if (step != gesture) doc_->EndGesture();
}

void DirectorUi::DrawClipTiming(int item_id, const std::string& name) {
  clip_boxes_ = ClipTimingBoxes{};
  const Item* actor = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.id == item_id && item.kind == ItemKind::Actor) actor = &item;
  }
  if (!actor || actor->clips.empty()) return;
  const int fps = std::max(1, doc_->film().fps);
  const bool picked = clip_item_ == item_id && clip_index_ >= 0 && clip_index_ < static_cast<int>(actor->clips.size());
  if (!picked) {
    Section("Timing", false);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const std::string text =
        "Click one of " + name + "'s performances on the timeline for its speed, its direction and a freeze frame.";
    Note(fonts_.caption, at.x, at.y, row_width_, text.c_str());
    ImGui::Dummy(ImVec2(row_width_, px(6)));
    return;
  }
  const int index = clip_index_;
  const Clip& clip = actor->clips[static_cast<size_t>(index)];
  // Reset: as the game plays it.
  if (Section("Timing", true)) {
    Clip plain = clip;
    plain.speed = 1.0f;
    plain.reverse = false;
    plain.in = 0;
    plain.hold = false;
    StoreClip(item_id, index, plain, "Reset performance's timing", "");
    Notify(TitleOf(clip.label) + " plays as the game plays it again.", 1);
    return;
  }
  const int cue = CueSixtiethsOf(clip.label);
  {
    // Which clip, how long it is on the timeline; Fit length makes it as long as its cue plays once.
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const std::string about = TitleOf(clip.label) + ", " + Format("%.1f s", static_cast<double>(clip.length) / fps);
    const int fits = ClipFramesToPlay(clip, cue, fps);
    const bool can_fit = cue > 0 && !clip.hold && fits != clip.length;
    float right = at.x + row_width_;
    if (can_fit) {
      const std::string tip = "Makes it as long as " + TitleOf(clip.label) + " takes once at this speed (" +
                              Format("%.1f s", static_cast<double>(fits) / fps) + ")";
      if (CaptionButton("##fit-clip", "Fit length", ImVec2(right, at.y - px(2)), tip)) {
        std::vector<Clip> clips = actor->clips;
        if (ResizeClip(&clips, index, fits, doc_->shot().length)) {
          StoreClip(item_id, index, clips[static_cast<size_t>(index)], "Fit performance's length", "");
        }
      }
      const ImVec2 button_min = ImGui::GetItemRectMin();
      const ImVec2 button_max = ImGui::GetItemRectMax();
      clip_boxes_.fit = Rect{button_min.x, button_min.y, button_max.x - button_min.x, button_max.y - button_min.y};
      right = button_min.x - px(6);
    }
    DrawTextFit(list, fonts_.caption, ImVec2(at.x, at.y + px(2)), right - at.x, color::kTextFaint, about);
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(24)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }
  Clip changed = clip;
  const char* label = nullptr;
  bool slid = false;
  // Speed, along a slider that is even in doublings: a tenth to four times, 1x a little past the middle.
  {
    const float low = std::log2(kSlowestClipSpeed), high = std::log2(kFastestClipSpeed);
    const float speed = ClipSpeed(clip.speed);
    float along = std::log2(speed);
    const std::string text = speed == 1.0f ? std::string("1x, as the game plays it") : SpeedText(speed);
    if (SliderField("Speed", &along, low, high, text)) {
      changed.speed = SnapClipSpeed(std::exp2(along));
      label = "Change performance's speed";
      slid = true;
    }
    clip_boxes_.speed = field_box_;
  }
  {
    bool reverse = clip.reverse;
    if (ToggleField("Reverse", &reverse)) {
      changed.reverse = reverse;
      label = reverse ? "Reverse performance" : "Play performance forward";
    }
    clip_boxes_.reverse = field_box_;
  }
  // Where in its cue it begins, or the moment a freeze frame holds: along the cue's own length (or
  // ten seconds while that is not known).
  {
    const int most = std::max({cue > 0 ? cue : 600, clip.in, 1});
    float in = static_cast<float>(std::clamp(clip.in, 0, most));
    const std::string text = clip.in <= 0 ? std::string("Its start") : SecondsText(clip.in);
    if (SliderField(clip.hold ? "Frozen at" : "Starts at", &in, 0.0f, static_cast<float>(most), text)) {
      changed.in = std::clamp(static_cast<int>(std::lround(in)), 0, most);
      label = clip.hold ? "Move freeze frame" : "Change where performance starts";
      slid = true;
    }
    clip_boxes_.in = field_box_;
  }
  {
    const ImVec2 row = ImGui::GetCursorScreenPos();
    bool hold = clip.hold;
    if (ToggleField("Freeze frame", &hold)) {
      changed.hold = hold;
      label = hold ? "Freeze performance" : "Unfreeze performance";
    }
    clip_boxes_.hold = field_box_;
    // At the row's end, a moment kept for good: the one the playhead is at, as a pose on the
    // animation browser's shelf, for any actor to hold (actor_menu.cpp). Past the switch's On or
    // Off when the row has room for it; otherwise on a line of its own under the row (on a narrow
    // page it went over the Off: regression, 2026-12-09).
    const ImVec2 after = ImGui::GetCursorScreenPos();
    const char* keep_label = "Keep as a pose";
    const float said_end = field_box_.x + field_box_.w + px(10) +
                           std::max(TextWidth(fonts_.body, "Off"), TextWidth(fonts_.body, "On"));
    const bool beside = row.x + row_width_ - (TextWidth(fonts_.caption, keep_label) + px(12)) >= said_end + px(12);
    const ImVec2 right_top(row.x + row_width_, beside ? field_box_.y + px(1) : after.y - px(4));
    if (CaptionButton("##keep-pose", keep_label, right_top,
                      "Keeps the moment of " + TitleOf(clip.label) +
                          " at the playhead as a pose, to put on any actor from the animation browser or his menu")) {
      OpenKeepPose();
    }
    const ImVec2 button_min = ImGui::GetItemRectMin();
    const ImVec2 button_max = ImGui::GetItemRectMax();
    clip_boxes_.keep_pose = Rect{button_min.x, button_min.y, button_max.x - button_min.x, button_max.y - button_min.y};
    ImGui::SetCursorScreenPos(beside ? after : ImVec2(after.x, button_max.y + px(6)));
  }
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    std::string text;
    if (clip.hold) {
      text = name + " holds this moment for the whole clip.";
    } else if (!GamePlaysClip(clip)) {
      text = name + " is posed at each moment by the director: the game plays a cue only forward at its own speed.";
    }
    if (!text.empty()) {
      Note(fonts_.caption, at.x, at.y, row_width_, text.c_str());
      ImGui::Dummy(ImVec2(row_width_, px(6)));
    }
  }
  // Stored after the rows are drawn, so that none of them is left out for a frame. A slider's drag is
  // one undo step: it ends when the button is let go.
  if (label) {
    if (slid) clip_shaping_ = true;
    StoreClip(item_id, index, changed, label, slid ? kShapeGesture : "");
  }
  if (clip_shaping_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    clip_shaping_ = false;
    doc_->EndGesture();
  }
}

}  // namespace bf6d::ui
