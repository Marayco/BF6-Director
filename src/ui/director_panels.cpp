// The three panels around the picture: the outliner, the properties, the timeline.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/anim_names.h"
#include "core/cast.h"
#include "core/drive_plan.h"
#include "core/motion.h"
#include "core/performance.h"
#include "core/time_control.h"
#include "core/timecode.h"
#include "core/timeline_snap.h"
#include "imgui_internal.h"
#include "ui/director_ui.h"
#include "ui/ui_parts.h"

namespace bf6d::ui {
namespace {

using Page = DirectorUi::Page;

ImVec2 Min(const Rect& r) { return ImVec2(r.x, r.y); }
ImVec2 Max(const Rect& r) { return ImVec2(r.right(), r.bottom()); }

// A name set in the title face. It reads as a heading; its well shows when it is pointed at
// or being typed in, which is what says it can be edited.
bool TitleField(const char* id, std::string* text, ImVec2 pos, float width, float height, float pad, float rounding) {
  const ImVec2 max(pos.x + width, pos.y + height);
  ImDrawList* list = ImGui::GetWindowDrawList();
  const bool active = ImGui::GetActiveID() == ImGui::GetID(id);
  if (active || ImGui::IsMouseHoveringRect(pos, max)) {
    Recessed(list, pos, max, rounding, active ? color::kInsetHover : color::kInset);
  }
  if (active) FocusRim(list, pos, max, rounding);
  ImGui::SetCursorScreenPos(pos);
  PushWellStyle(pad, height);
  ImGui::SetNextItemWidth(width);
  const bool changed = InputString(id, text);
  PopWellStyle();
  return changed;
}

// A strip of mark tape: lit from above like everything else.
void TapeStrip(ImDrawList* list, ImVec2 min, ImVec2 max, ImU32 tape, float rounding) {
  FillV(list, min, max, Shade(tape, 1.12f), Shade(tape, 0.82f), rounding);
}

// A panel body: shaded from the top, with a seam along the side that faces the picture.
void PanelBody(ImDrawList* list, const Rect& panel, bool seam_right) {
  FillV(list, Min(panel), Max(panel), color::kPanelTop, color::kPanelBottom);
  const float seam = Pixel();
  if (seam_right) {
    VLine(list, panel.right() - seam, panel.y, panel.bottom(), color::kSeam);
    VLine(list, panel.right() - seam * 2, panel.y, panel.bottom(), Hex(0xFFFFFF, 9));
  } else {
    VLine(list, panel.x, panel.y, panel.bottom(), color::kSeam);
    VLine(list, panel.x + seam, panel.y, panel.bottom(), Hex(0xFFFFFF, 9));
  }
}

std::string KeyCount(size_t keys) {
  if (keys == 0) return "No keys";
  return keys == 1 ? "1 key" : std::to_string(keys) + " keys";
}

// How the camera comes to a key and leaves it, in the order of KeyEase.
const Choice kEases[] = {
    {0.0f, "Smooth", "Through the key at speed"},
    {1.0f, "Ease", "Slows to rest on the key, and leaves it from rest"},
    {2.0f, "In", "Ease in: slows to rest on the key, leaves it at speed"},
    {3.0f, "Out", "Ease out: comes to the key at speed, leaves it from rest"},
    {4.0f, "Linear", "Straight to the key and straight on, at a steady speed"},
    {5.0f, "Hold", "The view stays on the key until the next one, then cuts to it"},
};
constexpr int kEaseChoices = sizeof(kEases) / sizeof(kEases[0]);
static_assert(kEaseChoices == kKeyEaseCount, "one choice for each ease");

// What a camera does about an actor (core/camera_rig.h), in the order of CameraRig.
const Choice kRigs[] = {
    {0.0f, "Own", "Flies its keys as they are"},
    {1.0f, "Watch", "Its keys place it; its aim keeps the actor framed as each key framed him"},
    {2.0f, "Follow", "Rides with the actor: its keys keep to where he is and the way he faces"},
    {3.0f, "Eyes", "Sees from about where the actor's eyes are, turned with him"},
};
constexpr int kRigChoices = sizeof(kRigs) / sizeof(kRigs[0]);
static_assert(kRigChoices == kCameraRigCount, "one choice for each rig");

const char* EaseLabel(KeyEase ease) {
  const int index = static_cast<int>(ease);
  return index >= 0 && index < kEaseChoices ? kEases[index].label : "";
}

// What each page shows. A row appears only when the host can reach its value; a row that
// `needs` a switch is dimmed while that switch is off.
struct KnobRow {
  Page page;
  const char* section;
  Knob knob;
  const char* label;
  float low;
  float high;
  const char* format;   // null: a switch
  Knob needs;
};

constexpr Knob kNone = Knob::Count;
// A slider whose host reads below its low end shows this instead of a number: the value is
// the level's own and not known to the editor.
constexpr char kLevelsOwn[] = "The level's own";
const KnobRow kRows[] = {
    {Page::Camera, "Lens", Knob::CameraFov, "Field of view", 5.0f, 150.0f, "%.0f\xC2\xB0", kNone},
    {Page::Camera, "Lens", Knob::CameraRoll, "Roll", -180.0f, 180.0f, "%.1f\xC2\xB0", kNone},
    {Page::Camera, "Flight", Knob::FlySpeed, "Fly speed", 0.5f, 50.0f, "%.1f m/s", kNone},
    {Page::Look, "Picture", Knob::LookBrightness, "Brightness", -1.0f, 1.0f, "%+.2f", kNone},
    {Page::Look, "Picture", Knob::LookSharpness, "Sharpness", 0.0f, 3.0f, "%.2f", kNone},
    {Page::Look, "Picture", Knob::LookTone, "Tone", 0, 0, nullptr, kNone},   // a choice: kTones
    {Page::Look, "Picture", Knob::LookFade, "Fade to black", 0.0f, 1.0f, "%.2f", kNone},
    {Page::Look, "Exposure", Knob::LookExposureShift, "Exposure shift", -3.0f, 3.0f, "%+.1f EV", kNone},
    {Page::Look, "Exposure", Knob::LookExposureFixed, "Fixed exposure", 0, 0, nullptr, kNone},
    {Page::Look, "Exposure", Knob::LookExposure, "Exposure", -6.0f, 6.0f, "%+.1f EV", Knob::LookExposureFixed},
    {Page::Look, "Depth of field", Knob::LookDof, "Depth of field", 0, 0, nullptr, kNone},
    {Page::Look, "Depth of field", Knob::LookDofFocus, "Focus distance", 0.1f, 200.0f, "%.1f m", Knob::LookDof},
    {Page::Look, "Depth of field", Knob::LookDofBlur, "Blur", 0.0f, 2.0f, "%.2f", Knob::LookDof},
    {Page::Look, "Lens effects", Knob::LookBloom, "Bloom", 0, 0, nullptr, kNone},
    {Page::Look, "Lens effects", Knob::LookBloomAmount, "Bloom amount", 0.0f, 1.5f, "%.2f", Knob::LookBloom},
    {Page::Look, "Lens effects", Knob::LookVignette, "Vignette", 0, 0, nullptr, kNone},
    {Page::Look, "Lens effects", Knob::LookVignetteAmount, "Vignette amount", 0.0f, 2.0f, "%.2f", Knob::LookVignette},
    {Page::Look, "Lens effects", Knob::LookGrain, "Film grain", 0, 0, nullptr, kNone},
    {Page::Look, "Lens effects", Knob::LookGrainAmount, "Grain amount", 0.0f, 12.0f, "%.1f", Knob::LookGrain},
    {Page::Look, "Lens effects", Knob::LookGrainSize, "Grain size", 0.5f, 8.0f, "%.1f\xC3\x97", Knob::LookGrain},
    {Page::Look, "Lens effects", Knob::LookGrainSaturation, "Grain saturation", 0.0f, 100.0f, "%.0f%%", Knob::LookGrain},
    {Page::Look, "Lens effects", Knob::LookGrainHue, "Grain colour", 0.0f, 360.0f, "%.0f\xC2\xB0", Knob::LookGrain},
    {Page::Look, "Lens effects", Knob::LookGrainMoving, "Moving grain", 0, 0, nullptr, Knob::LookGrain},
    {Page::Look, "Lens effects", Knob::LookGrainSoft, "Soft grain", 0, 0, nullptr, Knob::LookGrain},
    {Page::Look, "Lens effects", Knob::LookLens, "Lens distortion", 0, 0, nullptr, kNone},
    {Page::Look, "Light", Knob::LookOcclusion, "Ambient occlusion", 0, 0, nullptr, kNone},
    {Page::Look, "Light", Knob::LookReflections, "Reflections", 0, 0, nullptr, kNone},
    {Page::World, "Time", Knob::WorldFrozen, "Frozen", 0, 0, nullptr, kNone},
    {Page::World, "Time", Knob::WorldSpeed, "Speed", 0.0f, 2.0f, "%.2f\xC3\x97", kNone},
    {Page::World, "Light", Knob::WorldNight, "Night", 0, 0, nullptr, kNone},
    {Page::World, "Light", Knob::WorldSun, "Sun", 0, 0, nullptr, kNone},
    {Page::World, "Interface", Knob::WorldInterface, "Game interface", 0, 0, nullptr, kNone},
    {Page::World, "Scene", Knob::WorldCanvas, "Blank canvas", 0, 0, nullptr, kNone},
    {Page::World, "Scene", Knob::WorldGround, "Ground", 0, 0, nullptr, kNone},
    {Page::World, "Scene", Knob::WorldSky, "Sky", 0, 0, nullptr, kNone},
    {Page::World, "Scene", Knob::WorldParticles, "Particles", 0, 0, nullptr, kNone},
    {Page::World, "Scene", Knob::WorldOwnSoldier, "Your soldier", 0, 0, nullptr, kNone},
    {Page::World, "Scene", Knob::WorldSoldiers, "Level soldiers", 0, 0, nullptr, kNone},
};
constexpr size_t kRowCount = sizeof(kRows) / sizeof(kRows[0]);

// The tone curves, by the game's own numbers for them (Render.DisplayMappingVersion). On the
// running game's frames (2026-12-06): 3, ACES as first published, gave more contrast and
// colour; 0, the engine's first hue-preserving curve, a flatter and brighter picture; 1, 2,
// 5 and 6 came out like one of these or like the game's own, 4.
const Choice kTones[] = {
    {4.0f, "Game", "The game's own tone curve"},
    {3.0f, "Filmic", "More contrast and colour, like a film print"},
    {0.0f, "Flat", "Less contrast: brighter shadows, softer highlights"},
};

// The look's knobs a preset sets. Depth of field belongs to the shot, not to the look, and
// is left as it is.
const Knob kLookKnobs[] = {
    Knob::LookBrightness, Knob::LookSharpness,   Knob::LookTone,           Knob::LookFade,
    Knob::LookExposureShift, Knob::LookExposureFixed, Knob::LookExposure, Knob::LookBloom,
    Knob::LookBloomAmount, Knob::LookVignette,   Knob::LookVignetteAmount, Knob::LookGrain,
    Knob::LookGrainAmount, Knob::LookGrainSize,  Knob::LookGrainSaturation, Knob::LookGrainHue,
    Knob::LookGrainMoving, Knob::LookGrainSoft,  Knob::LookLens,           Knob::LookOcclusion,
    Knob::LookReflections,
};

struct PresetValue {
  Knob knob;
  float value;
};
// Chosen on the frames of the running game (2026-12-06). The level's own bloom measured as an
// amount of about 0.22, its vignette as exactly 1, its sharpening as 1.
const PresetValue kNatural[] = {
    {Knob::LookVignette, 0.0f}, {Knob::LookGrain, 0.0f},  {Knob::LookBloomAmount, 0.12f},
    {Knob::LookSharpness, 0.5f}, {Knob::LookLens, 0.0f},
};
const PresetValue kFilm[] = {
    {Knob::LookVignetteAmount, 0.6f}, {Knob::LookBloomAmount, 0.3f}, {Knob::LookSharpness, 0.3f},
    {Knob::LookTone, 3.0f},
};

std::string Distance(float metres) {
  if (metres < 0) return {};
  return metres < 10.0f ? Format("%.1f m", metres) : Format("%.0f m", metres);
}

}  // namespace

namespace {

// How long a cue plays: "1.6 s", or "loops 3.2 s" for one that starts over; nothing when not known.
std::string CueLength(const StageCue& cue) {
  if (!(cue.seconds > 0)) return cue.loops ? std::string("loops") : std::string();
  return (cue.loops ? "loops " : "") + Format("%.1f s", cue.seconds);
}

bool SameClips(const std::vector<Clip>& a, const std::vector<Clip>& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i].start != b[i].start || a[i].length != b[i].length || a[i].label != b[i].label ||
        a[i].speed != b[i].speed || a[i].reverse != b[i].reverse || a[i].in != b[i].in || a[i].hold != b[i].hold) {
      return false;
    }
  }
  return true;
}

}  // namespace

// --- left: the outliner ----------------------------------------------------------------------

bool DirectorUi::SectionHeader(const char* title, bool with_add, const char* add_tip) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float width = ImGui::GetContentRegionAvail().x;
  const float height = px(34);
  ImDrawList* list = ImGui::GetWindowDrawList();
  DrawTextFit(list, fonts_.caption, ImVec2(at.x + px(14), at.y + px(13)), width - px(52), color::kTextFaint, title);
  bool clicked = false;
  if (with_add) {
    clicked = IconButton(title, Icon::Plus, ImVec2(at.x + width - px(34), at.y + px(6)), px(24), add_tip, {});
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + height));
  ImGui::Dummy(ImVec2(width, 0));
  return clicked;
}

void DirectorUi::DrawOutliner() {
  const Rect& panel = layout_.left;
  if (panel.w <= 0 || panel.h <= 0) return;
  PanelBody(ImGui::GetWindowDrawList(), panel, true);

  ImGui::SetCursorScreenPos(Min(panel));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
  ImGui::BeginChild("##outliner", ImVec2(panel.w - Pixel(), panel.h), false);   // clear of the seam
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float width = ImGui::GetContentRegionAvail().x;
  const int fps = std::max(1, doc_->film().fps);
  const Item* in_use = Camera();

  // Cameras.
  if (SectionHeader("Cameras", true, "Add a camera")) RunAction("add-camera");
  int cameras = 0;
  for (const Item& item : doc_->shot().items) cameras += item.kind == ItemKind::Camera ? 1 : 0;
  int remove = 0;
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Camera) continue;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = px(42);
    ImGui::PushID(item.id);
    if (ImGui::InvisibleButton("##camera", ImVec2(width, height))) {
      doc_->Select(item.id);
      page_ = Page::Camera;
    }
    ImGui::SetItemAllowOverlap();
    const bool hovered = ImGui::IsMouseHoveringRect(at, ImVec2(at.x + width, at.y + height));
    const bool current = in_use && item.id == in_use->id;
    RowPlate(list, ImVec2(at.x + px(6), at.y + px(1)), ImVec2(at.x + width - px(6), at.y + height - px(1)), current, hovered);
    TapeStrip(list, ImVec2(at.x + px(14), at.y + px(10)), ImVec2(at.x + px(19), at.y + height - px(10)), Tape(item.tape),
              px(1.5f));
    DrawIcon(list, Icon::Camera, ImVec2(at.x + px(36), at.y + height * 0.5f), px(17), current ? color::kText : color::kTextDim);
    const float text_x = at.x + px(54);
    // A camera that watches, rides or sees through the eyes of an actor says whom, and a small mark
    // at the row's end says it works with someone (core/camera_rig.h).
    const Item* subject = RigSubject(doc_->shot(), item);
    const bool marked = subject && !(hovered && cameras > 1);
    const float room = width - (text_x - at.x) - (hovered && cameras > 1 ? px(40) : marked ? px(34) : px(12));
    DrawTextFit(list, fonts_.body, ImVec2(text_x, at.y + px(5)), room, current ? color::kText : Hex(0xD0D0D0), item.name);
    std::string caption = KeyCount(item.keys.size());
    if (subject) caption += " \xC2\xB7 " + RigCaption(item.rig, subject->name);
    DrawTextFit(list, fonts_.caption, ImVec2(text_x, at.y + px(6) + fonts_.body->FontSize + px(1)), room, color::kTextFaint,
                caption);
    if (marked) {
      DrawIcon(list, item.rig == CameraRig::Follow ? Icon::Actor : Icon::Eye,
               ImVec2(at.x + width - px(22), at.y + height * 0.5f), px(14), current ? color::kTextDim : color::kTextFaint);
    }
    if (hovered && cameras > 1) {
      if (IconButton("remove", Icon::Close, ImVec2(at.x + width - px(36), at.y + std::round((height - px(24)) * 0.5f)), px(24),
                     "Remove " + item.name, {})) {
        remove = item.id;
      }
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + height));
    ImGui::Dummy(ImVec2(width, 0));
  }
  if (remove) RemoveCamera(remove);

  // The keys of the camera in use.
  ImGui::Dummy(ImVec2(width, px(8)));
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    EtchH(list, at.x + px(14), at.x + width - px(14), at.y);
  }
  in_use = Camera();
  if (in_use) DrawKeyList(list, width, fps, *in_use);   // removes a key only once its list is drawn
  DrawActorList(list, width);
  DrawLightList(list, width);   // lights_ui.cpp
  DrawVehicleList(list, width);   // vehicles_ui.cpp
  ImGui::Dummy(ImVec2(width, px(12)));
  ImGui::EndChild();
  ImGui::PopStyleVar();
}

// A section's header that folds the list under it away: an arrow that turns, the title and, while
// folded, how much is in the list.
bool DirectorUi::FoldHeader(const char* title, bool* open, const std::string& folded_note, bool with_add,
                            const char* add_tip) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float width = ImGui::GetContentRegionAvail().x;
  const float height = px(34);
  ImDrawList* list = ImGui::GetWindowDrawList();
  // The whole header folds, but for its +.
  const ImVec2 fold_min(at.x + px(6), at.y + px(6));
  const ImVec2 fold_max(at.x + width - (with_add ? px(40) : px(6)), at.y + px(30));
  ImGui::PushID(title);
  ImGui::SetCursorScreenPos(fold_min);
  if (ImGui::InvisibleButton("##fold", ImVec2(std::max(1.0f, fold_max.x - fold_min.x), fold_max.y - fold_min.y))) *open = !*open;
  const bool hovered = ImGui::IsItemHovered();
  const float turned = Eased(ImGui::GetItemID(), *open ? 1.0f : 0.0f, 0.12f);
  ImGui::PopID();
  if (hovered) {
    list->AddRectFilled(fold_min, fold_max, color::kRaised, px(5));
    Tooltip(*open ? "Fold this list away" : "Show this list", {});
  }
  // The arrow: to the right while folded, down while open.
  const ImVec2 centre(at.x + px(18), at.y + px(13) + std::round(fonts_.caption->FontSize * 0.5f));
  const float reach = px(3.5f);
  const float angle = turned * 1.5707963f;
  const float cs = std::cos(angle);
  const float sn = std::sin(angle);
  const auto turn = [&](float x, float y) { return ImVec2(centre.x + x * cs - y * sn, centre.y + x * sn + y * cs); };
  const ImVec2 arrow[3] = {turn(-reach * 0.5f, -reach), turn(reach * 0.7f, 0), turn(-reach * 0.5f, reach)};
  list->AddPolyline(arrow, 3, hovered ? color::kText : color::kTextFaint, 0, std::max(1.0f, px(1.4f)));
  const float text_x = at.x + px(28);
  float room = fold_max.x - px(8) - text_x;
  if (!*open && !folded_note.empty()) {
    const float note_width = TextWidth(fonts_.caption, folded_note);
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(fold_max.x - px(8) - note_width, at.y + px(13)),
                  color::kTextFaint, folded_note.c_str());
    room -= note_width + px(8);
  }
  DrawTextFit(list, fonts_.caption, ImVec2(text_x, at.y + px(13)), room, hovered ? color::kTextDim : color::kTextFaint, title);
  bool clicked = false;
  if (with_add) clicked = IconButton(title, Icon::Plus, ImVec2(at.x + width - px(34), at.y + px(6)), px(24), add_tip, {});
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + height));
  ImGui::Dummy(ImVec2(width, 0));
  return clicked;
}

// Plain clicks seek on release. Sweeps and modified clicks only change the selection.
void DirectorUi::DrawKeyList(ImDrawList* list, float width, int fps, const Item& camera) {
  const std::string heading = "Keys of " + camera.name;
  FoldHeader(heading.c_str(), &keys_open_, KeyCount(camera.keys.size()), false, nullptr);
  if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseReleased(ImGuiMouseButton_Left)) key_sweep_ = -1;
  if (!keys_open_) return;
  const ImGuiIO& io = ImGui::GetIO();
  int remove_key = -1;
  int go_to = -1;
  for (size_t i = 0; i < camera.keys.size(); ++i) {
    const int frame = camera.keys[i];
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = px(30);
    ImGui::PushID(frame);
    ImGui::InvisibleButton("##key", ImVec2(width, height));
    ImGui::SetItemAllowOverlap();
    const bool hovered = ImGui::IsMouseHoveringRect(at, ImVec2(at.x + width, at.y + height));
    // The row's own button, which removes: a press on it is not a pick.
    const ImVec2 remove_min(at.x + width - px(34), at.y + std::round((height - px(22)) * 0.5f));
    const bool on_remove = key_sweep_ < 0 && ImGui::IsMouseHoveringRect(remove_min, ImVec2(remove_min.x + px(22), remove_min.y + px(22)));
    if (ImGui::IsItemActivated() && !on_remove) {
      const bool was_picked = Picked(key_picks_, camera.id, frame);
      sweep_beside_ = io.KeyCtrl && key_picks_.item == camera.id ? key_picks_.frames : std::vector<int>();
      PickKey(camera.id, camera.keys, frame, io.KeyCtrl, io.KeyShift);
      // A sweep starts here, unless the press let a key go or picked a run already.
      key_sweep_ = (io.KeyCtrl && was_picked) || io.KeyShift ? -1 : frame;
      key_seek_ = !io.KeyCtrl && !io.KeyShift;
      key_sweep_left_ = false;
    }
    if (ImGui::IsItemDeactivated() && hovered && key_sweep_ == frame && !key_sweep_left_ &&
        key_seek_ && !io.KeyCtrl && !io.KeyShift && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) go_to = frame;
    if (key_sweep_ >= 0 && hovered && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      if (frame != key_sweep_) key_sweep_left_ = true;
      if (key_sweep_left_) {
        SweepKeys(&key_picks_, camera.id, camera.keys, key_sweep_, frame, sweep_beside_);
        PickedAKey();
      }
    }
    const bool here = frame == doc_->playhead();
    const bool picked = Picked(key_picks_, camera.id, frame);
    RowPlate(list, ImVec2(at.x + px(6), at.y + px(1)), ImVec2(at.x + width - px(6), at.y + height - px(1)), picked, hovered);
    if (here) {
      // Where the playhead is: a bar in the accent colour.
      list->AddRectFilled(ImVec2(at.x + px(6), at.y + px(8)), ImVec2(at.x + px(9), at.y + height - px(8)), color::Accent(),
                          px(1.5f));
    }
    KeyDiamond(list, ImVec2(at.x + px(24), at.y + height * 0.5f), px(5), Tape(camera.tape));
    const std::string number = std::to_string(i + 1);
    list->AddText(fonts_.caption, fonts_.caption->FontSize,
                  ImVec2(at.x + px(36), at.y + std::round((height - fonts_.caption->FontSize) * 0.5f)), color::kTextFaint,
                  number.c_str());
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(at.x + px(54), at.y + std::round((height - fonts_.body->FontSize) * 0.5f)),
                  here || picked ? color::kText : Hex(0xD0D0D0), FormatTimecode(frame, fps).c_str());
    if (hovered && key_sweep_ < 0) {
      const bool with_others = picked && key_picks_.frames.size() > 1;
      if (IconButton("remove", Icon::Close, remove_min, px(22), with_others ? "Remove the picked keys" : "Remove this key", "Del")) {
        remove_key = frame;
      }
      if (!ImGui::IsItemHovered()) {
        Tooltip("Click to go to this key. Ctrl or Shift picks more, or drag over the list.", {});
      }
    } else if (i < camera.views.size()) {
      // How it is come to and left when that is not at speed, else its lens.
      const KeyEase ease = camera.views[i].ease;
      const std::string tag = ease == KeyEase::Smooth ? Format("%.0f\xC2\xB0", camera.views[i].fov) : std::string(EaseLabel(ease));
      list->AddText(fonts_.caption, fonts_.caption->FontSize,
                    ImVec2(at.x + width - px(16) - TextWidth(fonts_.caption, tag),
                           at.y + std::round((height - fonts_.caption->FontSize) * 0.5f)),
                    ease == KeyEase::Smooth ? color::kTextFaint : color::kTextDim, tag.c_str());
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + height));
    ImGui::Dummy(ImVec2(width, 0));
  }
  if (camera.keys.empty()) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    Note(fonts_.caption, at.x + px(14), at.y + px(2), width - px(28),
         "No keys yet. Fly with the right mouse button held and click the middle button to key the view. K keys "
         "it too.");
    ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y));
  }
  // Last: `camera` lies in the document, which removing a key changes.
  if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) key_sweep_ = -1;
  if (go_to >= 0) {
    StopPlayback();
    doc_->SetPlayhead(go_to);
  }
  if (remove_key >= 0) {
    if (Picked(key_picks_, camera.id, remove_key) && key_picks_.frames.size() > 1) {
      RemovePickedKeys();
    } else if (doc_->RemoveKey(camera.id, remove_key)) {
      Notify("Key removed. Ctrl+Z brings it back.", 1);
    }
  }
}

// The film's actors: each one a soldier of the level the director took into the film with +.
// A click shows one on the actor page; a double click also brings the camera to it.
void DirectorUi::DrawActorList(ImDrawList* list, float width) {
  ImGui::Dummy(ImVec2(width, px(8)));
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    EtchH(list, at.x + px(14), at.x + width - px(14), at.y);
  }
  int actors = 0;
  for (const Item& item : doc_->shot().items) actors += item.kind == ItemKind::Actor ? 1 : 0;
  const std::string count = actors == 0 ? "None" : actors == 1 ? "1 actor" : std::to_string(actors) + " actors";
  if (FoldHeader("Actors", &actors_open_, count, true,
                 makes_soldiers_ ? "Add an actor: select your actor, then click the ground to place it"
                                 : "Add the soldier in the middle of the picture")) {
    actors_open_ = true;   // the one added is to be seen
    RunAction("add-actor");
  }
  if (!actors_open_) return;
  int remove = 0;
  uint64_t framed_soldier = 0;
  std::string framed_name;
  bool any = false;
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Actor) continue;
    any = true;
    const ActorInfo* info = ActorInfoOf(item.id);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = px(42);
    ImGui::PushID(item.id);
    if (ImGui::InvisibleButton("##actor", ImVec2(width, height))) PickActor(item.id, ImGui::GetIO().KeyCtrl);
    ImGui::SetItemAllowOverlap();
    NoteBox("outliner:" + std::to_string(item.id));
    const bool framed = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    // A right click opens his menu (actor_menu.cpp), as on him in the picture.
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) OpenActorMenu(item.id, ImGui::GetIO().MousePos);
    const bool hovered = ImGui::IsMouseHoveringRect(at, ImVec2(at.x + width, at.y + height));
    const bool current = picks_.count(item.id) > 0;
    RowPlate(list, ImVec2(at.x + px(6), at.y + px(1)), ImVec2(at.x + width - px(6), at.y + height - px(1)), current, hovered);
    TapeStrip(list, ImVec2(at.x + px(14), at.y + px(10)), ImVec2(at.x + px(19), at.y + height - px(10)), Tape(item.tape),
              px(1.5f));
    // An actor that is not in the picture (hidden, or with no soldier here) is listed faintly.
    const bool drawn = info && info->visible && !item.hidden;
    const ImU32 icon_colour = current ? color::kText : color::kTextDim;
    DrawIcon(list, Icon::Actor, ImVec2(at.x + px(36), at.y + height * 0.5f), px(17),
             drawn ? icon_colour : WithAlpha(icon_colour, 90));
    const std::string distance = info && !hovered ? Distance(info->distance) : std::string();
    const float distance_width = distance.empty() ? 0.0f : TextWidth(fonts_.caption, distance) + px(8);
    const float text_x = at.x + px(54);
    const float room = width - (text_x - at.x) - (hovered ? px(40) : px(14)) - distance_width;
    const ImU32 name_colour = !drawn ? color::kTextFaint : current ? color::kText : Hex(0xD0D0D0);
    DrawTextFit(list, fonts_.body, ImVec2(text_x, at.y + px(5)), room, name_colour, item.name);
    std::string caption = info ? info->name : std::string("No soldier here");
    if (info && info->made) caption += ", new";
    if (info && item.hidden) caption += ", hidden";
    DrawTextFit(list, fonts_.caption, ImVec2(text_x, at.y + px(6) + fonts_.body->FontSize + px(1)), room,
                color::kTextFaint, caption);
    if (!distance.empty()) {
      list->AddText(fonts_.caption, fonts_.caption->FontSize,
                    ImVec2(at.x + width - px(14) - TextWidth(fonts_.caption, distance),
                           at.y + std::round((height - fonts_.caption->FontSize) * 0.5f)),
                    color::kTextFaint, distance.c_str());
    }
    if (hovered) {
      if (IconButton("remove", Icon::Close, ImVec2(at.x + width - px(36), at.y + std::round((height - px(24)) * 0.5f)), px(24),
                     "Remove " + item.name + " from the film", {})) {
        remove = item.id;
      }
      if (!ImGui::IsItemHovered() && info) {
        Tooltip(item.name + ": click to pick it, Ctrl+click to pick more, double-click to bring the camera to it, "
                            "right-click for his menu",
                {});
      }
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + height));
    ImGui::Dummy(ImVec2(width, 0));
    if (framed && info) {
      framed_soldier = info->id;
      framed_name = item.name;
    }
  }
  if (!any) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    Note(fonts_.caption, at.x + px(14), at.y + px(2), width - px(28),
         makes_soldiers_ ? "No actors yet. Click +, select your actor, then click the ground in the picture."
                         : "No actors yet. Turn the camera to a soldier and click + to take it into the film.");
    ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y));
  }
  // Last: both change what the rows were drawn from.
  if (framed_soldier && !host_->FrameActor(framed_soldier)) {
    Notify("The camera cannot be brought to " + framed_name + " now.", 2);
  }
  if (remove) RemoveActor(remove);
}

// --- right: properties -----------------------------------------------------------------------

float DirectorUi::PageStrip(ImVec2 pos, float width) {
  struct Tab {
    Page page;
    const char* label;
  };
  static const Tab tabs[] = {{Page::Camera, "Camera"}, {Page::Look, "Look"},   {Page::World, "World"},
                             {Page::Light, "Light"},   {Page::Actor, "Actor"}, {Page::Vehicle, "Vehicle"}};
  constexpr int kTabs = static_cast<int>(sizeof(tabs) / sizeof(tabs[0]));
  const float height = px(32);
  // Words only, the page shown in amber. Each tab is as wide as its word needs with room either
  // side inside its box, and the strip's width is shared out so the tabs are even when it is wide;
  // narrower, every tab shrinks alike (TabCells, core/ui_layout.h). No word touches the edge of the
  // box around it.
  float words[kTabs] = {};
  for (int i = 0; i < kTabs; ++i) words[i] = TextWidth(fonts_.body, tabs[i].label);
  const std::vector<float> cells = TabCells(words, kTabs, width, px(kCellRoomMost), px(kCellRoomLeast));
  ImDrawList* list = ImGui::GetWindowDrawList();
  Recessed(list, pos, ImVec2(pos.x + width, pos.y + height), px(7), color::kInset);
  // The face of the page shown sits this far inside its cell: the box's inset and its seam.
  const float inset = px(2) + Pixel();
  // The buttons first, so that a click moves the raised face from this frame on.
  float lefts[kTabs] = {};
  float hover[kTabs] = {};
  float x0 = pos.x;
  for (int i = 0; i < kTabs; ++i) {
    lefts[i] = x0;
    const float cell = cells[static_cast<size_t>(i)];
    x0 += cell;
    ImGui::SetCursorScreenPos(ImVec2(lefts[i], pos.y));
    ImGui::PushID(i);
    if (ImGui::InvisibleButton("##page", ImVec2(std::max(1.0f, cell), height))) page_ = tabs[i].page;
    hover[i] = Eased(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.0f : 0.0f, 0.1f);
    ImGui::PopID();
  }
  int current = 0;
  for (int i = 0; i < kTabs; ++i) {
    if (tabs[i].page == page_) current = i;
  }
  // The raised face slides from the page left to the page chosen, and the amber of the word goes
  // with it.
  const float at = Eased(ImGui::GetID("##page-face"), static_cast<float>(current), 0.16f);
  const int from = std::max(0, std::min(kTabs - 1, static_cast<int>(std::floor(at))));
  const int to = std::min(kTabs - 1, from + 1);
  const float part = std::max(0.0f, std::min(1.0f, at - static_cast<float>(from)));
  const float face_left = lefts[from] + (lefts[to] - lefts[from]) * part;
  const float face_right = lefts[from] + cells[static_cast<size_t>(from)] +
                           (lefts[to] + cells[static_cast<size_t>(to)] - lefts[from] - cells[static_cast<size_t>(from)]) * part;
  const ImVec2 thumb_min(std::round(face_left + px(2)), pos.y + px(2));
  const ImVec2 thumb_max(std::round(face_right - px(2)), pos.y + height - px(2));
  SoftShadow(list, thumb_min, thumb_max, px(5), px(3), 130);
  Raised(list, thumb_min, thumb_max, px(5), Hex(0x505050), Hex(0x3E3E3E));
  for (int i = 0; i < kTabs; ++i) {
    const float cell = cells[static_cast<size_t>(i)];
    const float lit = std::max(0.0f, 1.0f - std::fabs(at - static_cast<float>(i)));
    const ImU32 colour = Blend(Blend(color::kTextDim, color::kText, hover[i]), color::Accent(), lit);
    // Centred in its cell. A strip narrower than its words cuts them short rather than letting
    // them out of the box.
    const float room = std::max(0.0f, cell - inset * 2);
    const float shown = std::min(words[i], room);
    DrawTextFit(list, fonts_.body,
                ImVec2(std::round(lefts[i] + (cell - shown) * 0.5f), pos.y + std::round((height - fonts_.body->FontSize) * 0.5f)),
                room, colour, tabs[i].label);
  }
  return height;
}

// A section of a page: a groove, its title, and a reset that puts the game's own values back.
bool DirectorUi::Section(const char* title, bool with_reset) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  ImDrawList* list = ImGui::GetWindowDrawList();
  EtchH(list, at.x, at.x + row_width_, at.y + px(10));
  list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(at.x, at.y + px(20)), color::kTextFaint, title);
  bool clicked = false;
  if (with_reset) {
    const char* label = "Reset";
    const float width = TextWidth(fonts_.caption, label) + px(12);
    const ImVec2 min(at.x + row_width_ - width, at.y + px(16));
    ImGui::SetCursorScreenPos(min);
    ImGui::PushID(title);
    clicked = ImGui::InvisibleButton("##reset", ImVec2(width, fonts_.caption->FontSize + px(8)));
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    if (hovered) list->AddRectFilled(min, ImVec2(min.x + width, min.y + fonts_.caption->FontSize + px(8)), color::kRaised, px(4));
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(min.x + px(6), min.y + px(4)),
                  hovered ? color::kText : color::kTextFaint, label);
    if (hovered) Tooltip(std::string("Put the game's own ") + title + " back", {});
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(44)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  return clicked;
}

// A section that folds away to its title: a click on its title row folds or unfolds it. `aside` is
// said faintly at the row's right end. True when clicked; `*at` is the title row.
bool DirectorUi::FoldSection(const char* title, bool open, const std::string& aside, Rect* at_out) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  ImDrawList* list = ImGui::GetWindowDrawList();
  EtchH(list, at.x, at.x + row_width_, at.y + px(10));
  const float height = fonts_.caption->FontSize + px(12);
  const ImVec2 min(at.x, at.y + px(14));
  ImGui::SetCursorScreenPos(min);
  ImGui::PushID(title);
  const bool clicked = ImGui::InvisibleButton("##fold", ImVec2(row_width_, height));
  const bool hovered = ImGui::IsItemHovered();
  ImGui::PopID();
  if (at_out) *at_out = Rect{min.x, min.y, row_width_, height};
  const ImU32 ink = hovered ? color::kText : color::kTextFaint;
  // A small triangle: pointing right while folded, down while open.
  const float s = px(4);
  const ImVec2 c(min.x + s, min.y + px(6) + fonts_.caption->FontSize * 0.5f);
  if (open) {
    list->AddTriangleFilled(ImVec2(c.x - s, c.y - s * 0.6f), ImVec2(c.x + s, c.y - s * 0.6f), ImVec2(c.x, c.y + s * 0.7f), ink);
  } else {
    list->AddTriangleFilled(ImVec2(c.x - s * 0.6f, c.y - s), ImVec2(c.x - s * 0.6f, c.y + s), ImVec2(c.x + s * 0.7f, c.y), ink);
  }
  list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(min.x + s * 2 + px(6), min.y + px(6)), ink, title);
  if (!aside.empty()) {
    list->AddText(fonts_.caption, fonts_.caption->FontSize,
                  ImVec2(min.x + row_width_ - TextWidth(fonts_.caption, aside), min.y + px(6)), color::kTextFaint, aside.c_str());
  }
  if (hovered) Tooltip(open ? std::string("Fold ") + title + " away" : std::string("Show ") + title, {});
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(44)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  return clicked;
}

// Draws the label and leaves the cursor at the control, with the control's width set.
void DirectorUi::RowLabel(const char* label) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float label_width = std::round(row_width_ * label_share_);
  DrawTextFit(ImGui::GetWindowDrawList(), fonts_.body,
              ImVec2(at.x + label_indent_, at.y + std::round((px(28) - fonts_.body->FontSize) * 0.5f)),
              label_width - px(8) - label_indent_, color::kTextDim, label);
  ImGui::SetCursorScreenPos(ImVec2(at.x + label_width, at.y));
  ImGui::SetNextItemWidth(row_width_ - label_width);
}

bool DirectorUi::SliderField(const char* label, float* value, float low, float high, const std::string& text) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  RowLabel(label);
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const float width = row_width_ - (box_min.x - at.x);
  const ImVec2 box_max(box_min.x + width, box_min.y + px(28));
  ImGui::PushID(label);
  ImGui::InvisibleButton("##slider", ImVec2(width, px(28)));
  field_box_ = Rect{box_min.x, box_min.y, width, px(28)};
  const bool active = ImGui::IsItemActive();
  const bool hovered = ImGui::IsItemHovered();
  bool changed = false;
  if (active) {
    const float t = std::max(0.0f, std::min(1.0f, (ImGui::GetIO().MousePos.x - box_min.x) / std::max(1.0f, width)));
    const float next = low + (high - low) * t;
    if (next != *value) {
      *value = next;
      changed = true;
    }
  }
  ImGui::PopID();
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float t = std::max(0.0f, std::min(1.0f, (*value - low) / (high - low)));
  // The value is read as text. How far along its range it is shows as a lit line in a groove
  // along the bottom of the well, where it can never run through the digits.
  Recessed(list, box_min, box_max, px(5), hovered || active ? color::kInsetHover : color::kInset);
  const float inset = px(6);
  const float groove_y = box_max.y - px(6);
  const float groove_h = std::max(2.0f, px(2));
  const ImVec2 groove_min(box_min.x + inset, groove_y);
  const ImVec2 groove_max(box_max.x - inset, groove_y + groove_h);
  list->AddRectFilled(groove_min, groove_max, color::kSeam, groove_h * 0.5f);
  if (t > 0) {
    const ImVec2 lit_max(groove_min.x + std::max(groove_h, (groove_max.x - groove_min.x) * t), groove_max.y);
    const ImU32 lit = active ? color::Accent() : hovered ? color::kText : color::kTextDim;
    if (active) Glow(list, groove_min, lit_max, groove_h * 0.5f, px(4), color::Accent(), 60);
    list->AddRectFilled(groove_min, lit_max, lit, groove_h * 0.5f);
  }
  list->AddText(fonts_.body, fonts_.body->FontSize,
                ImVec2(box_min.x + px(8), box_min.y + std::round((px(28) - px(6) - fonts_.body->FontSize) * 0.5f)), color::kText,
                text.c_str());
  if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  return changed;
}

bool DirectorUi::ToggleField(const char* label, bool* value) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  RowLabel(label);
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  ImGui::PushID(label);
  const float width = px(40);
  const float height = px(22);
  const ImVec2 sw_min(box_min.x, box_min.y + px(3));
  const ImVec2 sw_max(sw_min.x + width, sw_min.y + height);
  ImGui::SetCursorScreenPos(sw_min);
  const bool clicked = ImGui::InvisibleButton("##toggle", ImVec2(width, height));
  field_box_ = Rect{sw_min.x, sw_min.y, width, height};
  const bool hovered = ImGui::IsItemHovered();
  if (clicked) *value = !*value;
  // The knob slides across and the slot lights as it goes.
  const float on = Eased(ImGui::GetItemID(), *value ? 1.0f : 0.0f, 0.14f);
  ImGui::PopID();
  ImDrawList* list = ImGui::GetWindowDrawList();
  // A slot with a knob in it. On, the slot is lit.
  if (on > 0.004f) Glow(list, sw_min, sw_max, height * 0.5f, px(5), color::Accent(), static_cast<uint32_t>(45.0f * on));
  Recessed(list, sw_min, sw_max, height * 0.5f, Blend(color::kInset, Shade(color::Accent(), 0.78f), on));
  const float radius = height * 0.5f - px(3);
  const ImVec2 knob(sw_min.x + height * 0.5f + (sw_max.x - sw_min.x - height) * on, sw_min.y + height * 0.5f);
  list->AddCircleFilled(ImVec2(knob.x, knob.y + px(1)), radius + Pixel(), Hex(0x000000, 130), 24);
  list->AddCircleFilled(knob, radius, Blend(hovered ? Hex(0xC4C4C4) : Hex(0xA6A6A6), Hex(0xF4F4F4), on), 24);
  list->AddCircleFilled(ImVec2(knob.x, knob.y - radius * 0.35f), radius * 0.45f,
                        Hex(0xFFFFFF, static_cast<uint32_t>(40.0f + 30.0f * on)), 16);
  list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(sw_max.x + px(10), box_min.y + std::round((px(28) - fonts_.body->FontSize) * 0.5f)),
                color::kTextDim, *value ? "On" : "Off");
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  return clicked;
}

// A row of buttons set in one well, the chosen one raised and lit. Each is as wide as its word
// needs with room either side inside its box, as the page tabs are (TabCells,
// core/ui_layout.h). When even the least room does not fit beside the label, the well takes a
// line of its own under it.
int DirectorUi::ChoiceField(const char* label, const Choice* choices, int count, float value, Rect* well) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float height = px(28);
  std::vector<float> words(static_cast<size_t>(std::max(0, count)));
  for (size_t i = 0; i < words.size(); ++i) words[i] = TextWidth(fonts_.body, choices[i].label);
  RowLabel(label);
  ImVec2 box_min = ImGui::GetCursorScreenPos();
  float width = row_width_ - (box_min.x - at.x);
  float below = 0;   // how much lower the row ends with the well on a line of its own
  if (count > 0 && CellsNeed(words.data(), count, px(kCellRoomLeast)) > width) {
    box_min = ImVec2(at.x, at.y + height + px(4));
    width = row_width_;
    below = height + px(4);
  }
  ImDrawList* list = ImGui::GetWindowDrawList();
  Recessed(list, box_min, ImVec2(box_min.x + width, box_min.y + height), px(5), color::kInset);
  if (well) *well = Rect{box_min.x, box_min.y, width, height};
  const std::vector<float> cells = TabCells(words.data(), count, width, px(kCellRoomMost), px(kCellRoomLeast));
  // The face of the chosen one sits this far inside its cell: the box's inset and its seam.
  const float inset = px(2) + Pixel();
  int clicked = -1;
  ImGui::PushID(label);
  // The cells and their buttons first; then the raised face, under the words.
  std::vector<ImVec2> mins(words.size());
  std::vector<ImVec2> maxs(words.size());
  std::vector<float> hover(words.size());
  std::vector<float> values(words.size());
  float x0 = box_min.x;
  for (int i = 0; i < count; ++i) {
    const size_t n = static_cast<size_t>(i);
    mins[n] = ImVec2(x0, box_min.y);
    x0 += cells[n];
    maxs[n] = ImVec2(i == count - 1 ? box_min.x + width : x0, box_min.y + height);
    values[n] = choices[i].value;
    ImGui::SetCursorScreenPos(mins[n]);
    ImGui::PushID(i);
    if (ImGui::InvisibleButton("##choice", ImVec2(std::max(1.0f, maxs[n].x - mins[n].x), maxs[n].y - mins[n].y))) clicked = i;
    const bool hovered = ImGui::IsItemHovered();
    hover[n] = Eased(ImGui::GetItemID(), hovered ? 1.0f : 0.0f, 0.1f);
    ImGui::PopID();
    if (hovered && choices[i].tip) Tooltip(choices[i].tip, {});
  }
  // One is lit: the nearest to the value (core/ui_layout.h NearestChoice). Its face slides
  // from the one chosen before.
  const int chosen = NearestChoice(values.data(), count, value);
  const float face_at = chosen >= 0 ? Eased(ImGui::GetID("##face"), static_cast<float>(chosen), 0.16f) : -2.0f;
  if (chosen >= 0) {
    const int from = std::max(0, std::min(count - 1, static_cast<int>(std::floor(face_at))));
    const int to = std::min(count - 1, from + 1);
    const float part = std::max(0.0f, std::min(1.0f, face_at - static_cast<float>(from)));
    const size_t a = static_cast<size_t>(from);
    const size_t b = static_cast<size_t>(to);
    const ImVec2 thumb_min(std::round(mins[a].x + (mins[b].x - mins[a].x) * part + px(2)), box_min.y + px(2));
    const ImVec2 thumb_max(std::round(maxs[a].x + (maxs[b].x - maxs[a].x) * part - px(2)), box_min.y + height - px(2));
    SoftShadow(list, thumb_min, thumb_max, px(4), px(3), 120);
    Raised(list, thumb_min, thumb_max, px(4), Hex(0x505050), Hex(0x3E3E3E));
  }
  for (int i = 0; i < count; ++i) {
    const size_t n = static_cast<size_t>(i);
    const float lit = std::max(0.0f, 1.0f - std::fabs(face_at - static_cast<float>(i)));
    const float room = std::max(0.0f, maxs[n].x - mins[n].x - inset * 2);
    const float text_width = std::min(room, words[n]);
    DrawTextFit(list, fonts_.body,
                ImVec2(std::round((mins[n].x + maxs[n].x - text_width) * 0.5f),
                       std::round(mins[n].y + (height - fonts_.body->FontSize) * 0.5f)),
                room, Blend(Blend(color::kTextDim, color::kText, hover[n]), color::Accent(), lit), choices[i].label);
  }
  ImGui::PopID();
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34) + below));
  ImGui::Dummy(ImVec2(row_width_, 0));
  return clicked;
}

bool DirectorUi::DropdownField(const char* id, const char* label, const std::vector<DropdownOption>& options,
                               int current, const std::string& tip, int* out_value) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  RowLabel(label);
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(at.x + row_width_, box_min.y + px(28));
  ImGui::PushID(id);
  const bool clicked = ImGui::InvisibleButton("##box", ImVec2(std::max(1.0f, box_max.x - box_min.x), px(28)));
  const bool hovered = ImGui::IsItemHovered();
  NoteBox(id);
  ImDrawList* list = ImGui::GetWindowDrawList();
  const bool open = ImGui::IsPopupOpen("##dropdown-list");
  Recessed(list, box_min, box_max, px(5), hovered || open ? color::kInsetHover : color::kInset);
  std::string shown = options.empty() ? std::string("None") : options.front().label;
  bool active = false;
  for (const DropdownOption& opt : options) {
    if (opt.value == current) {
      shown = opt.label;
      active = current != 0;
      break;
    }
  }
  DrawTextFit(list, fonts_.body,
              ImVec2(box_min.x + px(8), box_min.y + std::round((px(28) - fonts_.body->FontSize) * 0.5f)),
              std::max(0.0f, box_max.x - box_min.x - px(30)), active ? color::kText : color::kTextDim, shown);
  const ImVec2 chevron(box_max.x - px(13), box_min.y + px(14));
  list->AddTriangleFilled(ImVec2(chevron.x - px(4), chevron.y - px(2)), ImVec2(chevron.x + px(4), chevron.y - px(2)),
                          ImVec2(chevron.x, chevron.y + px(3)), hovered || open ? color::kText : color::kTextDim);
  if (hovered && !open && !tip.empty()) Tooltip(tip, {});
  if (clicked) ImGui::OpenPopup("##dropdown-list");
  bool changed = false;
  ImGui::SetNextWindowPos(ImVec2(box_min.x, box_max.y + px(4)));
  ImGui::SetNextWindowSizeConstraints(ImVec2(box_max.x - box_min.x, 0), ImVec2(px(360), px(340)));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(6), px(6)));
  ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, px(7));
  const bool popup = ImGui::BeginPopup("##dropdown-list");
  ImGui::PopStyleVar(2);
  if (popup) {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(18), px(8)));
    ImGui::PushFont(fonts_.body);
    for (size_t i = 0; i < options.size(); ++i) {
      const DropdownOption& opt = options[i];
      ImGui::PushID(static_cast<int>(i));
      const bool chosen = opt.value == current;
      if (MenuRow(opt.label.c_str(), opt.detail.empty() ? nullptr : opt.detail.c_str(), chosen, true) && !chosen) {
        if (out_value) *out_value = opt.value;
        changed = true;
      }
      ImGui::PopID();
    }
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::EndPopup();
  }
  ImGui::PopID();
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  return changed;
}

void DirectorUi::DrawPage(Page page) {
  ImDrawList* list = ImGui::GetWindowDrawList();

  // Labels take the room the longest one on the page needs, within limits: the controls keep
  // more than half of the row.
  label_share_ = 0.42f;
  if (row_width_ > 0) {
    float widest = 0;
    for (const KnobRow& row : kRows) {
      if (row.page == page && host_->Has(row.knob)) widest = std::max(widest, TextWidth(fonts_.body, row.label));
    }
    label_share_ = std::min(0.5f, std::max(0.42f, (widest + px(12)) / row_width_));
  }

  if (page == Page::Actor) {
    DrawActorPage();
    return;
  }
  if (page == Page::Light) {
    DrawLightPage();   // lights_ui.cpp
    return;
  }
  if (page == Page::Vehicle) {
    DrawVehiclePage();   // vehicles_ui.cpp
    return;
  }
  if (page == Page::Look && host_->Has(Knob::LookVignette)) PresetRow();

  if (page == Page::Camera) {
    const Item* camera = Camera();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (!camera) {
      Note(fonts_.body, at.x, at.y, row_width_, "No camera. Add one with the plus in the outliner.");
      return;
    }
    // Header: tape and name, then how many keys it has.
    TapeStrip(list, ImVec2(at.x, at.y + px(4)), ImVec2(at.x + px(5), at.y + px(46)), Tape(camera->tape), px(1.5f));
    ImGui::PushFont(fonts_.title);
    std::string name = camera->name;
    const int id = camera->id;
    const std::string old_name = camera->name;
    if (TitleField("##name", &name, ImVec2(at.x + px(12), at.y + px(1)), row_width_ - px(12), px(30), px(6), px(5)) &&
        !name.empty()) {
      if (Item* item = doc_->EditItem(id, "Rename " + old_name, "name")) item->name = name;
    }
    if (ImGui::IsItemDeactivated()) doc_->EndGesture();
    ImGui::PopFont();
    if (const Item* now = Camera()) {
      list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(at.x + px(18), at.y + px(32)), color::kTextFaint,
                    KeyCount(now->keys.size()).c_str());
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(52)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }

  bool any = false;
  const char* section = nullptr;
  for (size_t i = 0; i < kRowCount; ++i) {
    const KnobRow& row = kRows[i];
    if (row.page != page || !host_->Has(row.knob)) continue;
    // The settings of an effect are in the effect's own window; the page keeps its switch.
    if (row.needs != kNone && host_->Has(row.needs)) continue;
    if (!section || std::strcmp(section, row.section) != 0) {
      section = row.section;
      if (Section(section, true)) {
        for (const KnobRow& other : kRows) {
          if (other.page == page && std::strcmp(other.section, section) == 0 && host_->Has(other.knob)) host_->Reset(other.knob);
        }
      }
    }
    any = true;
    DrawKnobRow(i, true);
  }
  // The camera page ends with its path (how the camera comes to a key and leaves it) and the actor it
  // works with, below it so that the path's controls stay where they were.
  if (page == Page::Camera) {
    if (const Item* camera = Camera()) DrawKeyEase(*camera);
    if (const Item* camera = Camera()) DrawCameraRig(*camera);
  }
  if (!any && page != Page::Camera) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    Note(fonts_.body, at.x, at.y + px(6), row_width_,
         page == Page::Look ? "None of the game's picture settings can be reached yet."
                            : "None of the world's settings can be reached yet.");
  }
  // The look page ends with timeline keyframes & DoF auto-focus; the world page keeps Calm stage
  // above the fold and places Speed ramp right below it.
  if (page == Page::Look && any) DrawLookCurves();
  if (page == Page::World) {
    DrawClearLevel();
    DrawSpeedRamp();
  }
}

void DirectorUi::DrawLookCurves() {
  const Shot& shot = doc_->shot();
  const int f = doc_->playhead();
  Section("Keyframes", false);
  const auto key_row = [&](const char* id, const char* label, LookChannel ch, Knob knob,
                           const std::vector<LookKey>& keys) {
    if (!host_->Has(knob)) return;
    const auto it = std::find_if(keys.begin(), keys.end(), [f](const LookKey& k) { return k.frame == f; });
    const bool keyed = it != keys.end();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float h = px(28);
    char text[96];
    std::snprintf(text, sizeof(text), "%s (%zu)  %s", label, keys.size(), keyed ? "Remove key" : "Key here");
    if (TextButton(id, text, ImVec2(at.x, at.y + px(2)), ImVec2(at.x + row_width_, at.y + h),
                   "Key or unkey this look value at the current playhead frame")) {
      Shot* edit = doc_->EditShot(keyed ? "Remove look key" : "Key look");
      std::vector<LookKey>* dst = ch == LookChannel::DofFocus   ? &edit->dof_focus_keys
                                  : ch == LookChannel::DofBlur  ? &edit->dof_blur_keys
                                  : ch == LookChannel::Exposure ? &edit->exposure_keys
                                                                : &edit->fade_keys;
      if (keyed) {
        RemoveLookKey(dst, f);
      } else {
        SetLookKey(dst, f, ClampLookValue(ch, host_->Get(knob)), KeyEase::Smooth);
      }
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h + px(4)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  };
  key_row("##key-dof-focus", "DoF focus", LookChannel::DofFocus, Knob::LookDofFocus, shot.dof_focus_keys);
  key_row("##key-dof-blur", "DoF blur", LookChannel::DofBlur, Knob::LookDofBlur, shot.dof_blur_keys);
  key_row("##key-exposure", "Exposure", LookChannel::Exposure, Knob::LookExposureShift, shot.exposure_keys);
  key_row("##key-fade", "Fade", LookChannel::Fade, Knob::LookFade, shot.fade_keys);
  // Auto-focus onto an actor's chest.
  std::vector<DropdownOption> targets{{0, "Manual", "Keyed / fixed"}};
  for (const Item& item : shot.items) {
    if (item.kind == ItemKind::Actor) {
      targets.push_back({item.id, item.name, "Actor"});
    }
  }
  if (targets.size() > 1 && host_->Has(Knob::LookDofFocus)) {
    int chosen_actor = shot.dof_focus_actor;
    if (DropdownField("auto-focus", "Auto-focus", targets, shot.dof_focus_actor,
                      "Rack-focus Depth of Field automatically onto an actor, or use manual focus", &chosen_actor)) {
      doc_->EditShot("DoF auto-focus")->dof_focus_actor = chosen_actor;
    }
  }
}

void DirectorUi::DrawSpeedRamp() {
  const Shot& shot = doc_->shot();
  const int f = doc_->playhead();
  const float now_ramp = SampleSpeedRamp(shot.speed_keys, doc_->time());
  Section("Speed ramp", false);
  const auto it = std::find_if(shot.speed_keys.begin(), shot.speed_keys.end(), [f](const SpeedKey& k) { return k.frame == f; });
  const bool keyed = it != shot.speed_keys.end();
  static constexpr Choice kRampSpeeds[] = {
      {0.25f, "0.25x", "Key quarter-speed bullet time at this frame"},
      {0.5f, "0.5x", "Key half-speed slow motion at this frame"},
      {1.0f, "1x", "Key normal speed at this frame"},
      {2.0f, "2x", "Key double-speed ramp at this frame"},
  };
  const int picked = ChoiceField("Key speed", kRampSpeeds, 4, keyed ? it->speed : NAN);
  if (picked >= 0) {
    Shot* edit = doc_->EditShot("Key speed ramp");
    SetSpeedKey(&edit->speed_keys, f, kRampSpeeds[picked].value, KeyEase::Ease);
  }
  const ImVec2 at = ImGui::GetCursorScreenPos();
  char info[96];
  std::snprintf(info, sizeof(info), "Now %.2fx  (%zu keys)", now_ramp, shot.speed_keys.size());
  if (!shot.speed_keys.empty()) {
    const float half = (row_width_ - px(6)) * 0.5f;
    if (keyed && TextButton("##unkey-ramp", "Remove key", ImVec2(at.x, at.y + px(2)), ImVec2(at.x + half, at.y + px(28)),
                            "Remove the speed ramp key at this frame")) {
      RemoveSpeedKey(&doc_->EditShot("Remove speed ramp key")->speed_keys, f);
    }
    if (TextButton("##clear-ramp", "Clear ramp", ImVec2(at.x + (keyed ? half + px(6) : 0.0f), at.y + px(2)),
                   ImVec2(at.x + row_width_, at.y + px(28)), "Remove all speed ramp keys from this shot")) {
      doc_->EditShot("Clear speed ramp")->speed_keys.clear();
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
  }
  Note(fonts_.caption, at.x, ImGui::GetCursorScreenPos().y, row_width_, info);
  ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y + px(4)));
  ImGui::Dummy(ImVec2(row_width_, 0));
}

// Calm stage: the level's own soldiers taken away for good, and again whenever the mission brings
// new ones, until it is switched off. Nothing puts them back, so switching it on is asked twice:
// the first click arms the button, a second on it takes them away, and the pointer leaving lets go.
void DirectorUi::DrawClearLevel() {
  clear_rect_ = Rect{};
  const ClearNow now = host_->ClearState();
  const bool calm = host_->CalmOn();
  const auto soldiers = [](int count) { return count == 1 ? std::string("1 soldier") : std::to_string(count) + " soldiers"; };
  const auto tell = [&] {
    std::string said = now.taken > 0 ? soldiers(now.taken) + " of the level " + (now.taken == 1 ? "was" : "were") + " taken away."
                                     : std::string("No soldier of the level was taken away.");
    if (now.left > 0) {
      said += " " + soldiers(now.left) + (now.left == 1 ? " stays" : " stay") + (now.note.empty() ? "." : ": " + now.note + ".");
    }
    Notify(said, now.left > 0 ? 0 : 1);
  };
  // The host's answer to the last request, on whatever page it comes.
  if (clear_asked_ && !now.busy && now.serial != clear_serial_) {
    clear_asked_ = false;
    calm_seen_ = now.serial;
    tell();
  } else if (calm && !clear_asked_ && !now.busy && now.serial != calm_seen_) {
    // Asked by the calm stage itself: its first (switched on other than by this button) is the
    // level's soldiers, a later one those the mission brought since.
    calm_seen_ = now.serial;
    if (now.calm_clears <= 1) {
      tell();
    } else if (now.taken > 0) {
      Notify("Calm stage: " + soldiers(now.taken) + " the mission brought " + (now.taken == 1 ? "was" : "were") + " taken away.", 1);
    }
  }
  if (!now.can) {
    clear_armed_ = false;
    return;
  }
  if (calm) clear_armed_ = false;
  Section("Level", false);
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const ImVec2 min(at.x, at.y + px(4));
  const ImVec2 max(at.x + row_width_, at.y + px(34));
  clear_rect_ = Rect{min.x, min.y, max.x - min.x, max.y - min.y};
  const char* label = now.busy      ? "Taking them away\xE2\x80\xA6"
                      : calm         ? "Calm stage is on: click to stop"
                      : clear_armed_ ? "Click again: they go for good"
                                     : "Calm stage";
  const char* tip = calm ? "The soldiers the mission brings are taken away as they come. Stopping brings back none "
                           "of those that went"
                         : "Takes every soldier of the level away for good: enemies, friends and bystanders, and "
                           "those the mission brings later. The film's actors stay, and the game's interface is "
                           "hidden. They come back when the level is loaded again";
  ImDrawList* list = ImGui::GetWindowDrawList();
  const int first = list->VtxBuffer.Size;
  ImGui::BeginDisabled(now.busy);
  const bool clicked = TextButton("##clear-level", label, min, max, tip);
  ImGui::EndDisabled();
  const bool over = ImGui::IsMouseHoveringRect(min, max);
  if (now.busy) Fade(list, first, 0.4f);
  if (clicked && !now.busy) {
    std::string error;
    if (calm) {
      if (host_->SetCalm(false, &error)) Notify("Calm stage is off. The soldiers that went stay away.", 1);
    } else if (clear_armed_) {
      clear_armed_ = false;
      if (host_->SetCalm(true, &error)) {
        clear_asked_ = true;
        clear_serial_ = now.serial;
      } else {
        Notify(error + ".", 2);
      }
    } else {
      clear_armed_ = true;
    }
  } else if (!over) {
    clear_armed_ = false;
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(42)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  // 1-click clean-slate Reset Stage button: clears wrecks & emitters and resets actors/vehicles to frame 0.
  const ImVec2 reset_at = ImGui::GetCursorScreenPos();
  if (TextButton("##reset-stage", "Reset stage to frame 0", ImVec2(reset_at.x, reset_at.y + px(2)),
                 ImVec2(reset_at.x + row_width_, reset_at.y + px(30)),
                 "Clears wrecks and smoke emitters and resets actors and vehicles cleanly to frame 0")) {
    const std::string note = host_->ResetStage();
    if (!note.empty()) Notify(note, 1);
  }
  ImGui::SetCursorScreenPos(ImVec2(reset_at.x, reset_at.y + px(38)));
  ImGui::Dummy(ImVec2(row_width_, 0));
}

void DirectorUi::DrawKnobRow(size_t index, bool settings_button) {
  const KnobRow& row = kRows[index];
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const bool live = row.needs == kNone || (host_->Has(row.needs) && host_->Get(row.needs) > 0.5f);
  const int first = list->VtxBuffer.Size;
  ImGui::BeginDisabled(!live);
  if (row.knob == Knob::LookTone) {
    const int count = static_cast<int>(sizeof(kTones) / sizeof(kTones[0]));
    const int chosen = ChoiceField(row.label, kTones, count, host_->Get(row.knob));
    if (chosen >= 0) host_->Set(row.knob, kTones[chosen].value);
  } else if (row.format) {
    float value = host_->Get(row.knob);
    const bool levels_own = value < row.low;
    if (SliderField(row.label, &value, row.low, row.high, levels_own ? std::string(kLevelsOwn) : Format(row.format, value))) {
      host_->Set(row.knob, value);
    }
    // The grain's colour: a swatch of the hue at full strength, at the right end of its well.
    if (row.knob == Knob::LookGrainHue) {
      float r = 0;
      float g = 0;
      float b = 0;
      ImGui::ColorConvertHSVtoRGB(std::fmod(std::max(0.0f, value), 360.0f) / 360.0f, 1.0f, 1.0f, r, g, b);
      const auto channel = [](float c, int shift) { return static_cast<uint32_t>(std::lround(c * 255.0f)) << shift; };
      const float half = px(6);
      Swatch(list, ImVec2(at.x + row_width_ - px(8) - half, at.y + std::round((px(28) - px(6)) * 0.5f)), half,
             channel(r, 16) | channel(g, 8) | channel(b, 0));
    }
  } else {
    bool on = host_->Get(row.knob) > 0.5f;
    if (ToggleField(row.label, &on)) host_->Set(row.knob, on ? 1.0f : 0.0f);
  }
  ImGui::EndDisabled();
  if (!live) Fade(list, first, 0.4f);

  // An effect with settings: the button that opens them, at the right end of its switch's row.
  if (!settings_button || row.format || row.knob == Knob::LookTone || !HasSettings(row.knob)) return;
  const ImVec2 after = ImGui::GetCursorScreenPos();
  const float size = px(26);
  const ImVec2 pos(at.x + row_width_ - size, at.y + std::round((px(28) - size) * 0.5f));
  const size_t k = static_cast<size_t>(row.knob);
  // Where it is while it can be seen: the effect's window grows out of it as it opens.
  if (ImGui::IsRectVisible(pos, ImVec2(pos.x + size, pos.y + size))) {
    settings_button_[k] = ImVec2(pos.x + size * 0.5f, pos.y + size * 0.5f);
    settings_button_frame_[k] = motion_frame_;
  }
  ImGui::PushID(static_cast<int>(index));
  if (IconButton("##settings", Icon::Sliders, pos, size, std::string(row.label) + " settings", {}, settings_open_[k])) {
    // Beside the properties panel, its first row level with this one.
    ToggleSettings(row.knob, ImVec2(layout_.right.x - px(10), at.y - px(56)));
    // Opened by this button, it grows out of it (DrawSettingsOf).
    settings_from_button_[k] = settings_open_[k];
  }
  ImGui::PopID();
  ImGui::SetCursorScreenPos(after);
}

// How the camera comes to a key and leaves it. It is about the picked keys, or else the key the
// playhead stands on; with neither, the row waits dimmed and says what it needs.
void DirectorUi::DrawKeyEase(const Item& camera) {
  Section("Path", false);
  const int camera_id = camera.id;
  const std::vector<int> frames = KeysToEase(camera);
  // What those keys share: nothing is lit when they differ.
  float shared = NAN;
  bool first = true;
  for (size_t i = 0; i < camera.keys.size() && i < camera.views.size(); ++i) {
    if (std::find(frames.begin(), frames.end(), camera.keys[i]) == frames.end()) continue;
    const float ease = static_cast<float>(static_cast<int>(camera.views[i].ease));
    if (first) {
      shared = ease;
      first = false;
    } else if (ease != shared) {
      shared = NAN;
      break;
    }
  }
  ImDrawList* list = ImGui::GetWindowDrawList();
  const int first_vertex = list->VtxBuffer.Size;
  ImGui::BeginDisabled(frames.empty());
  const int chosen = ChoiceField("Ease", kEases, kEaseChoices, shared);
  ImGui::EndDisabled();
  if (frames.empty()) Fade(list, first_vertex, 0.4f);
  std::string about = "Pick a key, or stand on one, to choose how the camera comes to it and leaves it.";
  if (frames.size() == 1) {
    about = "The key at " + FormatTimecode(frames.front(), std::max(1, doc_->film().fps));
  } else if (frames.size() > 1) {
    about = std::to_string(frames.size()) + " picked keys";
  }
  const ImVec2 at = ImGui::GetCursorScreenPos();
  Note(fonts_.caption, at.x, at.y, row_width_, about.c_str());
  ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y + px(6)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  // Last: `camera` lies in the document, which this changes.
  if (chosen >= 0 && !frames.empty()) doc_->SetKeyEase(camera_id, frames, static_cast<KeyEase>(static_cast<int>(kEases[chosen].value)));
}

// A camera that watches, rides or sees through the eyes of an actor: the way it works with him, and
// whom. Dimmed, saying why, while the film has no actor.
void DirectorUi::DrawCameraRig(const Item& camera) {
  Section("Actor", false);
  const int camera_id = camera.id;
  const CameraRig rig = camera.rig;
  std::vector<const Item*> actors;
  const Item* actor = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Actor) continue;
    actors.push_back(&item);
    if (item.id == camera.subject) actor = &item;
  }
  const CameraRig shown = actor ? rig : CameraRig::Own;
  ImDrawList* list = ImGui::GetWindowDrawList();
  const int first_vertex = list->VtxBuffer.Size;
  ImGui::BeginDisabled(actors.empty());
  rig_list_at_ = Rect{};
  const int chosen = ChoiceField("Mode", kRigs, kRigChoices, static_cast<float>(static_cast<int>(shown)), &rig_mode_at_);

  // Whom: the film's actors, in a list under the box.
  int picked = -1;   // an actor's id, 0 for none
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    RowLabel("Actor");
    const ImVec2 box_min = ImGui::GetCursorScreenPos();
    const ImVec2 box_max(at.x + row_width_, box_min.y + px(28));
    rig_actor_at_ = Rect{box_min.x, box_min.y, box_max.x - box_min.x, box_max.y - box_min.y};
    ImGui::PushID("rig-actor");
    const bool clicked = ImGui::InvisibleButton("##box", ImVec2(std::max(1.0f, box_max.x - box_min.x), px(28)));
    const bool hovered = ImGui::IsItemHovered();
    const bool open = ImGui::IsPopupOpen("##rig-actors");
    Recessed(list, box_min, box_max, px(5), hovered || open ? color::kInsetHover : color::kInset);
    const std::string label = actor ? actor->name : std::string(actors.empty() ? "No actors" : "Choose an actor");
    DrawTextFit(list, fonts_.body, ImVec2(box_min.x + px(8), box_min.y + std::round((px(28) - fonts_.body->FontSize) * 0.5f)),
                box_max.x - box_min.x - px(30), actor ? color::kText : color::kTextDim, label);
    const ImVec2 tip(box_max.x - px(13), box_min.y + px(14));
    list->AddTriangleFilled(ImVec2(tip.x - px(4), tip.y - px(2)), ImVec2(tip.x + px(4), tip.y - px(2)), ImVec2(tip.x, tip.y + px(3)),
                            hovered || open ? color::kText : color::kTextDim);
    if (hovered && !open) Tooltip("The actor " + camera.name + " watches, rides with or sees through", {});
    if (clicked) ImGui::OpenPopup("##rig-actors");
    ImGui::SetNextWindowPos(ImVec2(box_min.x, box_max.y + px(4)));
    ImGui::SetNextWindowSizeConstraints(ImVec2(box_max.x - box_min.x, 0), ImVec2(px(420), px(420)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(6), px(6)));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, px(7));
    const bool shown_list = ImGui::BeginPopup("##rig-actors");
    ImGui::PopStyleVar(2);
    if (shown_list) {
      const ImVec2 list_at = ImGui::GetWindowPos();
      const ImVec2 list_size = ImGui::GetWindowSize();
      rig_list_at_ = Rect{list_at.x, list_at.y, list_size.x, list_size.y};
      ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(18), px(8)));
      ImGui::PushFont(fonts_.body);
      if (ImGui::MenuItem("None", nullptr, actor == nullptr) && actor) picked = 0;
      for (const Item* one : actors) {
        ImGui::PushID(one->id);
        const bool mine = actor && actor->id == one->id;
        if (ImGui::MenuItem(one->name.c_str(), one->marked ? nullptr : "no mark", mine) && !mine) picked = one->id;
        ImGui::PopID();
      }
      ImGui::PopFont();
      ImGui::PopStyleVar();
      ImGui::EndPopup();
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }
  ImGui::EndDisabled();
  if (actors.empty()) Fade(list, first_vertex, 0.4f);

  // What it does, in a line.
  std::string about;
  if (actors.empty()) {
    about = "Add an actor to the film for the camera to watch, ride with or see through.";
  } else if (!actor || shown == CameraRig::Own) {
    about = "Flies its keys as they are.";
  } else if (!actor->marked) {
    about = actor->name + " has no mark: the editor follows his soldier, a video flies the camera's own keys.";
  } else if (shown == CameraRig::Watch) {
    about = "Its keys place it; it turns to keep " + actor->name + " framed as each key framed him.";
  } else if (shown == CameraRig::Follow) {
    about = "Its keys ride with " + actor->name + ", kept to where he is and the way he faces.";
  } else {
    about = "Sees from about where " + actor->name +
            "'s eyes are, turned with him; keys turn the look. His head is not read from the game.";
  }
  const ImVec2 at = ImGui::GetCursorScreenPos();
  Note(fonts_.caption, at.x, at.y, row_width_, about.c_str());
  ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y + px(6)));
  ImGui::Dummy(ImVec2(row_width_, 0));

  // Last: `camera` lies in the document, which these change. A way chosen without an actor takes the
  // first with a mark; an actor chosen for a camera of its own is watched.
  if (chosen >= 0 && chosen != static_cast<int>(shown)) {
    const CameraRig want = static_cast<CameraRig>(chosen);
    int who = actor ? actor->id : 0;
    if (want != CameraRig::Own && who == 0) {
      for (const Item* one : actors) {
        if (one->marked) {
          who = one->id;
          break;
        }
      }
      if (who == 0 && !actors.empty()) who = actors.front()->id;
    }
    SetRig(camera_id, want, want == CameraRig::Own ? camera.subject : who);
  } else if (picked == 0) {
    SetRig(camera_id, CameraRig::Own, 0);
  } else if (picked > 0) {
    SetRig(camera_id, shown == CameraRig::Own ? CameraRig::Watch : shown, picked);
  }
}

SubjectPlan DirectorUi::RigPlanOf(const Item& camera) const {
  PlanSource source = host_->CameraRigSource();
  source.fps = std::max(1, doc_->film().fps);
  return PlanOf(doc_->shot(), camera.subject, source);
}

void DirectorUi::SetRig(int camera_id, CameraRig rig, int subject) {
  PlanSource source = host_->CameraRigSource();
  source.fps = std::max(1, doc_->film().fps);
  SetCameraRig(doc_, camera_id, rig, subject, source);
}

bool DirectorUi::HasSettings(Knob knob) const {
  if (!host_->Has(knob)) return false;
  for (const KnobRow& row : kRows) {
    if (row.needs == knob && host_->Has(row.knob)) return true;
  }
  return false;
}

void DirectorUi::ToggleSettings(Knob knob, ImVec2 anchor) {
  const size_t k = static_cast<size_t>(knob);
  if (k >= static_cast<size_t>(Knob::Count)) return;
  settings_open_[k] = !settings_open_[k];
  settings_anchor_[k] = anchor;
  settings_from_button_[k] = false;   // DrawKnobRow says so when its button did it
  NotePopOut(knob, settings_open_[k]);
  if (settings_open_[k]) settings_focus_ = knob;
}

void DirectorUi::OpenSettings(Knob knob) {
  const size_t k = static_cast<size_t>(knob);
  if (k >= static_cast<size_t>(Knob::Count) || settings_open_[k]) return;
  ToggleSettings(knob, ImVec2(0, 0));
}

void DirectorUi::DrawSettings() {
  const std::vector<Knob> open = popouts_;   // a window may close itself while drawn
  for (const Knob knob : open) {
    if (knob != Knob::Count) DrawSettingsOf(knob);
  }
}

// An effect's own window: its switch, then its settings, dimmed while it is off. Reset puts
// the game's own back, as the section's Reset on the page does.
void DirectorUi::DrawSettingsOf(Knob knob) {
  const size_t k = static_cast<size_t>(knob);
  size_t own = kRowCount;
  std::vector<size_t> rows;
  for (size_t i = 0; i < kRowCount; ++i) {
    if (kRows[i].knob == knob && kRows[i].needs == kNone) own = i;
    if (kRows[i].needs == knob && host_->Has(kRows[i].knob)) rows.push_back(i);
  }
  if (own == kRowCount || rows.empty() || !host_->Has(knob)) {
    settings_open_[k] = false;
    NotePopOut(knob, false);
    return;
  }
  const KnobRow& effect = kRows[own];
  const float strip = px(46);
  const float height = strip + px(10) + px(34) * static_cast<float>(1 + rows.size()) + px(14);
  ImVec2 anchor = settings_anchor_[k];
  if (anchor.x <= 0 && anchor.y <= 0) {
    // Opened without a row to stand beside (from the palette): beside the properties panel,
    // each one a little lower than the one opened before it.
    const auto place = std::find(popouts_.begin(), popouts_.end(), knob);
    const float step = place == popouts_.end() ? 0.0f : static_cast<float>(place - popouts_.begin());
    anchor = ImVec2(layout_.right.x - px(10), layout_.right.y + px(40) + px(28) * step);
  }
  char id[40];
  std::snprintf(id, sizeof(id), "##settings%d", static_cast<int>(k));
  const bool focus = settings_focus_ == knob;
  if (focus) settings_focus_ = Knob::Count;
  // It opens out of its button on the page when that button opened it and the page shows it
  // (DrawKnobRow, earlier in this frame). Opened from the palette or a menu, it opens out of its
  // own middle: nothing on the page was pressed.
  const ImVec2* from =
      settings_from_button_[k] && settings_button_frame_[k] == motion_frame_ ? &settings_button_[k] : nullptr;
  bool open = true;
  Rect content;
  if (BeginPopOut(id, effect.label, ImVec2(px(380), height), ImVec2(px(300), height), &open, focus, &content, &anchor,
                  from)) {
    const ImVec2 window = ImGui::GetWindowPos();
    const float window_width = ImGui::GetWindowSize().x;
    const float reset_height = fonts_.caption->FontSize + px(8);
    if (CaptionButton("##reset", "Reset", ImVec2(window.x + window_width - px(46), window.y + std::round((strip - reset_height) * 0.5f)),
                      std::string("Put the game's own ") + effect.label + " back")) {
      host_->Reset(knob);
      for (const size_t i : rows) host_->Reset(kRows[i].knob);
    }
    const float page_width = row_width_;
    const float page_share = label_share_;
    row_width_ = content.w;
    float widest = TextWidth(fonts_.body, effect.label);
    for (const size_t i : rows) widest = std::max(widest, TextWidth(fonts_.body, kRows[i].label));
    label_share_ = std::min(0.5f, std::max(0.38f, (widest + px(12)) / std::max(1.0f, row_width_)));
    // Each row from the content's left edge: the window has no padding of its own to start
    // a new line at.
    float y = content.y;
    std::vector<size_t> shown{own};
    shown.insert(shown.end(), rows.begin(), rows.end());
    for (const size_t i : shown) {
      ImGui::SetCursorScreenPos(ImVec2(content.x, y));
      DrawKnobRow(i, false);
      y = ImGui::GetCursorScreenPos().y;
    }
    row_width_ = page_width;
    label_share_ = page_share;
  }
  EndPopOut();
  if (!open) {
    settings_open_[k] = false;
    NotePopOut(knob, false);
  }
}

// A raised button with a word on it.
bool DirectorUi::TextButton(const char* id, const char* label, ImVec2 min, ImVec2 max, const std::string& tip) {
  ImGui::SetCursorScreenPos(min);
  const bool clicked = ImGui::InvisibleButton(id, ImVec2(std::max(1.0f, max.x - min.x), std::max(1.0f, max.y - min.y)));
  const bool hovered = ImGui::IsItemHovered();
  const bool held = ImGui::IsItemActive();
  const float lit = Eased(ImGui::GetItemID(), hovered || held ? 1.0f : 0.0f, 0.1f);
  ImDrawList* list = ImGui::GetWindowDrawList();
  if (held) {
    ButtonFace(list, min, max, px(5), Face::Held);
  } else {
    ButtonFaceLit(list, min, max, px(5), lit);
  }
  // The word keeps px(5) either side, the face's seam included: at every scale that leaves it
  // at least max(2, px(3)) clear of the seam, cut short if it must be.
  const float room = std::max(0.0f, max.x - min.x - px(10));
  const float width = std::min(room, TextWidth(fonts_.body, label));
  DrawTextFit(list, fonts_.body,
              ImVec2(std::round((min.x + max.x - width) * 0.5f), std::round((min.y + max.y - fonts_.body->FontSize) * 0.5f)),
              room, Blend(color::kTextDim, color::kText, lit), label);
  if (hovered && !tip.empty()) Tooltip(tip, {});
  return clicked;
}

bool DirectorUi::CaptionButton(const char* id, const char* label, ImVec2 right_top, const std::string& tip) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float width = TextWidth(fonts_.caption, label) + px(12);
  const ImVec2 min(right_top.x - width, right_top.y);
  const ImVec2 max(right_top.x, min.y + fonts_.caption->FontSize + px(8));
  ImGui::SetCursorScreenPos(min);
  const bool clicked = ImGui::InvisibleButton(id, ImVec2(width, max.y - min.y));
  const bool hovered = ImGui::IsItemHovered();
  if (hovered) list->AddRectFilled(min, max, color::kRaised, px(4));
  list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(min.x + px(6), min.y + px(4)),
                hovered ? color::kText : color::kTextFaint, label);
  if (hovered && !tip.empty()) Tooltip(tip, {});
  return clicked;
}

// A label and a value that is only read.
void DirectorUi::InfoRow(const char* label, const std::string& text) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  RowLabel(label);
  // The value where a field's text starts in the rows around it (8 points into the well).
  const ImVec2 value_at = ImGui::GetCursorScreenPos();
  DrawTextFit(ImGui::GetWindowDrawList(), fonts_.body,
              ImVec2(value_at.x + px(8), value_at.y + std::round((px(28) - fonts_.body->FontSize) * 0.5f)),
              row_width_ - (value_at.x - at.x) - px(8), color::kText, text);
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(30)));
  ImGui::Dummy(ImVec2(row_width_, 0));
}

// Three looks at the top of the look page. Each starts from the game's own.
void DirectorUi::PresetRow() {
  struct PresetChoice {
    LookPreset preset;
    const char* label;
    const char* tip;
  };
  static const PresetChoice choices[] = {
      {LookPreset::Game, "Game", "The game's own look"},
      {LookPreset::Natural, "Natural", "Closer to a real camera: no vignette or grain, a softer glow, less sharpening"},
      {LookPreset::Film, "Film", "Grain, a light vignette, a little more glow, soft sharpening"},
  };
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float height = px(28);
  const float gap = px(6);
  // Even when the row is wide; narrower, each as wide as its word needs, as the page tabs.
  float words[3] = {};
  for (int i = 0; i < 3; ++i) words[i] = TextWidth(fonts_.body, choices[i].label);
  const std::vector<float> cells = TabCells(words, 3, std::max(0.0f, row_width_ - gap * 2.0f), px(kCellRoomMost),
                                            px(kCellRoomLeast));
  float x = at.x;
  for (int i = 0; i < 3; ++i) {
    const float cell = cells[static_cast<size_t>(i)];
    const ImVec2 min(x, at.y + px(4));
    x += cell + gap;
    ImGui::PushID(i);
    if (TextButton("##preset", choices[i].label, min, ImVec2(min.x + cell, min.y + height), choices[i].tip)) {
      ApplyPreset(choices[i].preset);
    }
    ImGui::PopID();
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(4) + height + px(2)));
  ImGui::Dummy(ImVec2(row_width_, 0));
}

void DirectorUi::ApplyPreset(LookPreset preset) {
  for (const Knob knob : kLookKnobs) {
    if (host_->Has(knob)) host_->Reset(knob);
  }
  const auto apply = [this](const PresetValue* values, size_t count) {
    for (size_t i = 0; i < count; ++i) {
      if (host_->Has(values[i].knob)) host_->Set(values[i].knob, values[i].value);
    }
  };
  switch (preset) {
    case LookPreset::Game:
      Notify("The game's own look is back.");
      return;
    case LookPreset::Natural:
      apply(kNatural, sizeof(kNatural) / sizeof(kNatural[0]));
      Notify("Look: Natural.");
      return;
    case LookPreset::Film:
      apply(kFilm, sizeof(kFilm) / sizeof(kFilm[0]));
      Notify("Look: Film.");
      return;
  }
}

// The actor chosen in the outliner (the first, if none is): whether it is drawn, where its
// soldier is, and the soldier it is played by.
void DirectorUi::DrawActorPage() {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const Item* chosen = nullptr;
  const Item* first = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Actor) continue;
    if (!first) first = &item;
    if (item.id == actor_) chosen = &item;
  }
  if (!chosen) chosen = first;
  if (!chosen) {
    Note(fonts_.body, at.x, at.y, row_width_,
         makes_soldiers_
             ? "No actors yet. Add one: choose a soldier, click the ground in the picture, and the game makes a new "
               "soldier there. It is drawn in the film whatever the World page does with the level's soldiers."
             : "No actors yet. Turn the camera to a soldier of the level and add it: it is drawn in the film from then "
               "on, whatever the World page does with the others.");
    const ImVec2 button_at = ImGui::GetCursorScreenPos();
    if (TextButton("##add", makes_soldiers_ ? "Add an actor" : "Add the soldier in the middle",
                   ImVec2(button_at.x, button_at.y + px(8)), ImVec2(button_at.x + row_width_, button_at.y + px(38)),
                   makes_soldiers_ ? "Choose a soldier, then click the ground in the picture: a new one is made there"
                                   : "Takes the soldier nearest the middle of the picture into the film as an actor")) {
      AddActor();
    }
    ImGui::SetCursorScreenPos(ImVec2(button_at.x, button_at.y + px(46)));
    ImGui::Dummy(ImVec2(row_width_, 0));
    return;
  }
  // Copies: the edits below change the document the item lies in.
  const int id = chosen->id;
  const std::string name = chosen->name;
  const bool hidden = chosen->hidden;
  actor_ = id;
  const ActorInfo* found = ActorInfoOf(id);
  const bool here = found != nullptr;
  const ActorInfo shown = here ? *found : ActorInfo();

  // His tape and his name, typed over as a camera's is (a click on it, or Rename in his menu).
  TapeStrip(list, ImVec2(at.x, at.y + px(4)), ImVec2(at.x + px(5), at.y + px(46)), Tape(chosen->tape), px(1.5f));
  {
    ImGui::PushFont(fonts_.title);
    std::string typed = name;
    if (rename_actor_ == id) {
      rename_actor_ = 0;
      ImGui::SetKeyboardFocusHere();
    }
    if (TitleField("##actor-name", &typed, ImVec2(at.x + px(12), at.y + px(1)), row_width_ - px(12), px(30), px(6), px(5)) &&
        !typed.empty()) {
      if (Item* item = doc_->EditItem(id, "Rename " + name, "name")) item->name = typed;
    }
    if (ImGui::IsItemDeactivated()) doc_->EndGesture();
    ImGui::PopFont();
  }
  const std::string caption = !here         ? "No soldier of this level plays him"
                              : shown.made ? "Played by " + shown.name + ", made for the film"
                                           : "Played by " + shown.name + " of the level";
  DrawTextFit(list, fonts_.caption, ImVec2(at.x + px(18), at.y + px(32)), row_width_ - px(18), color::kTextFaint, caption);
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(52)));
  ImGui::Dummy(ImVec2(row_width_, 0));

  bool visible = !hidden;
  if (ToggleField("Visible", &visible)) {
    if (Item* item = doc_->EditItem(id, visible ? "Show actor" : "Hide actor")) item->hidden = !visible;
    host_->Recast();
  }

  if (picks_.size() > 1) {
    const ImVec2 note_at = ImGui::GetCursorScreenPos();
    Note(fonts_.caption, note_at.x, note_at.y + px(4), row_width_,
         (std::to_string(picks_.size()) + " actors picked: drag one of them in the picture to move them all. This page shows " +
             name + ".").c_str());
    ImGui::Dummy(ImVec2(row_width_, px(6)));
  }
  DrawPlayedBy(id, name, here ? &shown : nullptr);
  DrawMark(id, name, here ? &shown : nullptr);
  DrawClipTiming(id, name);   // clip_timing.cpp
  if (here) DrawStage(shown.id, name);
  DrawWalkSection(id, name);   // walk_tool.cpp
  // Dynamic aim / look-at target (tracks moving vehicles, actors, or the active camera).
  const Item* aim_item = nullptr;
  for (const Item& one : doc_->shot().items) {
    if (one.id == id) aim_item = &one;
  }
  if (aim_item && aim_item->marked) {
    std::vector<DropdownOption> aim_options{{0, "None", "Static facing"}};
    for (const Item& other : doc_->shot().items) {
      if (other.id == id) continue;
      if (other.kind == ItemKind::Camera) {
        aim_options.push_back({other.id, other.name, "Camera"});
      } else if (other.kind == ItemKind::Vehicle) {
        aim_options.push_back({other.id, other.name, "Vehicle"});
      } else if (other.kind == ItemKind::Actor) {
        aim_options.push_back({other.id, other.name, "Actor"});
      }
    }
    if (aim_options.size() > 1) {
      int chosen_target = aim_item->aim_target;
      if (DropdownField("aim-at", "Aim at", aim_options, aim_item->aim_target,
                        "Turn " + name + " continuously to face the chosen camera, vehicle, or actor", &chosen_target)) {
        Item* edit = doc_->EditItem(id, "Aim actor");
        edit->aim_target = chosen_target;
        edit->aim_has_point = false;
        host_->MarksChanged();
      }
    }
  }
  DrawAnimations();
}

// Who plays the actor: any soldier of the level but the person's own, chosen from a list, nearest
// the camera first.
void DirectorUi::DrawPlayedBy(int item_id, const std::string& name, const ActorInfo* here) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  RowLabel("Played by");
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(at.x + row_width_, box_min.y + px(28));
  ImGui::PushID("played-by");
  const bool clicked = ImGui::InvisibleButton("##box", ImVec2(std::max(1.0f, box_max.x - box_min.x), px(28)));
  const bool hovered = ImGui::IsItemHovered();
  NoteBox("played-by");
  ImDrawList* list = ImGui::GetWindowDrawList();
  const bool open = ImGui::IsPopupOpen("##cast-list");
  Recessed(list, box_min, box_max, px(5), hovered || open ? color::kInsetHover : color::kInset);
  const std::string label = here ? here->name : std::string("Nobody here: choose one");
  DrawTextFit(list, fonts_.body, ImVec2(box_min.x + px(8), box_min.y + std::round((px(28) - fonts_.body->FontSize) * 0.5f)),
              box_max.x - box_min.x - px(30), here ? color::kText : color::kTextDim, label);
  const ImVec2 tip(box_max.x - px(13), box_min.y + px(14));
  list->AddTriangleFilled(ImVec2(tip.x - px(4), tip.y - px(2)), ImVec2(tip.x + px(4), tip.y - px(2)), ImVec2(tip.x, tip.y + px(3)),
                          hovered || open ? color::kText : color::kTextDim);
  if (hovered && !open) Tooltip("Who plays " + name + ": a soldier of the level, or a new one of a kind", {});
  if (clicked) {
    castable_ = host_->Castable();
    recast_kinds_ = host_->SoldierKinds();
    ImGui::OpenPopup("##cast-list");
  }
  ImGui::SetNextWindowPos(ImVec2(box_min.x, box_max.y + px(4)));
  ImGui::SetNextWindowSizeConstraints(ImVec2(box_max.x - box_min.x, 0), ImVec2(px(420), px(420)));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(6), px(6)));
  ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, px(7));
  const bool shown = ImGui::BeginPopup("##cast-list");
  ImGui::PopStyleVar(2);
  if (shown) {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(18), px(8)));
    ImGui::PushFont(fonts_.body);
    if (castable_.empty()) MenuRow("No soldiers in this level", nullptr, false, false);
    for (const SoldierChoice& choice : castable_) {
      std::string row = choice.name;
      const bool other = choice.actor != 0 && choice.actor != item_id;
      if (other) {
        for (const Item& item : doc_->shot().items) {
          if (item.id == choice.actor) row += ", " + item.name;
        }
      }
      const std::string distance = choice.distance >= 0 ? Distance(choice.distance) : std::string();
      ImGui::PushID(static_cast<int>(choice.id & 0x7FFFFFFF));
      const bool mine = here && here->id == choice.id;
      if (MenuRow(row.c_str(), distance.empty() ? nullptr : distance.c_str(), mine, !other) && !mine) {
        host_->GiveSoldier(item_id, choice.id);
        host_->MarksChanged();   // the new soldier goes to the actor's mark
        actors_ = host_->Actors();
        Notify(name + " is " + choice.name + " now.");
      }
      ImGui::PopID();
    }
    // Or a new soldier of a kind, made on his mark (actor_menu.cpp RecastActor): his performances
    // and walks stay his.
    if (!recast_kinds_.empty()) {
      std::string kit;
      for (const Item& item : doc_->shot().items) {
        if (item.id == item_id) kit = item.kit;
      }
      ImGui::Separator();
      MenuRow("A new soldier of a kind", nullptr, false, false);
      for (size_t i = 0; i < recast_kinds_.size(); ++i) {
        const SoldierKind kind = recast_kinds_[i];
        const bool his = !kit.empty() && kind.kit == kit;
        ImGui::PushID(static_cast<int>(i) + 0x10000);
        if (MenuRow(kind.name.c_str(), nullptr, his, kind.ready || his) && !his) RecastActor(item_id, kind);
        NoteBox("played-by-kind:" + std::to_string(i));
        ImGui::PopID();
      }
    }
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::EndPopup();
  }
  ImGui::PopID();
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
  ImGui::Dummy(ImVec2(row_width_, 0));
}

// Where the actor stands: its mark, kept by the host, set by clicking in the picture or by its
// numbers.
void DirectorUi::DrawMark(int item_id, const std::string& name, const ActorInfo* here) {
  const Item* item = nullptr;
  for (const Item& one : doc_->shot().items) {
    if (one.id == item_id) item = &one;
  }
  if (!item) return;
  // An actor holds its mark from the moment it is added; an actor of an older film without one
  // shows where its soldier stands, and gets a mark at the first change.
  const bool marked = item->marked;
  float position[3] = {item->position[0], item->position[1], item->position[2]};
  if (!marked && here) {
    for (int i = 0; i < 3; ++i) position[i] = here->position[i];
  }
  Section("Mark", false);
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const std::string text = "Drag " + name + " in the picture to move it; R switches the drag to turning. It stays where it is put.";
    Note(fonts_.caption, at.x, at.y, row_width_, text.c_str());
    ImGui::Dummy(ImVec2(row_width_, px(6)));
  }
  if (marked || here) {
    // X, Y and Z, each a field dragged sideways to change it, or double-clicked to type. They are
    // wells like the page's other fields, the axis a small letter at the left in its own colour.
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float gap = px(6);
    const float width = std::floor((row_width_ - gap * 2) / 3);
    const float height = px(28);
    static const char* const kAxes[3] = {"X", "Y", "Z"};
    static const ImU32 kAxisColours[3] = {Hex(0xD9665B), Hex(0x86BF5A), Hex(0x5E9AE0)};
    ImDrawList* list = ImGui::GetWindowDrawList();
    PushWellField();
    bool changed = false;
    bool done = false;
    bool height_changed = false;
    for (int i = 0; i < 3; ++i) {
      const ImVec2 min(at.x + (width + gap) * static_cast<float>(i), at.y);
      const ImVec2 max(min.x + width, min.y + height);
      Recessed(list, min, max, px(5), color::kInset);
      ImGui::SetCursorScreenPos(min);
      ImGui::SetNextItemWidth(width);
      ImGui::PushID(i);
      const bool one = ImGui::DragFloat("##axis", &position[i], 0.02f, 0.0f, 0.0f, "%.2f");
      changed = one || changed;
      height_changed = (one && i == 1) || height_changed;
      done = ImGui::IsItemDeactivatedAfterEdit() || done;
      if (ImGui::IsItemHovered() && !ImGui::IsItemActive()) {
        Tooltip(i == 1 ? "The floor it stands on. Drag sideways for another floor, or double-click to type"
                       : "Drag sideways, or double-click to type",
                {});
      }
      if (!ImGui::IsItemActive() || !ImGui::GetIO().WantTextInput) {
        list->AddText(fonts_.caption, fonts_.caption->FontSize,
                      ImVec2(min.x + px(8), min.y + std::round((height - fonts_.caption->FontSize) * 0.5f)), kAxisColours[i],
                      kAxes[i]);
      }
      ImGui::PopID();
    }
    PopWellField();
    char gesture[32];
    std::snprintf(gesture, sizeof(gesture), "mark-%d", item_id);
    // Moved along the ground, it stands on the floor under where it goes; a height given by hand
    // is kept while it is being dragged, and becomes the floor under it when let go of.
    float floor = 0;
    if (changed && !height_changed && FloorUnder(position, &floor)) position[1] = floor;
    if (changed) MarkActor(item_id, position, "Move actor", gesture);
    if (done) {
      if (FloorUnder(position, &floor) && std::fabs(floor - position[1]) > 0.001f) {
        position[1] = floor;
        MarkActor(item_id, position, "Move actor", gesture);
      }
      doc_->EndGesture();
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
    ImGui::Dummy(ImVec2(row_width_, 0));
    DrawFacing(*item, name);
  }
  if (here) InfoRow("Distance", here->distance < 0 ? std::string("-") : Distance(here->distance));
}
// An ImGui drag field drawn over a well (Recessed) the caller has drawn: its own face clear, a faint
// light over it when hovered, the text in the body font.
void DirectorUi::PushWellField() {
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, px(5));
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(8), std::round((px(28) - fonts_.body->FontSize) * 0.5f)));
  ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(255, 255, 255, 10));
  ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(255, 255, 255, 14));
  ImGui::PushFont(fonts_.body);
}

void DirectorUi::PopWellField() {
  ImGui::PopFont();
  ImGui::PopStyleColor(3);
  ImGui::PopStyleVar(2);
}

// The actor's facing: a field of degrees dragged sideways, or typed. R turns actors in the picture.
void DirectorUi::DrawFacing(const Item& item, const std::string& name) {
  float radians = 0;
  if (!ActorHeading(item, &radians)) return;
  float degrees = std::fmod(radians * 180.0f / 3.14159265f, 360.0f);
  if (degrees < 0) degrees += 360.0f;
  // A row of the page's grid, as Curve and Pace are: the label at the left, the degrees in a well.
  const ImVec2 at = ImGui::GetCursorScreenPos();
  RowLabel("Facing");
  const ImVec2 min = ImGui::GetCursorScreenPos();
  const float width = row_width_ - (min.x - at.x);
  Recessed(ImGui::GetWindowDrawList(), min, ImVec2(min.x + width, min.y + px(28)), px(5), color::kInset);
  PushWellField();
  ImGui::SetCursorScreenPos(min);
  ImGui::SetNextItemWidth(width);
  // Its value at the left of the well, as Curve's, Pace's and Distance's are: ImGui centres a drag
  // field's text, so the field's own is clear and the value is drawn here (while typed, ImGui's shows).
  const bool typing = ImGui::GetActiveID() == ImGui::GetID("##facing") && ImGui::GetIO().WantTextInput;
  if (!typing) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0, 0, 0, 0));
  const bool changed = ImGui::DragFloat("##facing", &degrees, 0.5f, 0.0f, 0.0f, "%.0f\xC2\xB0");
  if (!typing) ImGui::PopStyleColor();
  const bool done = ImGui::IsItemDeactivatedAfterEdit();
  if (ImGui::IsItemHovered() && !ImGui::IsItemActive()) Tooltip("Drag sideways to turn " + name + ", or double-click to type", {});
  if (!typing) {
    char shown[32];
    std::snprintf(shown, sizeof(shown), "%.0f\xC2\xB0", degrees);
    ImGui::GetWindowDrawList()->AddText(fonts_.body, fonts_.body->FontSize,
                                        ImVec2(min.x + px(8), min.y + std::round((px(28) - fonts_.body->FontSize) * 0.5f)),
                                        color::kText, shown);
  }
  PopWellField();
  char gesture[32];
  std::snprintf(gesture, sizeof(gesture), "face-%d", item.id);
  if (changed) FaceActor(item.id, degrees, "Turn actor", gesture);
  if (done) doc_->EndGesture();
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
  ImGui::Dummy(ImVec2(row_width_, 0));
}

// The stage, on the Actor page: the level's ready-made performances (cues) played on the actor's
// soldier, through the game's own code.
void DirectorUi::DrawStage(uint64_t soldier, const std::string& name) {
  const StageNow stage = host_->StageState();
  if (!stage.can) return;
  if (stage.serial != stage_serial_) {
    stage_serial_ = stage.serial;
    if (!stage.note.empty()) Notify(stage.note, stage.failed ? 2 : 1);
  }
  ImDrawList* list = ImGui::GetWindowDrawList();
  const bool open = settings_.perform_open;
  const std::vector<StageCue> cues = stage.ready ? host_->StageCues() : std::vector<StageCue>{};
  const std::string aside = open || !stage.ready ? std::string() : std::to_string(cues.size()) + " cues";
  cues_at_ = Rect{};
  if (FoldSection("Perform", open, aside, &perform_at_)) {
    Settings settings = settings_;
    settings.perform_open = !open;
    ChangeSettings(settings);
  }
  const ImVec2 at = ImGui::GetCursorScreenPos();
  if (!open) {
    // Folded, Stop is still there while he performs: it is the one thing of it wanted at once.
    if (host_->Performing(soldier)) {
      if (TextButton("##stop-cue", "Stop performing", ImVec2(at.x, at.y), ImVec2(at.x + row_width_, at.y + px(28)),
                     "Ends what " + name + " is performing: he stands as he did") &&
          !stage.busy) {
        host_->StageStop(soldier);
      }
      ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(36)));
      ImGui::Dummy(ImVec2(row_width_, 0));
    }
    return;
  }
  if (!stage.ready) {
    const char* label = stage.scanning ? "Reading the level's cues..." : "Read the level's cues";
    if (TextButton("##read-cues", label, ImVec2(at.x, at.y + px(4)), ImVec2(at.x + row_width_, at.y + px(34)),
                   "Finds the performances this level has ready (a few seconds)") &&
        !stage.scanning) {
      host_->StageRefresh();
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(42)));
    ImGui::Dummy(ImVec2(row_width_, 0));
    return;
  }
  // Short of the Read again at its right end, which it ran into at a narrow panel.
  DrawTextFit(list, fonts_.caption, ImVec2(at.x, at.y + px(2)),
              row_width_ - TextWidth(fonts_.caption, "Read again") - px(18), color::kTextFaint,
              std::to_string(cues.size()) + " cues: click to play, + for the timeline");
  if (CaptionButton("##cues-again", "Read again", ImVec2(at.x + row_width_, at.y - px(2)),
                    "Reads the level's soldiers and cues again, after the level changed")) {
    host_->StageRefresh();
  }
  // Stop is there only while he performs: a cue that loops plays until it is ended, one that plays
  // once for as long as it is.
  float top = px(24);
  if (host_->Performing(soldier)) {
    if (TextButton("##stop-cue", "Stop performing", ImVec2(at.x, at.y + top), ImVec2(at.x + row_width_, at.y + top + px(28)),
                   "Ends what " + name + " is performing: he stands as he did") &&
        !stage.busy) {
      host_->StageStop(soldier);
    }
    top += px(36);
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + top));
  const float row = px(26);
  const float height = std::min(static_cast<float>(cues.size()) * row, px(26) * 9) + px(4);
  {
    const ImVec2 list_at = ImGui::GetCursorScreenPos();
    cues_at_ = Rect{list_at.x, list_at.y, row_width_, height};
  }
  ImGui::BeginChild("##cues", ImVec2(row_width_, height), false);
  ImDrawList* rows = ImGui::GetWindowDrawList();
  const float plus = px(24);
  NameCues(cues);
  for (size_t i = 0; i < cues.size(); ++i) {
    const std::string shown = TitleOf(cues[i].name);
    const std::string length = CueLength(cues[i]);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float right = p.x + row_width_ - px(4) - plus - px(4);
    ImGui::PushID(static_cast<int>(i));
    if (TextButton("##cue", "", p, ImVec2(right, p.y + row - px(2)), cues[i].name) && !stage.busy) {
      host_->StageCue(soldier, i);
    }
    // Its name, and how long it plays at the right end of its row.
    const float length_width = length.empty() ? 0.0f : TextWidth(fonts_.caption, length) + px(10);
    DrawTextFit(rows, fonts_.body, ImVec2(p.x + px(10), p.y + std::round((row - px(2) - fonts_.body->FontSize) * 0.5f)),
                right - p.x - px(18) - length_width, color::kText, shown);
    if (!length.empty()) {
      rows->AddText(fonts_.caption, fonts_.caption->FontSize,
                    ImVec2(right - length_width, p.y + std::round((row - px(2) - fonts_.caption->FontSize) * 0.5f)),
                    color::kTextFaint, length.c_str());
    }
    if (IconButton("##to-timeline", Icon::Plus, ImVec2(right + px(4), p.y + std::round((row - px(2) - plus) * 0.5f)), plus,
                   "Put this on " + name + "'s track at the playhead: it plays when the film does", {})) {
      AddClip(actor_, cues[i]);
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + row));
  }
  ImGui::Dummy(ImVec2(0, 0));
  ImGui::EndChild();
  ImGui::Dummy(ImVec2(row_width_, px(6)));
}

// The level's animation clips, on the Actor page: how many there are and the way to the browser,
// where they are searched, chosen, played on the actor and put on his track.
void DirectorUi::DrawAnimations() {
  RefreshClips();
  if (!anims_.can_read) return;
  ImDrawList* list = ImGui::GetWindowDrawList();
  Section("Animations", false);
  const ImVec2 at = ImGui::GetCursorScreenPos();
  list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(at.x, at.y + px(2)), color::kTextFaint, ClipStatus().c_str());
  if (anims_.read && !anims_.reading &&
      CaptionButton("##find-again", "Find again", ImVec2(at.x + row_width_, at.y - px(2)),
                    "Reads the level's clips again, after the level changed")) {
    ReadClipsAgain();
  }
  const float button_y = at.y + px(24);
  const Action* browse = FindAction("animations");
  if (TextButton("##browse", browser_open_ ? "Close the animation browser" : "Open the animation browser",
                 ImVec2(at.x, button_y), ImVec2(at.x + row_width_, button_y + px(30)),
                 browse ? browse->title : std::string())) {
    RunAction("animations");
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x, button_y + px(38)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  if (browser_chosen_.id != 0) {
    InfoRow("Chosen clip", TitleOf(browser_chosen_.name));
    std::string length = ClipLengthText(browser_chosen_.sixtieths);
    if (length.empty()) length = ClipLength(browser_chosen_.frames, browser_chosen_.fps);
    if (!length.empty()) InfoRow("Length", length);
  }
}

void DirectorUi::DrawProperties() {
  const Rect& panel = layout_.right;
  if (panel.w <= 0 || panel.h <= 0) return;
  PanelBody(ImGui::GetWindowDrawList(), panel, false);

  // The page strip stays put; the page under it scrolls.
  const float pad = px(14);
  const float strip_y = panel.y + px(12);
  const float strip = PageStrip(ImVec2(panel.x + pad, strip_y), panel.w - pad * 2);
  const float top = strip_y + strip + px(4);
  if (panel.bottom() - top < px(40)) return;

  // A page just chosen comes in from the side of its tab, fading up, over a fifth of a second.
  if (page_ != shown_page_) {
    page_from_ = static_cast<int>(page_) > static_cast<int>(shown_page_) ? 1.0f : -1.0f;
    shown_page_ = page_;
    page_in_ = settings_.motion ? 0.0f : 1.0f;
  }
  page_in_ = std::min(1.0f, page_in_ + std::max(0.0f, in_->dt) / 0.2f);

  ImGui::SetCursorScreenPos(ImVec2(panel.x + Pixel(), top));   // clear of the seam
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
  ImGui::BeginChild("##properties", ImVec2(panel.w - Pixel(), panel.bottom() - top), false);
  ImDrawList* page_list = ImGui::GetWindowDrawList();
  const int page_first = page_list->VtxBuffer.Size;
  row_width_ = panel.w - Pixel() - pad * 2 - (ImGui::GetScrollMaxY() > 0 ? ImGui::GetStyle().ScrollbarSize : 0.0f);
  ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x + pad, ImGui::GetCursorScreenPos().y + px(10)));
  ImGui::BeginGroup();
  ImGui::PushID(static_cast<int>(page_));
  DrawPage(page_);
  ImGui::PopID();
  ImGui::Dummy(ImVec2(row_width_, px(16)));
  ImGui::EndGroup();
  if (page_in_ < 1.0f) {
    const float shown = EaseOut(page_in_);
    Shift(page_list, page_first, ImVec2(std::round((1.0f - shown) * px(16) * page_from_), 0));
    Fade(page_list, page_first, shown);
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();
}

// --- timeline --------------------------------------------------------------------------------

void DirectorUi::DrawTimeline() {
  const Rect& area = layout_.timeline;
  if (area.h <= 0) return;
  ImDrawList* list = ImGui::GetWindowDrawList();
  const Shot& shot = doc_->shot();
  const int fps = std::max(1, doc_->film().fps);
  list->AddRectFilled(Min(area), Max(area), color::kInset);

  // Transport strip: stays when the timeline is collapsed. It is a bar like the one at the
  // top: shaded, with a seam above it and light caught along its upper edge.
  const float strip = std::min(px(40), area.h);
  FillV(list, Min(area), ImVec2(area.right(), area.y + strip), color::kBarTop, color::kBarBottom);
  HLine(list, area.x, area.right(), area.y, color::kSeam);
  HLine(list, area.x, area.right(), area.y + Pixel(), Hex(0xFFFFFF, 14));
  const float button = px(28);
  const float by = area.y + std::round((strip - button) * 0.5f);
  float x = area.x + px(10);
  const bool moving = doc_->playing();
  const GroupButton transport[] = {{"to-start", Icon::ToStart},
                                   {"step-back", Icon::StepBack},
                                   {"play", moving ? Icon::Pause : Icon::Play, moving},
                                   {"step-forward", Icon::StepForward},
                                   {"to-end", Icon::ToEnd}};
  x += ButtonGroup(ImVec2(x, by), px(31), button, transport, 5) + px(14);

  // The timecode: where the playhead is, in the same well and type as the length beside it, amber
  // as the playhead is. Its digits keep their places while it runs.
  {
    const std::string now = FormatTimecode(doc_->playhead(), fps);
    const float well_w = std::max(DigitsWidth(fonts_.body, now), TextWidth(fonts_.body, "00:00:00:00")) + px(18);
    const ImVec2 well_min(x, by);
    const ImVec2 well_max(x + well_w, by + button);
    Recessed(list, well_min, well_max, px(5), color::kInset);
    DrawDigits(list, fonts_.body,
               ImVec2(std::round(x + (well_w - DigitsWidth(fonts_.body, now)) * 0.5f),
                      std::round(by + (button - fonts_.body->FontSize) * 0.5f)),
               color::Accent(), now);
    x += well_w + px(10);
  }

  // The length, typed as timecode, frames or seconds.
  {
    const char* of = "of";
    list->AddText(fonts_.caption, fonts_.caption->FontSize,
                  ImVec2(x, area.y + std::round((strip - fonts_.caption->FontSize) * 0.5f)), color::kTextFaint, of);
    x += TextWidth(fonts_.caption, of) + px(8);
    if (!length_active_) strncpy_s(length_text_, FormatTimecode(shot.length, fps).c_str(), _TRUNCATE);
    const float width = TextWidth(fonts_.body, "00:00:00:00") + px(18);
    const ImVec2 well_min(x, by);
    const ImVec2 well_max(x + width, by + button);
    Recessed(list, well_min, well_max, px(5),
             length_active_ || ImGui::IsMouseHoveringRect(well_min, well_max) ? color::kInsetHover : color::kInset);
    ImGui::SetCursorScreenPos(well_min);
    PushWellStyle(px(8), button);
    ImGui::PushStyleColor(ImGuiCol_Text, color::kTextDim);
    ImGui::SetNextItemWidth(width);
    ImGui::InputText("##length", length_text_, sizeof(length_text_), ImGuiInputTextFlags_AutoSelectAll);
    ImGui::PopStyleColor();
    PopWellStyle();
    length_active_ = ImGui::IsItemActive();
    if (length_active_) FocusRim(list, well_min, well_max, px(5));
    if (ImGui::IsItemHovered() && !length_active_) Tooltip("Length of the film: timecode, frames (600) or seconds (10.0)", {});
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      int64_t frames = 0;
      int last_key = -1;
      for (const Item& item : shot.items) {
        if (!item.keys.empty()) last_key = std::max(last_key, item.keys.back());
      }
      if (!ParseTimecode(length_text_, fps, &frames) || frames < 1 || frames > static_cast<int64_t>(fps) * 60 * 60) {
        Notify("That is not a length. Type timecode (00:00:10:00), frames (600) or seconds (10.0).", 2);
      } else if (frames <= last_key) {
        Notify("A key is at " + FormatTimecode(last_key, fps) + ". Move or remove it first.", 2);
      } else if (frames != shot.length) {
        doc_->EditShot("Change length")->length = static_cast<int>(frames);
        doc_->SetPlayhead(doc_->playhead());
      }
    }
    x += width + px(14);
  }

  // The playback speed (host_timescale): the camera's path, the actors and the world together.
  {
    constexpr int kCount = static_cast<int>(sizeof(kSpeeds) / sizeof(kSpeeds[0]));
    GroupButton speeds[kCount];
    for (int i = 0; i < kCount; ++i) {
      speeds[i] = GroupButton{kSpeeds[i].action, Icon::Play, std::fabs(doc_->speed() - kSpeeds[i].speed) < 1e-3f};
      speeds[i].label = kSpeeds[i].label;
    }
    const float cell = std::max(px(38), TextWidth(fonts_.caption, "0.25\xC3\x97") + px(12));
    if (x + cell * kCount < area.right() - px(10)) x += ButtonGroup(ImVec2(x, by), cell, button, speeds, kCount) + px(14);
  }

  // AE-style RAM Preview controls: Cache / Stop, Cached toggle pill, and Clear button.
  const RamPreviewNow ram = host_->RamPreviewState();
  if (ram.can) {
    char cache_label[48];
    if (ram.snap.caching) {
      const int pct = ram.snap.total_frames > 0
                          ? static_cast<int>(std::lround(100.0 * static_cast<double>(ram.snap.cached_frames) /
                                                         static_cast<double>(ram.snap.total_frames)))
                          : 0;
      std::snprintf(cache_label, sizeof(cache_label), "Stop %d%%", std::clamp(pct, 0, 100));
    } else if (ram.snap.has_frames() && ram.snap.stale) {
      std::snprintf(cache_label, sizeof(cache_label), "Recache");
    } else {
      std::snprintf(cache_label, sizeof(cache_label), "Cache");
    }
    const float cache_w = px(28) + TextWidth(fonts_.caption, cache_label);
    if (x + cache_w < area.right() - px(10)) {
      const ImVec2 cmin(x, by);
      const ImVec2 cmax(x + cache_w, by + button);
      ImGui::SetCursorScreenPos(cmin);
      const bool clicked = ImGui::InvisibleButton("##ram-cache", ImVec2(cache_w, button));
      const bool hovered = ImGui::IsItemHovered();
      const bool held = ImGui::IsItemActive();
      SoftShadow(list, cmin, cmax, px(5), px(2), 100u);
      ButtonFace(list, cmin, cmax, px(5),
                 held ? Face::Held : ram.snap.caching ? Face::On : hovered ? Face::Hover : Face::Rest);
      const float nudge = held ? Pixel() : 0.0f;
      const ImVec2 icon_c(cmin.x + px(13), cmin.y + button * 0.5f + nudge);
      if (ram.snap.caching) {
        DrawIcon(list, Icon::Stop, icon_c, px(10), color::kText);
      } else {
        list->AddCircleFilled(icon_c, px(3.8f),
                              ram.snap.stale ? IM_COL32(235, 175, 60, 255) : IM_COL32(52, 199, 89, 255), 14);
      }
      list->AddText(fonts_.caption, fonts_.caption->FontSize,
                    ImVec2(cmin.x + px(22), cmin.y + std::round((button - fonts_.caption->FontSize) * 0.5f) + nudge),
                    color::kText, cache_label);
      if (hovered) {
        const Action* act = FindAction("ram-preview");
        Tooltip(ram.snap.caching ? "Stop caching RAM preview"
                                 : "Cache RAM preview for instant locked-FPS scrubbing and playback",
                act ? ShortcutText(*act) : std::string("Shift+Space"));
      }
      NoteBox("ram-cache");
      if (clicked) ToggleRamPreviewCache();
      x += cache_w + px(6);
    }

    if (ram.snap.has_frames() && !ram.snap.caching) {
      const char* mode_label = ram.snap.stale ? "Stale" : ram.enabled ? "Cached" : "Live";
      const float mode_w = px(28) + TextWidth(fonts_.caption, mode_label);
      if (x + mode_w + px(32) < area.right() - px(10)) {
        const ImVec2 mmin(x, by);
        const ImVec2 mmax(x + mode_w, by + button);
        ImGui::SetCursorScreenPos(mmin);
        const bool clicked = ImGui::InvisibleButton("##ram-mode", ImVec2(mode_w, button));
        const bool hovered = ImGui::IsItemHovered();
        const bool held = ImGui::IsItemActive();
        SoftShadow(list, mmin, mmax, px(5), px(2), 90u);
        ButtonFace(list, mmin, mmax, px(5),
                   held ? Face::Held : (ram.enabled && !ram.snap.stale) ? Face::On : hovered ? Face::Hover : Face::Rest);
        const float nudge = held ? Pixel() : 0.0f;
        const ImU32 dot = ram.snap.stale ? IM_COL32(235, 175, 60, 235)
                                         : ram.enabled ? IM_COL32(52, 199, 89, 255) : color::kTextFaint;
        list->AddCircleFilled(ImVec2(mmin.x + px(12), mmin.y + button * 0.5f + nudge), px(3.5f), dot, 14);
        list->AddText(fonts_.caption, fonts_.caption->FontSize,
                      ImVec2(mmin.x + px(21), mmin.y + std::round((button - fonts_.caption->FontSize) * 0.5f) + nudge),
                      ram.enabled && !ram.snap.stale ? color::kText : color::kTextDim, mode_label);
        if (hovered) {
          char tip[160];
          const double mb = static_cast<double>(ram.snap.bytes_used) / (1024.0 * 1024.0);
          std::snprintf(tip, sizeof(tip), "%s (%d frames, %ux%u, %.0f MB). Click to toggle cached vs live game view.",
                        ram.snap.stale ? "Cache is out of date after film edits" : "RAM preview ready",
                        ram.snap.cached_frames, ram.snap.width, ram.snap.height, mb);
          Tooltip(tip, {});
        }
        NoteBox("ram-mode");
        if (clicked) host_->SetRamPreviewEnabled(!ram.enabled);
        x += mode_w + px(4);

        const float clear_w = px(26);
        const ImVec2 xmin(x, by);
        const ImVec2 xmax(x + clear_w, by + button);
        ImGui::SetCursorScreenPos(xmin);
        const bool clear_clicked = ImGui::InvisibleButton("##ram-clear", ImVec2(clear_w, button));
        const bool clear_hov = ImGui::IsItemHovered();
        const bool clear_held = ImGui::IsItemActive();
        SoftShadow(list, xmin, xmax, px(5), px(2), 80u);
        ButtonFace(list, xmin, xmax, px(5), clear_held ? Face::Held : clear_hov ? Face::Hover : Face::Rest);
        const float cx = (xmin.x + xmax.x) * 0.5f;
        const float cy = (xmin.y + xmax.y) * 0.5f + (clear_held ? Pixel() : 0.0f);
        const float arm = px(3.5f);
        const ImU32 xcol = clear_hov ? color::kText : color::kTextDim;
        list->AddLine(ImVec2(cx - arm, cy - arm), ImVec2(cx + arm, cy + arm), xcol, px(1.3f));
        list->AddLine(ImVec2(cx - arm, cy + arm), ImVec2(cx + arm, cy - arm), xcol, px(1.3f));
        if (clear_hov) Tooltip("Clear RAM preview cache", {});
        NoteBox("ram-clear");
        if (clear_clicked) {
          host_->ClearRamPreview();
          Notify("RAM preview cache cleared.");
        }
        x += clear_w + px(10);
      }
    }
  }

  const float body_top = area.y + strip;
  const float body_height = area.h - strip;
  if (body_height < px(40)) return;

  // Tracks.
  const float header = layout_.left.w > 0 ? layout_.left.w : px(230);
  const float ruler = px(24);
  const float lane_x = area.x + header + px(12);
  const float lane_w = std::max(px(40), area.right() - px(18) - lane_x);
  const float length = static_cast<float>(std::max(1, shot.length - 1));
  const auto time_x = [&](double frame) { return std::round(lane_x + lane_w * static_cast<float>(frame) / length); };
  const auto frame_x = [&](int frame) { return time_x(static_cast<double>(frame)); };
  const auto x_frame = [&](float mouse_x) {
    return std::max(0, std::min(shot.length - 1, static_cast<int>(std::round((mouse_x - lane_x) / lane_w * length))));
  };

  // The track names stand on a panel; the lanes lie below it, in the well, with the strip
  // above and the names beside them throwing a little shadow in.
  FillV(list, ImVec2(area.x, body_top), ImVec2(area.x + header, area.bottom()), color::kPanelTop, color::kPanelBottom);
  FillV(list, ImVec2(area.x + header, body_top), ImVec2(area.right(), body_top + ruler), Hex(0x1E1E1E), color::kBase);
  HLine(list, area.x, area.right(), body_top, color::kSeam);
  EdgeShadow(list, ImVec2(area.x, body_top + Pixel()), ImVec2(area.right(), body_top + px(7)), Side::Top, 70);
  HLine(list, area.x, area.right(), body_top + ruler, color::kSeam);
  VLine(list, area.x + header, body_top, area.bottom(), color::kSeam);
  VLine(list, area.x + header - Pixel(), body_top, area.bottom(), Hex(0xFFFFFF, 9));

  // Moveable workspace In/Out bar along the foot of the ruler: defines the loop region (auto-loops
  // at Out -> In), the RAM Preview work area, and the custom export stretch. Drag either end-cap
  // to move In or Out, drag the bottom bar to slide the whole range, or press I / O at the playhead.
  int workspace_guide_a = -1;
  int workspace_guide_b = -1;
  bool workspace_owned_mouse = false;
  {
    const bool custom = settings_.video.range == ExportRange::Custom;
    const ExportBand band =
        BandOf(settings_.video, PlanExport(settings_.video, ExportSourceNow()), shot.length, export_open_);
    const bool shown = band.shown && (export_open_ || custom);
    const int max_frame = std::max(1, shot.length - 1);
    const int cur_in = shown ? std::clamp(band.first, 0, max_frame - 1) : 0;
    const int cur_out = shown ? std::clamp(band.last, cur_in + 1, max_frame) : max_frame;
    const float x0 = frame_x(cur_in);
    const float x1 = std::max(x0 + px(4), frame_x(cur_out));
    const float top = body_top + Pixel();
    const float bottom = body_top + ruler;
    const float hit_half = px(6.5f);
    const float bar_h = px(7.0f);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool in_ruler_y = mouse.y >= body_top && mouse.y <= bottom;
    const float cur_head_x = time_x(doc_->time());
    const bool on_playhead_cap = in_ruler_y && mouse.y < bottom - bar_h && std::fabs(mouse.x - cur_head_x) <= px(6.0f);
    const bool on_left = in_ruler_y && !on_playhead_cap && std::fabs(mouse.x - x0) <= hit_half;
    const bool on_right = in_ruler_y && !on_playhead_cap && std::fabs(mouse.x - x1) <= hit_half && !on_left;
    const bool on_bar = shown && mouse.y >= bottom - bar_h && mouse.y <= bottom &&
                        mouse.x > x0 + hit_half && mouse.x < x1 - hit_half;

    // Begin drag on left handle, right handle, or bar body (also allows pulling In/Out from timeline edges).
    if (workspace_drag_ == 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemActive()) {
      if (on_left) {
        workspace_drag_ = 1;
        workspace_drag_in_ = cur_in;
        workspace_drag_out_ = cur_out;
      } else if (on_right) {
        workspace_drag_ = 2;
        workspace_drag_in_ = cur_in;
        workspace_drag_out_ = cur_out;
      } else if (on_bar) {
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
          ClearWorkspace();
          workspace_owned_mouse = true;
        } else {
          workspace_drag_ = 3;
          workspace_drag_grab_ = x_frame(mouse.x);
          workspace_drag_in_ = cur_in;
          workspace_drag_out_ = cur_out;
        }
      }
    }

    if (workspace_drag_ != 0) {
      workspace_owned_mouse = true;
      const int f = x_frame(mouse.x);
      int next_in = settings_.video.range == ExportRange::Custom ? settings_.video.in : workspace_drag_in_;
      int next_out = settings_.video.range == ExportRange::Custom ? settings_.video.out : workspace_drag_out_;
      if (workspace_drag_ == 1) {
        next_out = std::clamp(workspace_drag_out_, 1, max_frame);
        next_in = std::clamp(f, 0, next_out - 1);
        workspace_guide_a = next_in;
      } else if (workspace_drag_ == 2) {
        next_in = std::clamp(workspace_drag_in_, 0, max_frame - 1);
        next_out = std::clamp(f, next_in + 1, max_frame);
        workspace_guide_a = next_out;
      } else if (workspace_drag_ == 3) {
        const int span = std::max(1, workspace_drag_out_ - workspace_drag_in_);
        const int delta = f - workspace_drag_grab_;
        next_in = std::clamp(workspace_drag_in_ + delta, 0, std::max(0, max_frame - span));
        next_out = std::min(max_frame, next_in + span);
        workspace_guide_a = next_in;
        workspace_guide_b = next_out;
      }
      settings_.video.range = ExportRange::Custom;
      settings_.video.in = next_in;
      settings_.video.out = next_out;
      SyncWorkspaceLoop();
      ImGui::SetMouseCursor(workspace_drag_ == 3 ? ImGuiMouseCursor_Hand : ImGuiMouseCursor_ResizeEW);
      if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        workspace_drag_ = 0;
        ChangeSettings(settings_);
      }
    } else if (on_left || on_right || on_bar) {
      workspace_owned_mouse = true;
      ImGui::SetMouseCursor(on_bar ? ImGuiMouseCursor_Hand : ImGuiMouseCursor_ResizeEW);
    }

    // Recompute drawn coordinates after any live drag update so the bar moves with 0-frame lag.
    const bool draw_shown = settings_.video.range == ExportRange::Custom || (export_open_ && band.shown);
    if (draw_shown) {
      const int d_in = settings_.video.range == ExportRange::Custom
                           ? std::clamp(settings_.video.in, 0, max_frame - 1)
                           : cur_in;
      const int d_out = settings_.video.range == ExportRange::Custom
                            ? std::clamp(settings_.video.out, d_in + 1, max_frame)
                            : cur_out;
      const float dx0 = frame_x(d_in);
      const float dx1 = std::max(dx0 + px(4), frame_x(d_out));
      const ImU32 shade = Hex(0x000000, 90);
      if (dx0 > lane_x) list->AddRectFilled(ImVec2(lane_x, top), ImVec2(dx0, bottom), shade);
      if (dx1 < lane_x + lane_w) list->AddRectFilled(ImVec2(dx1, top), ImVec2(lane_x + lane_w, bottom), shade);
      const ImU32 accent = color::Accent();
      const bool bar_hot = workspace_drag_ == 3 || on_bar;
      const bool left_hot = workspace_drag_ == 1 || on_left;
      const bool right_hot = workspace_drag_ == 2 || on_right;
      list->AddRectFilled(ImVec2(dx0, bottom - px(5.5f)), ImVec2(dx1, bottom - Pixel()),
                          WithAlpha(accent, bar_hot ? 220u : (band.ok || settings_.video.range == ExportRange::Custom) ? 160u : 80u));
      const float cap = std::max(2.0f, px(3));
      const ImU32 left_col = left_hot ? Blend(accent, IM_COL32_WHITE, 0.45f) : accent;
      const ImU32 right_col = right_hot ? Blend(accent, IM_COL32_WHITE, 0.45f) : accent;
      list->AddRectFilled(ImVec2(dx0 - Pixel(), top), ImVec2(dx0 + cap, bottom), left_col, px(1.5f));
      list->AddRectFilled(ImVec2(dx1 - cap, top), ImVec2(dx1 + Pixel(), bottom), right_col, px(1.5f));
      // Subtle inward bracket tabs at the foot of each handle so users immediately recognize them as draggable.
      list->AddRectFilled(ImVec2(dx0, bottom - px(9)), ImVec2(dx0 + px(6), bottom - Pixel()), left_col, px(1.5f));
      list->AddRectFilled(ImVec2(dx1 - px(6), bottom - px(9)), ImVec2(dx1, bottom - Pixel()), right_col, px(1.5f));
      boxes_["workspace-in"] = Rect{dx0 - hit_half, top, hit_half * 2.0f, bottom - top};
      boxes_["workspace-out"] = Rect{dx1 - hit_half, top, hit_half * 2.0f, bottom - top};
      boxes_["workspace-bar"] = Rect{dx0 + hit_half, bottom - bar_h, std::max(0.0f, dx1 - dx0 - hit_half * 2.0f), bar_h};
      if (left_hot || right_hot || bar_hot) {
        char tip[160];
        const double dur = static_cast<double>(d_out - d_in) / static_cast<double>(fps);
        std::snprintf(tip, sizeof(tip), "Workspace %s - %s (%.2f s · auto-loops). Drag handles, slide bar, or double-click to clear.",
                      FormatTimecode(d_in, fps).c_str(), FormatTimecode(d_out, fps).c_str(), dur);
        Tooltip(tip, left_hot ? "I" : right_hot ? "O" : "");
      }
    } else if (on_left || on_right) {
      // Subtle hover hint at the timeline edges when no custom workspace is set yet.
      const ImU32 accent = WithAlpha(color::Accent(), 200u);
      const float hx = on_left ? lane_x : lane_x + lane_w;
      list->AddRectFilled(ImVec2(hx - px(2), top), ImVec2(hx + px(2), bottom), accent, px(1.5f));
      Tooltip(on_left ? "Drag to set workspace In (auto-loops at Out)" : "Drag to set workspace Out (auto-loops to In)",
              on_left ? "I" : "O");
    }
  }

  // AE-style green/amber RAM preview cache bar along the top edge of the timeline ruler.
  if (ram.can && (ram.snap.has_frames() || ram.snap.caching)) {
    const float bar_top = body_top + Pixel();
    const float bar_bottom = body_top + px(4.5f);
    const ImU32 bar_col = ram.snap.stale
                              ? IM_COL32(235, 175, 60, 180)
                              : ram.enabled ? IM_COL32(52, 199, 89, 240) : IM_COL32(52, 199, 89, 130);
    for (const FrameRange& r : ram.snap.ranges) {
      const float rx0 = std::max(lane_x, frame_x(r.first));
      const float rx1 = std::min(lane_x + lane_w, std::max(rx0 + px(2.5f), frame_x(r.last)));
      list->AddRectFilled(ImVec2(rx0, bar_top), ImVec2(rx1, bar_bottom), bar_col);
    }
    if (ram.snap.caching && ram.snap.frontier_frame >= 0) {
      const float fx = std::clamp(frame_x(ram.snap.frontier_frame), lane_x, lane_x + lane_w);
      list->AddRectFilled(ImVec2(fx - Pixel(), bar_top), ImVec2(fx + px(2), body_top + px(8)),
                          IM_COL32(160, 255, 185, 255));
    }
  }

  // Ruler: labels at a step that keeps them apart.
  {
    const float per_frame = lane_w / length;
    // Whole seconds unless the film is short enough to show single frames.
    const int steps[] = {1, 2, 5, 10, fps, fps * 2, fps * 5, fps * 10, fps * 30, fps * 60, fps * 300};
    int step = steps[10];
    const bool show_frames = static_cast<float>(fps) * per_frame >= px(360);
    for (const int candidate : steps) {
      if (candidate < fps && !show_frames) continue;
      if (candidate > 0 && static_cast<float>(candidate) * per_frame >= px(64)) {
        step = candidate;
        break;
      }
    }
    const int minor = step % 4 == 0 && static_cast<float>(step / 4) * per_frame >= px(7) ? step / 4 : step % 2 == 0 ? step / 2 : step;
    for (int frame = 0; frame < shot.length; frame += std::max(1, minor)) {
      const bool major = frame % step == 0;
      const float tx = frame_x(frame);
      VLine(list, tx, body_top + ruler - (major ? px(9) : px(4)), body_top + ruler, major ? color::kLineStrong : color::kLine);
      if (major && tx < lane_x + lane_w - px(30)) {
        char label[24];
        if (step % fps == 0) {
          std::snprintf(label, sizeof(label), "%d s", frame / fps);
        } else {
          std::snprintf(label, sizeof(label), "%d:%02d", frame / fps, frame % fps);
        }
        list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(tx + px(5), body_top + px(3)), color::kTextFaint, label);
      }
    }
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(area.x + px(14), body_top + px(5)), color::kTextFaint, "Tracks");

    // Scrub by dragging in the ruler (yields when a workspace In/Out handle or bar is grabbed).
    if (!workspace_owned_mouse) {
      ImGui::SetCursorScreenPos(ImVec2(area.x + header, body_top));
      ImGui::InvisibleButton("##ruler", ImVec2(area.w - header, ruler));
      if (ImGui::IsItemActive()) {
        scrubbing_ = true;
        StopPlayback();
        doc_->SetPlayhead(x_frame(ImGui::GetIO().MousePos.x));
      }
      if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    }
  }

  // Rows scroll; the ruler does not.
  const float rows_top = body_top + ruler + Pixel();   // below the ruler's seam
  const float rows_height = area.bottom() - rows_top;
  ImGui::SetCursorScreenPos(ImVec2(area.x, rows_top));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
  ImGui::BeginChild("##tracks", ImVec2(area.w, rows_height), false);
  ImDrawList* rows = ImGui::GetWindowDrawList();
  const float row = px(30);
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const Item* in_use = Camera();

  const auto over_eye = [&](ImVec2 at) {
    return mouse.x >= at.x + header - px(28) && mouse.x < at.x + header - px(6);
  };
  const auto toggle_eye = [&](const Item& item) {
    if (Item* edit = doc_->EditItem(item.id, item.hidden ? "Show track" : "Hide track")) {
      edit->hidden = !edit->hidden;
      if (item.kind == ItemKind::Actor) host_->Recast();
    }
  };
  const auto draw_eye = [&](const Item& item, ImVec2 at, bool hovered) {
    const bool over = hovered && over_eye(at);
    boxes_["track-visible:" + std::to_string(item.id)] = Rect{at.x + header - px(28), at.y, px(22), row};
    DrawIcon(rows, item.hidden ? Icon::EyeOff : Icon::Eye, ImVec2(at.x + header - px(17), at.y + row * 0.5f),
             px(15), over ? color::kText : item.hidden ? Hex(0xE39065) : color::kTextDim);
    if (over) {
      if (item.kind == ItemKind::Light) Tooltip(item.hidden ? "Enable light keys" : "Return light to level control", {});
      else if (item.kind == ItemKind::Vehicle) Tooltip(item.hidden ? "Show vehicle and its explosions" : "Hide vehicle and its explosions", {});
      else Tooltip(item.hidden ? "Show track" : "Hide track", {});
    }
  };

  // The cameras' tracks here, the lights' (lights_ui.cpp) after the actors', in the outliner's order:
  // their keys are picked, dragged and swept alike. A light is never selected, as the picture is seen
  // through the selected camera: a click on its track shows it on the Light page instead.
  const auto keyed_track = [&](const Item& item) {
    const bool light = item.kind == ItemKind::Light;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool current = light ? item.id == light_ : in_use && item.id == in_use->id;
    ImGui::PushID(item.id);
    if (ImGui::InvisibleButton("##head", ImVec2(header, row))) {
      if (over_eye(at)) toggle_eye(item);
      else if (light) {
        light_ = item.id;
        page_ = Page::Light;
        panels_.right = true;
      } else {
        doc_->Select(item.id);
      }
    }
    const bool head_hovered = ImGui::IsItemHovered();
    ImGui::SameLine(0, 0);
    ImGui::InvisibleButton("##lane", ImVec2(area.w - header, row));
    const bool lane_hovered = ImGui::IsItemHovered();
    // The key under the pointer, if any: it can be picked up and dragged to a new time.
    int under = -1;
    if (lane_hovered || ImGui::IsItemActivated()) {
      float best = px(7);
      for (const int key : item.keys) {
        const float distance = std::fabs(frame_x(key) - mouse.x);
        if (distance <= best) {
          best = distance;
          under = key;
        }
      }
    }
    // Wait for release before seeking. Drags and sweeps leave the playhead alone.
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemActivated()) {
      if (light) {
        light_ = item.id;
      } else {
        doc_->Select(item.id);
      }
      drag_item_ = 0;
      lane_sweep_item_ = 0;
      if (under >= 0) {
        // One of the picked keys keeps the others picked, so that they can be moved together.
        key_press_picked_ = Picked(key_picks_, item.id, under);
        key_seek_ = !io.KeyCtrl && !io.KeyShift;
        key_press_moved_ = false;
        if (!key_press_picked_ || io.KeyCtrl || io.KeyShift) {
          PickKey(item.id, item.keys, under, io.KeyCtrl, io.KeyShift);
        } else {
          PickedAKey();
        }
        if (Picked(key_picks_, item.id, under)) {   // not a key Ctrl has just let go
          drag_item_ = item.id;
          drag_key_ = under;
          // A key is caught a few pixels to either side of it: it moves by as much as the pointer
          // does from here on, and not at all for a click.
          key_press_x_ = mouse.x;
          key_press_grab_ = x_frame(mouse.x) - under;
        }
      } else {
        lane_sweep_item_ = item.id;
        lane_sweep_x_ = mouse.x;
        lane_sweep_moved_ = false;
        sweep_beside_ = io.KeyCtrl && key_picks_.item == item.id ? key_picks_.frames : std::vector<int>();
      }
    }
    if (ImGui::IsItemActive()) {
      if (drag_item_ == item.id) {
        if (std::fabs(mouse.x - key_press_x_) >= px(3)) key_press_moved_ = true;
        if (key_press_moved_) {
          const int moved =
              doc_->MoveKeys(item.id, key_picks_.frames, x_frame(mouse.x) - key_press_grab_ - drag_key_, "drag-key");
          if (moved != 0) {
            ShiftPicks(&key_picks_, moved);
            drag_key_ += moved;
          }
        }
      } else if (lane_sweep_item_ == item.id) {
        if (std::fabs(mouse.x - lane_sweep_x_) >= px(4)) lane_sweep_moved_ = true;
        if (lane_sweep_moved_) {
          SweepKeys(&key_picks_, item.id, item.keys, x_frame(lane_sweep_x_), x_frame(mouse.x), sweep_beside_);
          if (key_picks_.frames.empty()) {
            key_focus_ = false;
          } else {
            PickedAKey();
          }
        }
      }
    }
    if (ImGui::IsItemDeactivated()) {
      if (drag_item_ == item.id) {
        doc_->EndGesture();
        // A click on one of several picked keys, not a drag: that one alone stays picked.
        if (!key_press_moved_ && key_seek_ && !io.KeyCtrl && !io.KeyShift) {
          if (key_press_picked_) PickKey(item.id, item.keys, drag_key_, false, false);
          if (!light && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
              !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left, px(3))) {
            StopPlayback();
            doc_->SetPlayhead(drag_key_);
          }
        }
        drag_item_ = 0;
      } else if (lane_sweep_item_ == item.id) {
        if (!lane_sweep_moved_) {
          StopPlayback();
          doc_->SetPlayhead(x_frame(mouse.x));
          ClearPicks(&key_picks_);
          key_focus_ = false;
        }
        lane_sweep_item_ = 0;
      }
    }
    const bool dragging = drag_item_ == item.id;
    const bool sweeping = lane_sweep_item_ == item.id && lane_sweep_moved_;
    if ((under >= 0 && lane_hovered && !sweeping) || dragging) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
      if (!dragging) {
        Tooltip(Picked(key_picks_, item.id, under) && key_picks_.frames.size() > 1
                    ? "Drag to move the picked keys in time"
                    : light ? "Click to pick this key, drag to move it in time"
                            : "Click to go to this key, drag to move it in time",
                {});
      }
    }
    ImGui::PopID();

    // The name plate, on the panel.
    RowPlate(rows, ImVec2(at.x + px(6), at.y + px(1)), ImVec2(at.x + header - px(6), at.y + row - px(1)), current,
             head_hovered || lane_hovered);
    TapeStrip(rows, ImVec2(at.x + px(14), at.y + px(8)), ImVec2(at.x + px(19), at.y + row - px(8)), Tape(item.tape), px(1.5f));
    DrawIcon(rows, light ? Icon::Light : Icon::Camera, ImVec2(at.x + px(34), at.y + row * 0.5f), px(15),
             current ? color::kText : color::kTextDim);
    DrawTextFit(rows, fonts_.body, ImVec2(at.x + px(50), at.y + std::round((row - fonts_.body->FontSize) * 0.5f)),
                header - px(84), item.hidden ? color::kTextFaint : current ? color::kText : Hex(0xC8C8C8), item.name);
    draw_eye(item, at, head_hovered);

    // The lane, in the well.
    const ImVec2 lane_min(area.x + header + Pixel(), at.y);
    const ImVec2 lane_max(area.right(), at.y + row);
    if (current) {
      rows->AddRectFilled(lane_min, lane_max, Hex(0x1D1D1D));
    } else if (head_hovered || lane_hovered) {
      rows->AddRectFilled(lane_min, lane_max, Hex(0x181818));
    }
    HLine(rows, lane_min.x, lane_max.x, at.y + row - Pixel(), Hex(0x0B0B0B));

    const float cy = at.y + row * 0.5f;
    if (light) {
      // When the film has the light on: a band in its tape from each key that switches it on to the
      // next key, a thin dark line while it is off; before its first key, nothing (the level's own).
      for (size_t i = 0; i < item.keys.size(); ++i) {
        const bool on = i >= item.switches.size() || item.switches[i] != 0;
        const float x0 = frame_x(item.keys[i]);
        const float x1 = i + 1 < item.keys.size() ? frame_x(item.keys[i + 1]) : lane_x + lane_w;
        if (on) {
          rows->AddRectFilled(ImVec2(x0, cy - px(4)), ImVec2(x1, cy + px(4)), Tape(item.tape, current ? 150u : 95u), px(2));
        } else {
          rows->AddRectFilled(ImVec2(x0, cy - px(1)), ImVec2(x1, cy + px(1)), Hex(0x3C3C3C), px(1));
        }
      }
      if (item.keys.empty() && (current || lane_hovered)) {
        rows->AddText(fonts_.caption, fonts_.caption->FontSize,
                      ImVec2(lane_x + px(4), at.y + std::round((row - fonts_.caption->FontSize) * 0.5f)), color::kTextFaint,
                      "No keys yet: On or Off at the playhead on the Light page. Until its first key it is as the level has it");
      }
    } else if (item.keys.size() >= 2) {
      // Where the camera moves: a band from its first key to its last.
      const float x0 = frame_x(item.keys.front());
      const float x1 = frame_x(item.keys.back());
      rows->AddRectFilled(ImVec2(x0, cy - px(2)), ImVec2(x1, cy + px(2)), Tape(item.tape, current ? 120u : 70u), px(2));
    }
    // What a sweep has covered so far.
    if (sweeping) {
      const ImVec2 sweep_min(std::max(lane_min.x, std::min(lane_sweep_x_, mouse.x)), at.y + px(3));
      const ImVec2 sweep_max(std::min(lane_max.x, std::max(lane_sweep_x_, mouse.x)), at.y + row - px(3));
      rows->AddRectFilled(sweep_min, sweep_max, WithAlpha(color::Accent(), 34), px(2));
      rows->AddRect(sweep_min, sweep_max, WithAlpha(color::Accent(), 150), px(2), 0, Pixel());
    }
    for (size_t k = 0; k < item.keys.size(); ++k) {
      const int key = item.keys[k];
      const bool here = key == doc_->playhead() && current;
      const bool picked = Picked(key_picks_, item.id, key);
      const bool lifted = dragging && picked;
      const float r = lifted || (key == under && lane_hovered && !sweeping) ? px(6.5f) : px(5.5f);
      const ImVec2 centre(frame_x(key), cy);
      if (picked) {
        // A picked key: a rim in the accent colour around it.
        const float rim = r + px(2.5f);
        rows->AddQuadFilled(ImVec2(centre.x, centre.y - rim), ImVec2(centre.x + rim, centre.y), ImVec2(centre.x, centre.y + rim),
                            ImVec2(centre.x - rim, centre.y), color::Accent());
      }
      // A light's key that switches it off is dark.
      const bool off = light && k < item.switches.size() && item.switches[k] == 0;
      KeyDiamond(rows, centre, r, here || lifted ? color::kText : off ? Hex(0x4A4A4A) : Tape(item.tape));
    }
  };
  for (const Item& item : shot.items) {
    if (item.kind == ItemKind::Camera) keyed_track(item);
  }

  // The actors' tracks: what each performs, and when (core/performance.h). A clip is a cue of the
  // level, or a clip of the animation browser; it plays when the film's time reaches it while the
  // film plays.
  snap_line_ = -1;         // the edge a dragged clip or walk lands on, drawn as a guide below
  int dropped_clip = -1;   // a clip of the browser let go on a row: its index in anims_.shown
  int dropped_on = 0;      // that row's actor
  int dropped_at = 0;      // the frame under the pointer
  for (const Item& item : shot.items) {
    if (item.kind != ItemKind::Actor) continue;
    const bool has_death = std::any_of(item.clips.begin(), item.clips.end(), DeathClip);
    const bool gait = std::any_of(item.walks.begin(), item.walks.end(), [](const Walk& w) { return !IsTake(w); });
    const bool open = open_tracks_.count(item.id) > 0;
    const auto actor_row = [&](bool death_row) {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      const bool current = picks_.count(item.id) > 0;
      ImGui::PushID(item.id);
      ImGui::PushID(death_row ? "death" : "body");
      const bool expandable = !death_row && (gait || has_death);
      // A folded actor owns all clips. Expansion moves deaths to their
      // own lane, using the same rule for drawing and pointer input.
      const auto on_row = [&](const Clip& clip) { return (open && DeathClip(clip)) == death_row; };
      const ImVec2 arrow_min(at.x + header - px(48), at.y), arrow_max(at.x + header - px(28), at.y + row);
      if (ImGui::InvisibleButton("##head", ImVec2(header, row))) {
        const ImVec2 m = ImGui::GetIO().MousePos;
        if (!death_row && over_eye(at)) toggle_eye(item);
        else if (expandable && m.x >= arrow_min.x && m.x < arrow_max.x) {
          if (open) {
            open_tracks_.erase(item.id);
          } else {
            open_tracks_.insert(item.id);
          }
        } else {
          PickActor(item.id, ImGui::GetIO().KeyCtrl);
        }
      }
      const bool head_hovered = ImGui::IsItemHovered();
      NoteBox(std::string(death_row ? "death-row:" : "track:") + std::to_string(item.id));
      if (expandable) boxes_["track-open:" + std::to_string(item.id)] = Rect{arrow_min.x, arrow_min.y, arrow_max.x - arrow_min.x, row};
      // A right click on his row opens his menu (actor_menu.cpp), as on him in the picture.
      const bool head_menu = ImGui::IsItemClicked(ImGuiMouseButton_Right);
      ImGui::SameLine(0, 0);
      ImGui::InvisibleButton("##lane", ImVec2(area.w - header, row));
      const bool lane_hovered = ImGui::IsItemHovered();
      if (head_menu || ImGui::IsItemClicked(ImGuiMouseButton_Right)) OpenActorMenu(item.id, ImGui::GetIO().MousePos);
      const bool activated = ImGui::IsItemActivated();
      const bool active = ImGui::IsItemActive();
      const bool deactivated = ImGui::IsItemDeactivated();
      // A clip dragged out of the animation browser goes onto this row where it is let go: after the
      // rows are drawn, as it changes them.
      if (!death_row && ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kClipPayload);
            payload && payload->DataSize == static_cast<int>(sizeof(size_t))) {
          size_t index = 0;
          std::memcpy(&index, payload->Data, sizeof(index));
          if (index < anims_.shown.size()) {
            dropped_clip = static_cast<int>(index);
            dropped_on = item.id;
            dropped_at = std::max(0, x_frame(mouse.x));
          }
        }
        ImGui::EndDragDropTarget();
      }
      ImGui::PopID();
      ImGui::PopID();

      // The clip under the pointer, and whether the pointer is on its end (which makes it longer or
      // shorter).
      const auto clip_x0 = [&](const Clip& clip) { return frame_x(clip.start); };
      const auto clip_x1 = [&](const Clip& clip) { return time_x(static_cast<double>(clip.start + clip.length)); };
      int under = -1;
      bool on_end = false;
      if (lane_hovered || activated) {
        for (size_t i = 0; i < item.clips.size(); ++i) {
          if (!on_row(item.clips[i])) continue;
          const float x0 = clip_x0(item.clips[i]), x1 = clip_x1(item.clips[i]);
          if (mouse.x < x0 - Pixel() || mouse.x > x1 + px(3)) continue;
          under = static_cast<int>(i);
          on_end = mouse.x >= x1 - px(6) && x1 - x0 >= px(12);
        }
      }
      // walk_tool.cpp: his walks' bars, picked and moved; a clip over one is the clip's.
      const bool walk_bar = !death_row && WalkBarInput(item, under >= 0, lane_x, lane_w, length, lane_hovered, activated, active, deactivated);
      if (activated && !walk_bar) {
        StopPlayback();
        if (under >= 0 && ImGui::GetIO().KeyShift && clip_item_ == item.id && clip_index_ >= 0 &&
            clip_index_ < static_cast<int>(item.clips.size())) {
          // Shift+click: the run of his performances from the one picked to this one, to copy
          // (Ctrl+C) or remove (Delete) together. Nothing is dragged.
          clip_last_ = under;
          clip_focus_ = true;
          clip_drag_ = 3;
          PickActor(item.id, false);
          actor_focus_ = false;
        } else if (under >= 0) {
          clip_item_ = item.id;
          clip_index_ = under;
          clip_last_ = -1;
          clip_focus_ = true;
          clip_drag_ = on_end ? 2 : 1;
          clip_grab_ = x_frame(mouse.x) - item.clips[static_cast<size_t>(under)].start;
          PickActor(item.id, false);
          actor_focus_ = false;   // Delete is the clip's now, not the actor's
        } else {
          clip_item_ = 0;
          clip_index_ = -1;
          clip_last_ = -1;
        }
      }
      const bool mine = clip_item_ == item.id && clip_index_ >= 0 && clip_index_ < static_cast<int>(item.clips.size());
      if (active && !walk_bar) {
        StopPlayback();
        if ((clip_drag_ == 1 || clip_drag_ == 2) && mine) {
          // Tried on a copy first: an undo step is made only for a change.
          std::vector<Clip> clips = item.clips;
          const int target = x_frame(mouse.x);
          int index = clip_index_;
          // Near another clip's or walk's edge, a camera key, the playhead or an end of the film,
          // it lands on it (core/timeline_snap.h). Alt held: where the pointer says.
          const bool snap = !ImGui::GetIO().KeyAlt;
          const double reach = static_cast<double>(px(8)) * length / std::max(1.0f, lane_w);
          const Clip& dragged = clips[static_cast<size_t>(clip_index_)];
          const std::vector<int> edges =
              snap ? SnapEdges(shot, doc_->playhead(), fps, item.id, clip_index_, -1) : std::vector<int>();
          if (clip_drag_ == 1) {
            const int start = SnapBlock(target - clip_grab_, dragged.length, edges, reach, &snap_line_);
            index = MoveClip(&clips, clip_index_, start, shot.length);
          } else {
            const int start = dragged.start;
            const int end = SnapFrame(target + 1, edges, reach, &snap_line_);   // the frame after its last
            ResizeClip(&clips, clip_index_, end - start, shot.length);
          }
          if (index >= 0 && !SameClips(clips, item.clips)) {
            if (Item* edit = doc_->EditItem(item.id, clip_drag_ == 1 ? "Move performance" : "Change performance's length",
                                            "drag-clip")) {
              edit->clips = std::move(clips);
              clip_index_ = index;
              clip_last_ = -1;   // one block moved: the run is that block alone
            }
          }
        } else if (clip_drag_ == 0) {
          doc_->SetPlayhead(x_frame(mouse.x));
        }
      }
      if (deactivated && clip_drag_ != 0 && clip_item_ == item.id) {
        doc_->EndGesture();
        clip_drag_ = 0;
      }
      const bool dragging_clip = active && (clip_drag_ == 1 || clip_drag_ == 2) && clip_item_ == item.id;
      if (dragging_clip ? clip_drag_ == 2 : (under >= 0 && lane_hovered && on_end)) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
      } else if (dragging_clip || (under >= 0 && lane_hovered)) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      }
      if (under >= 0 && lane_hovered && !dragging_clip) {
        const Clip& clip = item.clips[static_cast<size_t>(under)];
        const std::string timing = ClipTimingText(clip);
        Tooltip(TitleOf(clip.label) + ", " + Format("%.1f s", static_cast<double>(clip.length) / fps) +
                    (timing.empty() ? std::string() : ", " + timing) +
                    ". Drag to move it, drag its end for how long it plays, Delete removes it, Shift+click picks a run "
                    "of them to copy with Ctrl+C. Its speed, direction and freeze frame are on the Actor page.",
                {});
      }

      // The name plate, on the panel.
      RowPlate(rows, ImVec2(at.x + px(6), at.y + px(1)), ImVec2(at.x + header - px(6), at.y + row - px(1)), current,
               head_hovered || lane_hovered);
      TapeStrip(rows, ImVec2(at.x + px(14), at.y + px(8)), ImVec2(at.x + px(19), at.y + row - px(8)), Tape(item.tape), px(1.5f));
      DrawIcon(rows, death_row ? Icon::Star : Icon::Actor, ImVec2(at.x + px(34), at.y + row * 0.5f), px(15), current ? color::kText : color::kTextDim);
      DrawTextFit(rows, fonts_.body, ImVec2(at.x + px(50), at.y + std::round((row - fonts_.body->FontSize) * 0.5f)),
                  header - px(death_row ? 62.f : 84.f) - (expandable ? px(22) : 0.0f),
                  item.hidden ? color::kTextFaint : current ? color::kText : Hex(0xC8C8C8), death_row ? "Deaths" : item.name);
      if (!death_row) draw_eye(item, at, head_hovered);
      if (expandable) {
        // A small triangle: pointing right when the row is shut, down when it is open.
        const ImVec2 c((arrow_min.x + arrow_max.x) * 0.5f, at.y + row * 0.5f);
        const float r = px(4.0f);
        const bool over = head_hovered && mouse.x >= arrow_min.x && mouse.x < arrow_max.x;
        const ImU32 tint = over ? color::kText : color::kTextDim;
        if (open) {
          rows->AddTriangleFilled(ImVec2(c.x - r, c.y - r * 0.6f), ImVec2(c.x + r, c.y - r * 0.6f), ImVec2(c.x, c.y + r * 0.7f), tint);
        } else {
          rows->AddTriangleFilled(ImVec2(c.x - r * 0.6f, c.y - r), ImVec2(c.x - r * 0.6f, c.y + r), ImVec2(c.x + r * 0.7f, c.y), tint);
        }
        if (over) Tooltip(open ? "Collapse actor tracks" : "Expand actor tracks", {});
      }

      // The lane, in the well.
      const ImVec2 lane_min(area.x + header + Pixel(), at.y);
      const ImVec2 lane_max(area.right(), at.y + row);
      if (current) {
        rows->AddRectFilled(lane_min, lane_max, Hex(0x1D1D1D));
      } else if (head_hovered || lane_hovered) {
        rows->AddRectFilled(lane_min, lane_max, Hex(0x181818));
      }
      HLine(rows, lane_min.x, lane_max.x, at.y + row - Pixel(), Hex(0x0B0B0B));
      if (item.clips.empty() && item.walks.empty() && (current || lane_hovered)) {
        rows->AddText(fonts_.caption, fonts_.caption->FontSize,
                      ImVec2(lane_x + px(4), at.y + std::round((row - fonts_.caption->FontSize) * 0.5f)), color::kTextFaint,
                      "No performance yet: + on a cue of the Actor page, or a clip dragged from the animation browser");
      }

      // The clips: blocks in the actor's tape colour, each with its cue's name, over his walks' bars.
      rows->PushClipRect(lane_min, lane_max, true);
      if (!death_row) DrawWalkBars(rows, item, at.y, row, lane_x, lane_w, length, lane_hovered && under < 0, open);
      const int run_first = mine ? picked_clip_first() : -1;   // the picked block, or the picked run of them
      const int run_last = mine ? picked_clip_last() : -1;
      for (size_t i = 0; i < item.clips.size(); ++i) {
        const Clip& clip = item.clips[i];
        if (!on_row(clip)) continue;
        const bool picked = mine && static_cast<int>(i) >= run_first && static_cast<int>(i) <= run_last;
        const bool lit = picked || (static_cast<int>(i) == under && lane_hovered);
        const ImVec2 min(clip_x0(clip), at.y + px(4));
        const ImVec2 max(std::max(min.x + px(3), clip_x1(clip)), at.y + row - px(5));
        if (DeathClip(clip)) {
          boxes_["death-clip:" + std::to_string(item.id) + ":" + std::to_string(i)] =
              Rect{min.x, min.y, max.x - min.x, max.y - min.y};
        }
        const ImU32 tape = Tape(item.tape);
        SoftShadow(rows, min, max, px(4), px(3), 90);
        FillV(rows, min, max, Blend(Hex(0x262626), tape, lit ? 0.62f : 0.46f), Blend(Hex(0x1C1C1C), tape, lit ? 0.46f : 0.32f), px(4));
        rows->AddRect(min, max, picked ? color::Accent() : Hex(0x080808), px(4), 0, picked ? std::max(1.0f, px(1.5f)) : Pixel());
        HLine(rows, min.x + px(3), max.x - px(3), min.y + Pixel(), Hex(0xFFFFFF, 34));
        // The grip at its end, where it is made longer or shorter.
        if (max.x - min.x >= px(12)) {
          VLine(rows, max.x - px(4), min.y + px(5), max.y - px(5), Hex(0xFFFFFF, lit ? 120u : 60u));
        }
        if (max.x - min.x > px(26)) {
          rows->PushClipRect(ImVec2(min.x + px(2), min.y), ImVec2(max.x - px(7), max.y), true);
          // Its cue, and how it is performed when not as the game plays it ("0.5x, reversed").
          const std::string timing = ClipTimingText(clip);
          const std::string shown_text = timing.empty() ? TitleOf(clip.label) : TitleOf(clip.label) + "  " + timing;
          rows->AddText(fonts_.caption, fonts_.caption->FontSize,
                        ImVec2(min.x + px(7), std::round((min.y + max.y - fonts_.caption->FontSize) * 0.5f)),
                        lit ? color::kText : Hex(0xDADADA), shown_text.c_str());
          rows->PopClipRect();
        }
      }
      rows->PopClipRect();
      if (!death_row && gait && open) GaitKeyRow(rows, item, area.x, header, area.w, row, lane_x, lane_w, length);
    };
    actor_row(false);
    if (has_death && open) actor_row(true);
  }
  // The vehicles' lanes, after the actors' (drive_tool.cpp): a bar for each drive, dragged to move it, its
  // end dragged for how fast it goes. A click on the name shows the vehicle on its page.
  for (const Item& item : shot.items) {
    if (item.kind != ItemKind::Vehicle) continue;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool current = page_ == Page::Vehicle && panels_.right && ShownVehicle() == item.id;
    ImGui::PushID(item.id);
    if (ImGui::InvisibleButton("##head", ImVec2(header, row))) {
      if (over_eye(at)) toggle_eye(item);
      else {
        vehicle_ = item.id;
        vehicle_focus_ = true;
        walk_focus_ = false;
        drive_focus_ = false;
        page_ = Page::Vehicle;
        panels_.right = true;
      }
    }
    const bool head_hovered = ImGui::IsItemHovered();
    NoteBox("track:" + std::to_string(item.id));
    ImGui::SameLine(0, 0);
    ImGui::InvisibleButton("##lane", ImVec2(area.w - header, row));
    const bool lane_hovered = ImGui::IsItemHovered();
    const bool activated = ImGui::IsItemActivated();
    const bool active = ImGui::IsItemActive();
    const bool deactivated = ImGui::IsItemDeactivated();
    ImGui::PopID();
    // An explosion's burst sits over the bars and has the drag first.
    const bool on_cue = CueMarkInput(item, lane_x, lane_w, length, lane_hovered, activated, active, deactivated);
    const bool on_bar = !on_cue && DriveBarInput(item, lane_x, lane_w, length, lane_hovered, activated, active, deactivated);
    if (activated && !on_bar && !on_cue) {
      // An empty place of the lane: the playhead goes there, as on the ruler, and no drive is picked.
      if (drive_item_ == item.id) {
        drive_index_ = -1;
        drive_point_ = -1;
        drive_focus_ = false;
      }
    }
    if (active && !on_bar && !on_cue) {
      StopPlayback();
      doc_->SetPlayhead(x_frame(mouse.x));
    }
    if (head_hovered && !over_eye(at)) Tooltip(item.name + ": click to show it on its page", {});

    // The name plate, on the panel.
    RowPlate(rows, ImVec2(at.x + px(6), at.y + px(1)), ImVec2(at.x + header - px(6), at.y + row - px(1)), current,
             head_hovered || lane_hovered);
    TapeStrip(rows, ImVec2(at.x + px(14), at.y + px(8)), ImVec2(at.x + px(19), at.y + row - px(8)), Tape(item.tape), px(1.5f));
    DrawIcon(rows, VehicleIcon(item.kit), ImVec2(at.x + px(34), at.y + row * 0.5f), px(15),
             current ? color::kText : color::kTextDim);
    DrawTextFit(rows, fonts_.body, ImVec2(at.x + px(50), at.y + std::round((row - fonts_.body->FontSize) * 0.5f)),
                header - px(84), item.hidden ? color::kTextFaint : current ? color::kText : Hex(0xC8C8C8), item.name);
    draw_eye(item, at, head_hovered);

    // The lane, in the well.
    const ImVec2 lane_min(area.x + header + Pixel(), at.y);
    const ImVec2 lane_max(area.right(), at.y + row);
    if (current) {
      rows->AddRectFilled(lane_min, lane_max, Hex(0x1D1D1D));
    } else if (head_hovered || lane_hovered) {
      rows->AddRectFilled(lane_min, lane_max, Hex(0x181818));
    }
    HLine(rows, lane_min.x, lane_max.x, at.y + row - Pixel(), Hex(0x0B0B0B));
    if (item.drives.empty() && item.cues.empty() && (current || lane_hovered)) {
      const bool fixed = DriveTimingOf(item.kit).mover == VehicleMover::Fixed;
      rows->AddText(fonts_.caption, fonts_.caption->FontSize,
                    ImVec2(lane_x + px(4), at.y + std::round((row - fonts_.caption->FontSize) * 0.5f)), color::kTextFaint,
                    fixed ? "A gun stays where it is put" : "No drive yet: Draw a drive on its page, then click the ground");
    }
    rows->PushClipRect(lane_min, lane_max, true);
    DrawDriveBars(rows, item, at.y, row, lane_x, lane_w, length, lane_hovered);
    DrawCueMarks(rows, item, at.y, row, lane_x, lane_w, length, lane_hovered);
    rows->PopClipRect();
  }
  for (const Item& item : shot.items) {
    if (item.kind == ItemKind::Light) keyed_track(item);
  }
  if (dropped_clip >= 0) {
    const AnimInfo& clip = anims_.shown[static_cast<size_t>(dropped_clip)];
    StageCue cue;
    cue.name = clip.name;
    cue.seconds = clip.sixtieths > 0 ? static_cast<float>(clip.sixtieths) / 60.0f : 0.0f;
    cue.loops = ClipLoops(clip.name);
    AddClip(dropped_on, cue, dropped_at);
  }

  // Playhead through the rows.
  const float head_x = time_x(doc_->time());
  const ImVec2 clip_min = ImGui::GetWindowPos();
  const float head_w = std::max(1.0f, std::round(s_));
  rows->PushClipRect(ImVec2(area.x + header, clip_min.y), ImVec2(area.right(), clip_min.y + rows_height), true);
  // The edge a dragged clip, walk, drive or explosion has snapped to, as a thin guide through every row.
  if (snap_line_ >= 0 && (clip_drag_ != 0 || walk_bar_item_ != 0 || drive_bar_item_ != 0 || cue_drag_item_ != 0)) {
    const float guide_x = frame_x(snap_line_);
    rows->AddLine(ImVec2(guide_x, clip_min.y), ImVec2(guide_x, clip_min.y + rows_height), WithAlpha(color::Accent(), 170),
                  std::max(1.0f, Pixel()));
  }
  if (workspace_guide_a >= 0) {
    const float gx = frame_x(workspace_guide_a);
    rows->AddLine(ImVec2(gx, clip_min.y), ImVec2(gx, clip_min.y + rows_height), WithAlpha(color::Accent(), 190),
                  std::max(1.0f, Pixel()));
  }
  if (workspace_guide_b >= 0) {
    const float gx = frame_x(workspace_guide_b);
    rows->AddLine(ImVec2(gx, clip_min.y), ImVec2(gx, clip_min.y + rows_height), WithAlpha(color::Accent(), 190),
                  std::max(1.0f, Pixel()));
  }
  rows->AddRectFilled(ImVec2(head_x - head_w * 2.5f, clip_min.y), ImVec2(head_x + head_w * 2.5f, clip_min.y + rows_height),
                      WithAlpha(color::Accent(), 26));
  rows->AddLine(ImVec2(head_x, clip_min.y), ImVec2(head_x, clip_min.y + rows_height), color::Accent(), head_w);
  rows->PopClipRect();
  ImGui::EndChild();
  ImGui::PopStyleVar();

  // Playhead cap in the ruler.
  list->AddLine(ImVec2(head_x, body_top + px(4)), ImVec2(head_x, rows_top), color::Accent(), head_w);
  const float cap = px(6);
  const ImVec2 points[5] = {{head_x - cap, body_top + px(3)},
                            {head_x + cap, body_top + px(3)},
                            {head_x + cap, body_top + px(11)},
                            {head_x, body_top + px(18)},
                            {head_x - cap, body_top + px(11)}};
  list->AddConvexPolyFilled(points, 5, color::Accent());
  list->AddLine(ImVec2(head_x - cap + Pixel(), body_top + px(3) + Pixel() * 0.5f),
                ImVec2(head_x + cap - Pixel(), body_top + px(3) + Pixel() * 0.5f), Hex(0xFFFFFF, 110), Pixel());
}

}  // namespace bf6d::ui
