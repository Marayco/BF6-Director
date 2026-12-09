#include "plugin/record.h"

#include <windows.h>

#include <atomic>
#include <mutex>

#include "plugin/actors.h"
#include "plugin/free_camera.h"

namespace bf6d::record {
namespace {

std::mutex g_mutex;
std::atomic<bool> g_on{false};   // read without the lock too: a frame reads the soldier only during a take
TakeRecorder g_recorder;
std::vector<BodySample> g_body;   // the person's soldier, with each frame of the take
uint64_t g_frames = 0;
uint64_t g_missed = 0;
double g_begun = 0;

double Seconds() {
  static const double frequency = [] {
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    return static_cast<double>(f.QuadPart);
  }();
  LARGE_INTEGER now{};
  QueryPerformanceCounter(&now);
  return static_cast<double>(now.QuadPart) / frequency;
}

}  // namespace

void Begin() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_recorder.Finish();
  g_body.clear();
  g_frames = 0;
  g_missed = 0;
  g_begun = Seconds();
  g_on = true;
}

void Frame() {
  // Read before the lock: a frame's view is what it is when the frame goes out.
  const double now = Seconds();
  TakeSample sample;
  sample.seconds = now;
  const bool read = free_camera::PlayerView(&sample.pose, &sample.fov);
  BodySample body;
  body.seconds = now;
  const bool body_read = g_on && actors::Place(actors::Mine(), body.place.data(), &body.heading);
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_on) return;
  ++g_frames;
  if (body_read) g_body.push_back(body);
  if (!read) {
    ++g_missed;
    return;
  }
  g_recorder.Add(sample);
}

std::vector<TakeSample> End() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_on = false;
  return g_recorder.Finish();
}

std::vector<BodySample> TakeBody() {
  std::lock_guard<std::mutex> lock(g_mutex);
  std::vector<BodySample> body;
  body.swap(g_body);
  return body;
}

State Get() {
  std::lock_guard<std::mutex> lock(g_mutex);
  State state;
  state.on = g_on;
  state.elapsed = g_on ? Seconds() - g_begun : 0;
  state.seconds = g_recorder.seconds();
  state.samples = g_recorder.size();
  state.frames = g_frames;
  state.missed = g_missed;
  state.body = g_body.size();
  return state;
}

}  // namespace bf6d::record
