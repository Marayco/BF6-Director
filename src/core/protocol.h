#pragma once

// The text protocol spoken over the plugin's named pipe.
//
// A request is one line of whitespace-separated tokens. A reply is one line holding a single
// JSON object that always carries "ok". Portable: no Windows or engine dependencies, so the
// tool, the plugin and the tests share it.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bf6d::protocol {

inline constexpr int kProtocolVersion = 1;

// Splits a command line into tokens. Whitespace separates tokens; double quotes keep text
// with spaces together, and inside quotes \" and \\ are escapes. Returns false and sets
// `error` when a quote is left open.
bool Tokenize(std::string_view line, std::vector<std::string>* out, std::string* error);

// Unsigned integer in decimal, or in hexadecimal with a 0x prefix. Rejects empty text,
// signs, surrounding spaces, trailing characters and values that do not fit. Leaves `out`
// untouched on failure.
bool ParseU64(std::string_view text, uint64_t* out);

// An address is a number, or "<module>+<number>", or "<module>" alone. The module is "exe"
// for the main executable or a module file name such as "d3d12.dll". An empty `module`
// means `offset` is absolute.
struct AddressExpr {
  std::string module;
  uint64_t offset{0};
};
bool ParseAddress(std::string_view text, AddressExpr* out);

// Hex payload: "DE AD be ef" or "deadbeef". Spaces may separate bytes but not split one.
bool ParseHexBytes(std::string_view text, std::vector<uint8_t>* out);
std::string ToHex(const uint8_t* data, size_t size);

// JSON string body (no surrounding quotes) with quotes, backslashes and control characters
// escaped, so a reply always stays on one line.
std::string Escape(std::string_view text);

// Writer for a one-line JSON object. Keys are written as given and must not need escaping.
class Reply {
 public:
  Reply& Bool(std::string_view key, bool value);
  Reply& U64(std::string_view key, uint64_t value);
  Reply& Addr(std::string_view key, uint64_t value);  // "0x..." string
  Reply& Str(std::string_view key, std::string_view value);
  Reply& Raw(std::string_view key, std::string_view json);  // value is already JSON
  std::string Done() const;

 private:
  void Key(std::string_view key);
  std::string body_;
};

// {"ok":false,"error":"<message>"}
std::string Error(std::string_view message);

}  // namespace bf6d::protocol
