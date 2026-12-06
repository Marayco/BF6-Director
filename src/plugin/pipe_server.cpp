#include "plugin/pipe_server.h"

#include <windows.h>

#include <sddl.h>

#include "core/protocol.h"
#include "plugin/log.h"

namespace bf6d {
namespace {

constexpr size_t kMaxLine = 4u << 20;

bool WriteAll(HANDLE pipe, const std::string& data) {
  size_t sent = 0;
  while (sent < data.size()) {
    DWORD written = 0;
    const size_t left = data.size() - sent;
    const DWORD chunk = static_cast<DWORD>(left < 65536 ? left : 65536);
    if (!WriteFile(pipe, data.data() + sent, chunk, &written, nullptr) || written == 0) {
      return false;
    }
    sent += written;
  }
  return true;
}

// Serves one connected client until it disconnects or a handler asks to stop.
bool ServeClient(HANDLE pipe, const LineHandler& handler) {
  std::string pending;
  char buffer[4096];
  for (;;) {
    DWORD got = 0;
    if (!ReadFile(pipe, buffer, sizeof(buffer), &got, nullptr) || got == 0) return false;
    pending.append(buffer, got);
    for (size_t newline; (newline = pending.find('\n')) != std::string::npos;) {
      std::string line = pending.substr(0, newline);
      pending.erase(0, newline + 1);
      if (!line.empty() && line.back() == '\r') line.pop_back();
      bool stop = false;
      std::string reply = handler(line, &stop);
      reply.push_back('\n');
      const bool sent = WriteAll(pipe, reply);
      if (stop) {
        FlushFileBuffers(pipe);
        return true;
      }
      if (!sent) return false;
    }
    if (pending.size() > kMaxLine) {
      WriteAll(pipe, protocol::Error("request line too long") + "\n");
      return false;
    }
  }
}

// Who may open the pipe: the system, the administrators group, and the account this process
// runs as; nobody else. Naming the account matters when the game was started as
// administrator: the tools that talk to the plugin are not elevated, and the protection a
// pipe gets by default from an elevated process would shut them out. The label keeps the
// pipe at the ordinary (medium) integrity level for the same reason.
std::wstring PipeProtection() {
  std::wstring sddl = L"D:(A;;GA;;;SY)(A;;GA;;;BA)";
  HANDLE token = nullptr;
  if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
    DWORD size = 0;
    if (GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size)) {
      LPWSTR text = nullptr;
      if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, &text)) {
        sddl += L"(A;;GRGW;;;" + std::wstring(text) + L")";
        LocalFree(text);
      }
    }
    CloseHandle(token);
  }
  return sddl + L"S:(ML;;NW;;;ME)";
}

}  // namespace

bool RunPipeServer(unsigned long pid, const LineHandler& handler) {
  wchar_t name[64];
  swprintf_s(name, L"\\\\.\\pipe\\bf6director-%lu", pid);

  PSECURITY_DESCRIPTOR descriptor = nullptr;
  SECURITY_ATTRIBUTES attributes{};
  attributes.nLength = sizeof(attributes);
  if (ConvertStringSecurityDescriptorToSecurityDescriptorW(PipeProtection().c_str(), SDDL_REVISION_1, &descriptor,
                                                           nullptr)) {
    attributes.lpSecurityDescriptor = descriptor;
  } else {
    log::Line("pipe: cannot build its protection (%lu); using the default", GetLastError());
  }

  int failures = 0;
  bool stopped = false;
  for (;;) {
    // FIRST_PIPE_INSTANCE: if anything else already owns this name, fail instead of joining it.
    HANDLE pipe = CreateNamedPipeW(
        name, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1u << 16,
        1u << 16, 0, descriptor ? &attributes : nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
      log::Line("pipe: CreateNamedPipe failed (%lu)", GetLastError());
      if (++failures >= 20) break;
      Sleep(250);
      continue;
    }
    failures = 0;
    const bool connected = ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED;
    const bool stop = connected && ServeClient(pipe, handler);
    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
    if (stop) {
      stopped = true;
      break;
    }
  }
  if (descriptor) LocalFree(descriptor);
  return stopped;
}

}  // namespace bf6d
