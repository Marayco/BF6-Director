#pragma once

// A camera of the film as the fly camera flies it: the views at its keys become the path
// the camera is flown along, each key at the time of its frame.

#include "core/camera_path.h"
#include "core/film.h"

namespace bf6d {

CameraView ViewOf(const FlyPose& pose, float fov);
FlyPose PoseOf(const CameraView& view);

// The path through a camera's keys. Empty for anything that is not a camera; a key without
// a view is left out.
CameraPath PathOf(const Item& camera, int fps);

// The frame a key placed from the flight goes on, as in MGSV Director: the playhead's, when
// the camera has no key there; else one step after the camera's last key, so that keys placed
// again and again make a path, `step_seconds` apart. The playhead goes with it.
int FlightKeyFrame(const Item& camera, int playhead, int fps, float step_seconds);

}  // namespace bf6d
