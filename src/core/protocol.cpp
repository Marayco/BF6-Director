#include "core/protocol.h"

#include <cstdio>

namespace bf6d::protocol {
namespace {

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

int HexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

}  // namespace

bool Tokenize(std::string_view line, std::vector<std::string>* out, std::string* error) {
  out->clear();
  size_t i = 0;
  while (i < line.size()) {
    while (i < line.size() && IsSpace(line[i])) ++i;
    if (i >= line.size()) break;
    std::string token;
    if (line[i] == '"') {
      ++i;
      bool closed = false;
      while (i < line.size()) {
        const char c = line[i++];
        if (c == '\\' && i < line.size() && (line[i] == '"' || line[i] == '\\')) {
          token.push_back(line[i++]);
        } else if (c == '"') {
          closed = true;
          break;
        } else {
          token.push_back(c);
        }
      }
      if (!closed) {
        out->clear();
        if (error) *error = "unterminated quote";
        return false;
      }
    } else {
      while (i < line.size() && !IsSpace(line[i])) token.push_back(line[i++]);
    }
    out->push_back(std::move(token));
  }
  return true;
}

bool ParseU64(std::string_view text, uint64_t* out) {
  if (text.empty()) return false;
  uint64_t value = 0;
  if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
    if (text.size() - 2 > 16) return false;
    for (size_t i = 2; i < text.size(); ++i) {
      const int d = HexDigit(text[i]);
      if (d < 0) return false;
      value = (value << 4) | static_cast<uint64_t>(d);
    }
  } else {
    for (const char c : text) {
      if (c < '0' || c > '9') return false;
      const uint64_t d = static_cast<uint64_t>(c - '0');
      if (value > (UINT64_MAX - d) / 10) return false;
      value = value * 10 + d;
    }
  }
  *out = value;
  return true;
}

bool ParseAddress(std::string_view text, AddressExpr* out) {
  if (text.empty()) return false;
  AddressExpr result;
  const size_t plus = text.find('+');
  if (plus == std::string_view::npos) {
    if (ParseU64(text, &result.offset)) {
      *out = std::move(result);
      return true;
    }
    // Not a number: a bare module name. A leading digit would be a malformed number.
    if (text[0] >= '0' && text[0] <= '9') return false;
    result.module.assign(text);
    *out = std::move(result);
    return true;
  }
  if (plus == 0 || text.find('+', plus + 1) != std::string_view::npos) return false;
  if (!ParseU64(text.substr(plus + 1), &result.offset)) return false;
  result.module.assign(text.substr(0, plus));
  *out = std::move(result);
  return true;
}

bool ParseHexBytes(std::string_view text, std::vector<uint8_t>* out) {
  std::vector<uint8_t> bytes;
  size_t i = 0;
  while (i < text.size()) {
    if (IsSpace(text[i])) {
      ++i;
      continue;
    }
    if (i + 1 >= text.size()) return false;
    const int hi = HexDigit(text[i]);
    const int lo = HexDigit(text[i + 1]);
    if (hi < 0 || lo < 0) return false;
    bytes.push_back(static_cast<uint8_t>((hi << 4) | lo));
    i += 2;
  }
  if (bytes.empty()) return false;
  *out = std::move(bytes);
  return true;
}

std::string ToHex(const uint8_t* data, size_t size) {
  static const char kDigits[] = "0123456789abcdef";
  std::string out;
  if (!data) return out;
  out.resize(size * 2);
  for (size_t i = 0; i < size; ++i) {
    out[i * 2] = kDigits[data[i] >> 4];
    out[i * 2 + 1] = kDigits[data[i] & 0xF];
  }
  return out;
}

std::string Escape(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 8);
  for (const char ch : text) {
    const unsigned char c = static_cast<unsigned char>(ch);
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
          out += buf;
        } else {
          out.push_back(ch);
        }
        break;
    }
  }
  return out;
}

void Reply::Key(std::string_view key) {
  if (!body_.empty()) body_.push_back(',');
  body_.push_back('"');
  body_.append(key);
  body_.append("\":");
}

Reply& Reply::Bool(std::string_view key, bool value) {
  Key(key);
  body_.append(value ? "true" : "false");
  return *this;
}

Reply& Reply::U64(std::string_view key, uint64_t value) {
  Key(key);
  body_.append(std::to_string(value));
  return *this;
}

Reply& Reply::Addr(std::string_view key, uint64_t value) {
  char buf[24];
  std::snprintf(buf, sizeof(buf), "\"0x%llX\"", static_cast<unsigned long long>(value));
  Key(key);
  body_.append(buf);
  return *this;
}

Reply& Reply::Str(std::string_view key, std::string_view value) {
  Key(key);
  body_.push_back('"');
  body_.append(Escape(value));
  body_.push_back('"');
  return *this;
}

Reply& Reply::Raw(std::string_view key, std::string_view json) {
  Key(key);
  body_.append(json);
  return *this;
}

std::string Reply::Done() const { return "{" + body_ + "}"; }

std::string Error(std::string_view message) {
  return Reply().Bool("ok", false).Str("error", message).Done();
}

}  // namespace bf6d::protocol
