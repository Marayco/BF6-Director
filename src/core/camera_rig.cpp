#include "core/camera_rig.h"
#include "core/performance.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/camera_path.h"
#include "core/camera_track.h"

namespace bf6d {
namespace {

constexpr float kTwoPi = 6.28318530718f;

// The same turn, between -pi and pi.
float Wrapped(float radians) { return static_cast<float>(std::remainder(static_cast<double>(radians), kTwoPi)); }

float Pitched(float radians) { return std::clamp(radians, -kRigPitchLimit, kRigPitchLimit); }

// `v` turned about the up axis by a heading: a soldier at heading h looks along (-sin h, 0, -cos h),
// which is (0, 0, -1) turned so.
void Turned(const float v[3], float heading, float out[3]) {
  const float c = std::cos(heading), s = std::sin(heading);
  out[0] = v[0] * c + v[2] * s;
  out[1] = v[1];
  out[2] = -v[0] * s + v[2] * c;
}

// The aim from `from` at `to`; false when they are too near for one.
bool AimAt(const float from[3], const float to[3], float* yaw, float* pitch) {
  const float dx = to[0] - from[0], dy = to[1] - from[1], dz = to[2] - from[2];
  const float length = std::sqrt(dx * dx + dy * dy + dz * dz);
  if (!(length >= kNearestWatch)) return false;
  *yaw = std::atan2(-dx, -dz);
  *pitch = std::asin(std::clamp(dy / length, -1.0f, 1.0f));
  return true;
}

void ChestOf(const Placement& place, float out[3]) {
  out[0] = place.position[0];
  out[1] = place.position[1] + kChestHeight;
  out[2] = place.position[2];
}

// Where the subject is for a key: where it was set, or where the film has him at its time.
bool KeyPlace(const CameraView& view, int frame, const SubjectPlan& subject, Placement* out) {
  if (view.anchored) {
    for (int i = 0; i < 3; ++i) out->position[i] = view.anchor[i];
    out->heading = view.anchor_heading;
    return true;
  }
  if (!subject) return false;
  const SubjectAt at = subject(frame);
  if (!at.known) return false;
  *out = at.place;
  return true;
}

// A key in the rig's terms. Watch: where it is, and how far its aim is off his chest. Follow: where
// it is from him and how it looks against his facing, in his terms. Eyes: how it looks against his
// facing. Pitch (but for Watch), roll and lens as they are.
FlyPose InRigTerms(CameraRig rig, const CameraView& view, const Placement& at) {
  FlyPose pose = PoseOf(view);
  switch (rig) {
    case CameraRig::Watch: {
      float chest[3], yaw = 0, pitch = 0;
      ChestOf(at, chest);
      if (AimAt(view.position, chest, &yaw, &pitch)) {
        pose.yaw = Wrapped(view.yaw - yaw);
        pose.pitch = view.pitch - pitch;
      } else {
        pose.yaw = 0;
        pose.pitch = 0;
      }
      break;
    }
    case CameraRig::Follow: {
      const float away[3] = {view.position[0] - at.position[0], view.position[1] - at.position[1],
                             view.position[2] - at.position[2]};
      Turned(away, -at.heading, pose.position);
      pose.yaw = Wrapped(view.yaw - at.heading);
      break;
    }
    case CameraRig::Eyes:
      pose.yaw = Wrapped(view.yaw - at.heading);
      break;
    case CameraRig::Own:
      break;
  }
  return pose;
}

const Item* ItemIn(const Shot& shot, int id) {
  if (id == 0) return nullptr;
  for (const Item& item : shot.items) {
    if (item.id == id) return &item;
  }
  return nullptr;
}

}  // namespace

const char* CameraRigName(CameraRig rig) {
  switch (rig) {
    case CameraRig::Watch: return "watch";
    case CameraRig::Follow: return "follow";
    case CameraRig::Eyes: return "eyes";
    case CameraRig::Own: break;
  }
  return "own";
}

bool CameraRigFromName(const std::string& name, CameraRig* rig) {
  for (CameraRig each : {CameraRig::Own, CameraRig::Watch, CameraRig::Follow, CameraRig::Eyes}) {
    if (name == CameraRigName(each)) {
      if (rig) *rig = each;
      return true;
    }
  }
  return false;
}

bool RigsSubject(const Item& camera) {
  return camera.kind == ItemKind::Camera && camera.rig != CameraRig::Own && camera.subject != 0;
}

SubjectAt PlannedSubject(const Item& actor, double time, const PlanSource& source) {
  SubjectAt out;
  if (actor.kind != ItemKind::Actor) return out;
  const int fps = std::max(1, source.fps);
  if (!actor.marked) {
    // Nothing of the film places him: wherever the host says he is.
    Placement there;
    if (!source.unmarked || !source.unmarked(actor.id, &there)) return out;
    out.known = true;
    out.planned = false;
    out.place = there;
    return out;
  }
  out.known = true;
  out.planned = true;
  Placement place;
  for (int i = 0; i < 3; ++i) place.position[i] = actor.position[i];
  if (actor.faced) {
    place.heading = MarkHeading(actor);
  } else {
    float heading = 0;
    place.heading = source.facing && source.facing(actor.id, &heading) ? heading : 0.0f;
    out.planned = false;
  }
  const Clip* death = DeathAt(actor, time);
  if (!actor.walks.empty()) {
    const Stand stand = StandAt(actor.walks, MarkOf(actor), place.heading, death ? death->start : time, fps, source.gaits);
    for (int i = 0; i < 3; ++i) place.position[i] = stand.position[i];
    place.heading = stand.heading;
  }
  if (death && source.blast) source.blast(*death, time, place.position);
  if (death && source.travel_of && death->label.find("Explosion") != std::string::npos)
    place.position[1] += FallHeight(source.travel_of(death->label), *death, time, fps);
  if (source.travel_of && !actor.clips.empty()) {
    place = Moved(place, TravelAlong(actor.clips, time, fps, source.travel_of));
  }
  if (source.carried && source.carried(actor.id, &place)) out.planned = false;
  out.place = place;
  return out;
}

SubjectPlan PlanOf(const Shot& shot, int subject, const PlanSource& source) {
  const Item* actor = ItemIn(shot, subject);
  if (!actor || actor->kind != ItemKind::Actor) return {};
  return [actor = *actor, source](double time) { return PlannedSubject(actor, time, source); };
}

const Item* RigSubject(const Shot& shot, const Item& camera) {
  if (!RigsSubject(camera)) return nullptr;
  const Item* actor = ItemIn(shot, camera.subject);
  return actor && actor->kind == ItemKind::Actor ? actor : nullptr;
}

bool CameraViewAt(const Item& camera, double time, int fps, const SubjectPlan& subject, CameraView* out) {
  if (camera.kind != ItemKind::Camera) return false;
  const int rate = std::max(1, fps);
  const float seconds = static_cast<float>(time / rate);
  const CameraPath own = PathOf(camera, fps);
  FlyPose own_pose;
  float own_fov = 55.0f;
  const bool has_own = own.Sample(seconds, &own_pose, &own_fov);
  const auto own_view = [&]() {
    if (!has_own) return false;
    if (out) *out = ViewOf(own_pose, own_fov);
    return true;
  };

  SubjectAt at;
  if (!RigsSubject(camera) || !subject || !(at = subject(time)).known) return own_view();

  // The keys in the rig's terms, flown as a path of their own.
  CameraPath path;
  const size_t count = std::min(camera.keys.size(), camera.views.size());
  for (size_t i = 0; i < count; ++i) {
    Placement key_at;
    if (!KeyPlace(camera.views[i], camera.keys[i], subject, &key_at)) return own_view();
    path.Set(static_cast<float>(camera.keys[i]) / static_cast<float>(rate),
             InRigTerms(camera.rig, camera.views[i], key_at), camera.views[i].fov, camera.views[i].ease);
  }
  FlyPose rig;
  float fov = 55.0f;
  if (!path.Sample(seconds, &rig, &fov)) {
    if (camera.rig != CameraRig::Eyes) return false;
    rig = FlyPose();   // straight ahead of him, level
    rig.yaw = 0;
    rig.pitch = 0;
    rig.roll = 0;
  }

  CameraView view;
  view.fov = fov;
  view.roll = rig.roll;
  const Placement& place = at.place;
  switch (camera.rig) {
    case CameraRig::Watch: {
      for (int i = 0; i < 3; ++i) view.position[i] = rig.position[i];
      float chest[3], yaw = 0, pitch = 0;
      ChestOf(place, chest);
      if (AimAt(view.position, chest, &yaw, &pitch)) {
        view.yaw = yaw + rig.yaw;
        view.pitch = Pitched(pitch + rig.pitch);
      } else {
        view.yaw = has_own ? own_pose.yaw : rig.yaw;
        view.pitch = has_own ? own_pose.pitch : rig.pitch;
      }
      break;
    }
    case CameraRig::Follow: {
      float from[3];
      Turned(rig.position, place.heading, from);
      for (int i = 0; i < 3; ++i) view.position[i] = place.position[i] + from[i];
      view.yaw = place.heading + rig.yaw;
      view.pitch = Pitched(rig.pitch);
      break;
    }
    case CameraRig::Eyes: {
      view.position[0] = place.position[0] - std::sin(place.heading) * kEyeAhead;
      view.position[1] = place.position[1] + kEyeHeight;
      view.position[2] = place.position[2] - std::cos(place.heading) * kEyeAhead;
      view.yaw = place.heading + rig.yaw;
      view.pitch = Pitched(rig.pitch);
      break;
    }
    case CameraRig::Own:
      return own_view();
  }
  // The turn nearest the one its own path has: at a key, the key's own numbers.
  if (has_own) view.yaw = own_pose.yaw + Wrapped(view.yaw - own_pose.yaw);
  if (out) *out = view;
  return true;
}

bool CameraHasView(const Item& camera, int fps, const SubjectPlan& subject) {
  (void)fps;
  if (camera.kind != ItemKind::Camera) return false;
  if (!camera.keys.empty() && !camera.views.empty()) return true;
  return camera.rig == CameraRig::Eyes && RigsSubject(camera) && subject && subject(0).known;
}

CameraView AnchoredView(const Item& camera, const CameraView& seen, double time, const SubjectPlan& subject) {
  CameraView view = seen;
  view.anchored = false;
  if (camera.kind != ItemKind::Camera || camera.subject == 0 || !subject) return view;
  const SubjectAt at = subject(time);
  if (!at.known) return view;
  view.anchored = true;
  for (int i = 0; i < 3; ++i) view.anchor[i] = at.place.position[i];
  view.anchor_heading = at.place.heading;
  return view;
}

bool SetCameraRig(Document* doc, int camera_id, CameraRig rig, int subject, const PlanSource& source) {
  if (!doc) return false;
  const Shot& shot = doc->shot();
  const Item* camera = ItemIn(shot, camera_id);
  if (!camera || camera->kind != ItemKind::Camera) return false;
  const Item* actor = ItemIn(shot, subject);
  if (subject != 0 && (!actor || actor->kind != ItemKind::Actor)) return false;
  if (rig != CameraRig::Own && subject == 0) return false;
  if (camera->rig == rig && camera->subject == subject) return false;
  // Another actor: each key is marked with where the film has him at it, so it keeps the framing it
  // has now.
  const bool anew = subject != 0 && subject != camera->subject;
  std::vector<CameraView> views = camera->views;
  if (anew) {
    const SubjectPlan plan = PlanOf(shot, subject, source);
    Item marked = *camera;
    marked.subject = subject;
    const size_t count = std::min(camera->keys.size(), views.size());
    for (size_t i = 0; i < count; ++i) views[i] = AnchoredView(marked, views[i], camera->keys[i], plan);
  }
  const std::string name = actor ? actor->name : std::string();
  const std::string label = rig == CameraRig::Watch    ? "Watch " + name
                            : rig == CameraRig::Follow ? "Follow " + name
                            : rig == CameraRig::Eyes   ? "Through the eyes of " + name
                                                       : std::string("Camera of its own");
  Item* edit = doc->EditItem(camera_id, label);
  if (!edit) return false;
  edit->rig = rig;
  edit->subject = subject;
  if (anew) edit->views = views;
  return true;
}

std::string RigCaption(CameraRig rig, const std::string& actor) {
  switch (rig) {
    case CameraRig::Watch: return "watches " + actor;
    case CameraRig::Follow: return "rides " + actor;
    case CameraRig::Eyes: return "eyes of " + actor;
    case CameraRig::Own: break;
  }
  return {};
}

}  // namespace bf6d
