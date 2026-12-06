#include "tool/pipe_client.h"

namespace bf6d::tool {
namespace {

// One overlapped read or write that gives up at the deadline.
bool Transfer(HANDLE pipe, bool write, void* buffer, DWORD size, ULONGLONG deadline, DWORD* done) {
  OVERLAPPED overlapped{};
  overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!overlapped.hEvent) return false;
  BOOL ok = write ? WriteFile(pipe, buffer, size, nullptr, &overlapped)
                  : ReadFile(pipe, buffer, size, nullptr, &overlapped);
  if (!ok && GetLastError() == ERROR_IO_PENDING) {
    const ULONGLONG now = GetTickCount64();
    const DWORD wait = now >= deadline ? 0 : static_cast<DWORD>(deadline - now);
    if (WaitForSingleObject(overlapped.hEvent, wait) != WAIT_OBJECT_0) {
      CancelIo(pipe);
      GetOverlappedResult(pipe, &overlapped, done, TRUE);  // wait for the cancel to land
      CloseHandle(overlapped.hEvent);
      return false;
    }
    ok = TRUE;
  }
  if (ok) ok = GetOverlappedResult(pipe, &overlapped, done, FALSE);
  CloseHandle(overlapped.hEvent);
  return ok != 0;
}

}  // namespace

bool PipeRequest(DWORD pid, const std::string& line, DWORD timeout_ms, std::string* reply,
                 std::string* error) {
  wchar_t name[64];
  swprintf_s(name, L"\\\\.\\pipe\\bf6director-%lu", pid);
  const ULONGLONG deadline = GetTickCount64() + timeout_ms;

  HANDLE pipe = INVALID_HANDLE_VALUE;
  for (;;) {
    pipe = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                       FILE_FLAG_OVERLAPPED, nullptr);
    if (pipe != INVALID_HANDLE_VALUE) break;
    const DWORD code = GetLastError();
    if (code != ERROR_PIPE_BUSY) {
      *error = code == ERROR_FILE_NOT_FOUND ? "plugin pipe not found (is the plugin loaded?)"
                                            : "cannot open plugin pipe (error " + std::to_string(code) + ")";
      return false;
    }
    const ULONGLONG now = GetTickCount64();
    if (now >= deadline) {
      *error = "plugin pipe stayed busy";
      return false;
    }
    // Between two clients the server briefly has no instance; retry instead of failing.
    if (!WaitNamedPipeW(name, static_cast<DWORD>(deadline - now))) Sleep(10);
  }

  std::string request = line;
  request.push_back('\n');
  DWORD done = 0;
  size_t sent = 0;
  while (sent < request.size()) {
    if (!Transfer(pipe, true, request.data() + sent, static_cast<DWORD>(request.size() - sent),
                  deadline, &done) ||
        done == 0) {
      *error = "could not send the request";
      CloseHandle(pipe);
      return false;
    }
    sent += done;
  }

  std::string received;
  char buffer[65536];
  for (;;) {
    if (!Transfer(pipe, false, buffer, sizeof(buffer), deadline, &done) || done == 0) {
      *error = received.empty() ? "no reply from the plugin" : "reply was cut off";
      CloseHandle(pipe);
      return false;
    }
    received.append(buffer, done);
    const size_t newline = received.find('\n');
    if (newline != std::string::npos) {
      received.resize(newline);
      break;
    }
  }
  CloseHandle(pipe);
  *reply = std::move(received);
  return true;
}

}  // namespace bf6d::tool
