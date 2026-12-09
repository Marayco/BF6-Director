// Stand-in target process for the live-loop test. It is not a test itself.
//
// It publishes the addresses of two globals to a status file, then idles until something
// outside its own code changes g_value to 0.5f. While it idles it calls StubTick about fifty
// times a second on its main thread, which stands in for a game's per-frame update. Exit codes: 42 = the value was changed,
// 3 = timed out, 2 = bad usage. A write that reached this process is therefore visible to
// the test through the exit code and not only through the plugin's own read-back.
//
// The status file also records how the process was started (compatibility layer, elevation),
// so the launch tests can tell what the launcher did.
//
//   host_stub <status file> [--window]     idle as above; --window also shows a window
//   host_stub <status file> --d3d12        the same, and the window presents a frame through
//                                          Direct3D 12 every tick (stub_d3d12.h)
//   host_stub <status file> --busy         idle, and a thread of its own writes g_busy_total
//                                          in bursts (a hot address for `watch`)
//   host_stub --relaunch <args...>         start `host_stub <args...>` and exit with 0x1337
//   host_stub --quit-after <ms>            exit with code 7 after that long

#include <windows.h>

#include <cstdio>
#include <cwchar>
#include <string>

#include "stub_d3d12.h"

extern "C" {
__declspec(dllexport) volatile float g_value = 1.0f;
__declspec(dllexport) volatile char g_marker[17] = "BF6D-STUB-MARKER";
__declspec(dllexport) volatile unsigned long long g_ticks = 0;
__declspec(dllexport) volatile unsigned long g_add_thread = 0;
__declspec(dllexport) volatile unsigned long long g_object_total = 0;
// With --busy, a thread of its own adds 1 to this 2,000 times every millisecond or so: watched, it is
// nearly always on its way through a trap.
__declspec(dllexport) volatile unsigned long long g_busy_total = 0;
// A camera transform in the engine's layout (rows right, up, back, position), for the fly
// camera to steer: level, at (1, 2, 3).
__declspec(dllexport) float g_camera[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1};
// Its field of view, in degrees.
__declspec(dllexport) float g_fov = 55.0f;
// How fast the stand-in's "world" runs: 1 is normal, 0 is stopped. Nothing here reads it; it
// is what the plugin's time control writes.
__declspec(dllexport) float g_time_scale = 1.0f;
// The stand-in's picture (--d3d12): frames presented, frames it looked at afterwards, how
// many pixels of the last of those were not its own flat colour, and what the Direct3D debug
// layer complained about.
__declspec(dllexport) volatile unsigned long long g_frames = 0;
__declspec(dllexport) volatile unsigned long long g_frames_looked = 0;
__declspec(dllexport) volatile unsigned long long g_drawn_pixels = 0;
__declspec(dllexport) volatile unsigned long long g_gpu_errors = 0;
__declspec(dllexport) char g_gpu_error[256] = "";
// A rectangle of the frame a test asks about (x, y, width, height), and how much of it was the
// stand-in's flat colour in the last frame looked at.
__declspec(dllexport) volatile float g_rect[4] = {0, 0, 0, 0};
__declspec(dllexport) volatile unsigned long long g_rect_flat = 0;
__declspec(dllexport) volatile unsigned long long g_rect_total = 0;

// The stand-in's "frame": called from the idle loop on the main thread, the way a game calls
// its update. A probe placed here is a safe point on that thread.
__declspec(dllexport) __declspec(noinline) void StubTick(unsigned long long step) {
  unsigned long long next = g_ticks + step;
  if (next > 0xFFFFFFFFFFull) next = 0;
  g_ticks = next;
}

// Something to call: it records which thread ran it.
__declspec(dllexport) __declspec(noinline) unsigned long long StubAdd(unsigned long long a,
                                                                      unsigned long long b) {
  g_add_thread = GetCurrentThreadId();
  return a + b;
}
}

namespace {

// The stand-in's "game object": called through its function table every tick, with an
// integer and a floating-point argument, the way an engine calls its objects. Each step
// adds amount + scale * 4, so with (1, 0.5) the total grows by exactly 3: a watcher that
// loses an argument or the result on the way shows up in the total.
struct Ticker {
  virtual ~Ticker() = default;                                             // slot 0
  virtual unsigned long long Step(unsigned long long amount, double scale) {  // slot 1
    total += amount + static_cast<unsigned long long>(scale * 4.0);
    return total;
  }
  virtual int Unused() { return 7; }                                       // slot 2: never called
  unsigned long long total = 0;
};

Ticker* volatile g_ticker = nullptr;

__declspec(noinline) Ticker* MakeTicker() { return new Ticker(); }

DWORD WINAPI BusyWriter(void*) {
  for (;;) {
    for (int i = 0; i < 2000; ++i) g_busy_total = g_busy_total + 1;
    Sleep(1);
  }
}

bool Elevated() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
  TOKEN_ELEVATION elevation{};
  DWORD size = 0;
  const bool ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) != 0;
  CloseHandle(token);
  return ok && elevation.TokenIsElevated != 0;
}

// `host_stub --relaunch <args...>`: start a second copy of this program with <args...> and
// quit with 0x1337, the way the campaign executable hands over to a second process.
int Relaunch(int argc, wchar_t** argv) {
  wchar_t self[MAX_PATH * 2]{};
  if (!GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)))) return 2;
  std::wstring command = L"\"" + std::wstring(self) + L"\"";
  for (int i = 2; i < argc; ++i) command += L" \"" + std::wstring(argv[i]) + L"\"";
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(self, command.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr,
                      &startup, &process)) {
    return 2;
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return 0x1337;
}

// A plain visible window, shown without taking the keyboard focus from whatever has it.
HWND ShowStandInWindow() {
  WNDCLASSW cls{};
  cls.lpfnWndProc = DefWindowProcW;
  cls.hInstance = GetModuleHandleW(nullptr);
  cls.lpszClassName = L"Bf6dStandIn";
  // Painted, so a capture of the window is a picture of something.
  cls.hbrBackground = reinterpret_cast<HBRUSH>(static_cast<INT_PTR>(COLOR_WINDOW + 1));
  RegisterClassW(&cls);
  const HWND hwnd = CreateWindowExW(WS_EX_NOACTIVATE, cls.lpszClassName, L"bf6d stand-in",
                                    WS_OVERLAPPEDWINDOW, 40, 40, 520, 360, nullptr, nullptr,
                                    cls.hInstance, nullptr);
  if (hwnd) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
  return hwnd;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) return 2;
  if (std::wcscmp(argv[1], L"--relaunch") == 0) return Relaunch(argc, argv);
  if (std::wcscmp(argv[1], L"--quit-after") == 0) {
    Sleep(argc >= 3 ? static_cast<DWORD>(std::wcstoul(argv[2], nullptr, 10)) : 0);
    return 7;
  }
  const bool d3d12 = argc >= 3 && std::wcscmp(argv[2], L"--d3d12") == 0;
  const bool windowed = d3d12 || (argc >= 3 && std::wcscmp(argv[2], L"--window") == 0);
  if (argc >= 3 && std::wcscmp(argv[2], L"--busy") == 0) {
    const HANDLE busy = CreateThread(nullptr, 0, BusyWriter, nullptr, 0, nullptr);
    if (!busy) return 2;
    CloseHandle(busy);
  }
  // The picture comes first, so that the status file can say whether there is one.
  HWND window = nullptr;
  stub_gpu::Gpu gpu;
  bool presenting = false;
  if (windowed) {
    window = ShowStandInWindow();
    if (!window) return 2;
    if (d3d12) presenting = stub_gpu::Start(window, &gpu);
  }
  const stub_gpu::Counters counters{&g_frames, &g_frames_looked, &g_drawn_pixels, &g_gpu_errors, g_gpu_error,
                                    sizeof(g_gpu_error), g_rect, &g_rect_flat, &g_rect_total};
  char layer[128]{};
  GetEnvironmentVariableA("__COMPAT_LAYER", layer, sizeof(layer));

  // Write to a temporary name and rename, so a reader never sees a half-written file.
  wchar_t temp[MAX_PATH * 2];
  swprintf_s(temp, L"%s.tmp", argv[1]);
  FILE* f = nullptr;
  if (_wfopen_s(&f, temp, L"w") != 0 || !f) return 2;
  std::fprintf(f, "pid=%lu\nmarker=0x%llX\nvalue=0x%llX\ncompat=%s\nelevated=%d\nargs=%d\n",
               GetCurrentProcessId(),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_marker[0])),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_value)), layer,
               Elevated() ? 1 : 0, argc - 1);
  std::fprintf(f, "thread=%lu\ntick=0x%llX\nadd=0x%llX\nadd_thread=0x%llX\n", GetCurrentThreadId(),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&StubTick)),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&StubAdd)),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_add_thread)));
  g_ticker = MakeTicker();
  std::fprintf(f, "object=0x%llX\nobject_total=0x%llX\ncamera=0x%llX\nfov=0x%llX\ntime_scale=0x%llX\n",
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(static_cast<Ticker*>(g_ticker))),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_object_total)),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_camera[0])),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_fov)),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_time_scale)));
  std::fprintf(f, "presenting=%d\ndebug_layer=%d\nsoftware=%d\nswap=0x%llX\nqueue=0x%llX\nframes=0x%llX\nframes_looked=0x%llX\n"
                  "drawn_pixels=0x%llX\ngpu_errors=0x%llX\ngpu_error=0x%llX\n",
               presenting ? 1 : 0, gpu.debug_layer ? 1 : 0, gpu.software ? 1 : 0,
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(gpu.swap)),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(gpu.queue)),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_frames)),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_frames_looked)),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_drawn_pixels)),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_gpu_errors)),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_gpu_error[0])));
  std::fprintf(f, "busy_total=0x%llX\n", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_busy_total)));
  std::fprintf(f, "picture_width=%u\npicture_height=%u\nrect=0x%llX\nrect_flat=0x%llX\nrect_total=0x%llX\n",
               presenting ? stub_gpu::kWidth : 0, presenting ? stub_gpu::kHeight : 0,
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_rect[0])),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_rect_flat)),
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&g_rect_total)));
  std::fclose(f);
  if (!MoveFileExW(temp, argv[1], MOVEFILE_REPLACE_EXISTING)) return 2;

  const ULONGLONG deadline = GetTickCount64() + 120000;
  while (GetTickCount64() < deadline) {
    if (g_value == 0.5f) return 42;
    StubTick(1);
    g_object_total = g_ticker->Step(1, 0.5);
    if (presenting) stub_gpu::Frame(&gpu, counters);
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
    Sleep(20);
  }
  return 3;
}
