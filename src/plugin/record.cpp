#include "plugin/record.h"

#include <windows.h>

#include <mutex>

#include "plugin/free_camera.h"

namespace bf6d::record {
namespace {

std::mutex g_mutex;
bool g_on = false;
TakeRecorder g_recorder;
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
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_on) return;
  ++g_frames;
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

State Get() {
  std::lock_guard<std::mutex> lock(g_mutex);
  State state;
  state.on = g_on;
  state.elapsed = g_on ? Seconds() - g_begun : 0;
  state.seconds = g_recorder.seconds();
  state.samples = g_recorder.size();
  state.frames = g_frames;
  state.missed = g_missed;
  return state;
}

}  // namespace bf6d::record
