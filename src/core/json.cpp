#include "core/json.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <unordered_map>

namespace bf6d::json {
namespace {

// Arrays and objects inside one another: the outermost is the first level.
constexpr int kMaxDepth = 64;

// Every whole number up to this size (2^53) is a double exactly.
constexpr double kExactWhole = 9007199254740992.0;

// What a value of another type gives for its text, its items and its members.
const std::string kNoText;
const std::vector<Value> kNoItems;
const std::vector<std::pair<std::string, Value>> kNoMembers;

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

int HexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

void AppendUtf8(uint32_t code, std::string* out) {
  if (code < 0x80) {
    out->push_back(static_cast<char>(code));
  } else if (code < 0x800) {
    out->push_back(static_cast<char>(0xC0 | (code >> 6)));
    out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
  } else if (code < 0x10000) {
    out->push_back(static_cast<char>(0xE0 | (code >> 12)));
    out->push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
  } else {
    out->push_back(static_cast<char>(0xF0 | (code >> 18)));
    out->push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
  }
}

void WriteString(std::string_view text, std::string* out) {
  out->push_back('"');
  for (const char ch : text) {
    switch (ch) {
      case '"': out->append("\\\""); break;
      case '\\': out->append("\\\\"); break;
      case '\n': out->append("\\n"); break;
      case '\r': out->append("\\r"); break;
      case '\t': out->append("\\t"); break;
      case '\b': out->append("\\b"); break;
      case '\f': out->append("\\f"); break;
      default:
        if (static_cast<unsigned char>(ch) < 0x20) {
          char escape[8];
          std::snprintf(escape, sizeof(escape), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(ch)));
          out->append(escape);
        } else {
          out->push_back(ch);   // UTF-8 goes through as it is
        }
        break;
    }
  }
  out->push_back('"');
}

void WriteNumber(double number, std::string* out) {
  if (!std::isfinite(number)) {
    out->append("null");
    return;
  }
  if (number == 0) {
    out->append(std::signbit(number) ? "-0" : "0");   // the sign of a zero is kept
    return;
  }
  char text[32];
  if (std::floor(number) == number && std::fabs(number) <= kExactWhole) {
    std::snprintf(text, sizeof(text), "%lld", static_cast<long long>(number));
  } else {
    std::snprintf(text, sizeof(text), "%.9g", number);
  }
  out->append(text);
}

// An array goes on one line when it holds numbers only, or nothing.
bool OnOneLine(const Value& array) {
  for (const Value& item : array.items()) {
    if (!item.is_number()) return false;
  }
  return true;
}

void Indent(int depth, std::string* out) { out->append(static_cast<size_t>(depth) * 2, ' '); }

// Writes `value` from where the line has got to; the lines after its first are indented
// `depth` levels, its closing bracket too.
void WriteValue(const Value& value, int depth, std::string* out) {
  switch (value.type()) {
    case Value::Type::Null:
      out->append("null");
      return;
    case Value::Type::Bool:
      out->append(value.as_bool() ? "true" : "false");
      return;
    case Value::Type::Number:
      WriteNumber(value.as_number(), out);
      return;
    case Value::Type::String:
      WriteString(value.as_string(), out);
      return;
    case Value::Type::Array: {
      const std::vector<Value>& entries = value.items();
      if (OnOneLine(value)) {
        out->push_back('[');
        for (size_t i = 0; i < entries.size(); ++i) {
          if (i > 0) out->append(", ");
          WriteNumber(entries[i].as_number(), out);
        }
        out->push_back(']');
        return;
      }
      out->append("[\n");
      for (size_t i = 0; i < entries.size(); ++i) {
        Indent(depth + 1, out);
        WriteValue(entries[i], depth + 1, out);
        out->append(i + 1 < entries.size() ? ",\n" : "\n");
      }
      Indent(depth, out);
      out->push_back(']');
      return;
    }
    case Value::Type::Object: {
      const std::vector<std::pair<std::string, Value>>& fields = value.members();
      if (fields.empty()) {
        out->append("{}");
        return;
      }
      out->append("{\n");
      for (size_t i = 0; i < fields.size(); ++i) {
        Indent(depth + 1, out);
        WriteString(fields[i].first, out);
        out->append(": ");
        WriteValue(fields[i].second, depth + 1, out);
        out->append(i + 1 < fields.size() ? ",\n" : "\n");
      }
      Indent(depth, out);
      out->push_back('}');
      return;
    }
  }
}

}  // namespace

Value::Value() = default;

Value Value::Bool(bool b) {
  Value value;
  value.type_ = Type::Bool;
  value.bool_ = b;
  return value;
}

Value Value::Number(double n) {
  Value value;
  value.type_ = Type::Number;
  value.number_ = n;
  return value;
}

Value Value::String(std::string s) {
  Value value;
  value.type_ = Type::String;
  value.string_ = std::move(s);
  return value;
}

Value Value::Array() {
  Value value;
  value.type_ = Type::Array;
  return value;
}

Value Value::Object() {
  Value value;
  value.type_ = Type::Object;
  return value;
}

bool Value::as_bool(bool fallback) const { return type_ == Type::Bool ? bool_ : fallback; }

double Value::as_number(double fallback) const { return type_ == Type::Number ? number_ : fallback; }

int Value::as_int(int fallback) const {
  if (type_ != Type::Number || !std::isfinite(number_)) return fallback;
  constexpr int kMost = std::numeric_limits<int>::max();
  constexpr int kLeast = std::numeric_limits<int>::min();
  const double rounded = std::round(number_);
  if (rounded >= static_cast<double>(kMost)) return kMost;
  if (rounded <= static_cast<double>(kLeast)) return kLeast;
  return static_cast<int>(rounded);
}

const std::string& Value::as_string() const { return type_ == Type::String ? string_ : kNoText; }

const std::vector<Value>& Value::items() const { return type_ == Type::Array ? items_ : kNoItems; }

void Value::Push(Value v) {
  if (type_ != Type::Array) *this = Array();
  items_.push_back(std::move(v));
}

const std::vector<std::pair<std::string, Value>>& Value::members() const {
  return type_ == Type::Object ? members_ : kNoMembers;
}

const Value* Value::Find(std::string_view key) const {
  if (type_ != Type::Object) return nullptr;
  for (const std::pair<std::string, Value>& member : members_) {
    if (member.first == key) return &member.second;
  }
  return nullptr;
}

Value& Value::Set(std::string key, Value v) {
  if (type_ != Type::Object) *this = Object();
  for (std::pair<std::string, Value>& member : members_) {
    if (member.first == key) {
      member.second = std::move(v);
      return member.second;
    }
  }
  members_.emplace_back(std::move(key), std::move(v));
  return members_.back().second;
}

// Reads one text into a value. A class of its own, and Value's friend, so that an object is
// filled in place and a name given twice in it is found at once, however many members it has.
class Reader {
 public:
  explicit Reader(std::string_view text) : text_(text) {}

  bool Read(Value* out) {
    // A byte order mark, which some editors put first, is not part of the text.
    if (text_.size() >= 3 && static_cast<unsigned char>(text_[0]) == 0xEF &&
        static_cast<unsigned char>(text_[1]) == 0xBB && static_cast<unsigned char>(text_[2]) == 0xBF) {
      start_ = 3;
      pos_ = 3;
    }
    if (!ReadValue(out, 0)) return false;
    SkipSpace();
    if (AtEnd()) return true;
    return Fail(pos_, At('/') ? "comments are not allowed in JSON" : "unexpected text after the value");
  }

  const std::string& error() const { return error_; }

 private:
  bool AtEnd() const { return pos_ >= text_.size(); }
  bool At(char c) const { return pos_ < text_.size() && text_[pos_] == c; }

  void SkipSpace() {
    while (pos_ < text_.size() && IsSpace(text_[pos_])) ++pos_;
  }

  // Fails at byte `at`, naming its line and its column. A column is a character: the bytes that
  // continue a UTF-8 character do not count.
  bool Fail(size_t at, const std::string& message) {
    const size_t end = at < text_.size() ? at : text_.size();
    size_t line = 1;
    size_t line_start = start_;
    for (size_t i = start_; i < end; ++i) {
      if (text_[i] == '\n') {
        ++line;
        line_start = i + 1;
      }
    }
    size_t column = 1;
    for (size_t i = line_start; i < end; ++i) {
      if ((static_cast<unsigned char>(text_[i]) & 0xC0) != 0x80) ++column;
    }
    error_ = "line " + std::to_string(line) + ", column " + std::to_string(column) + ": " + message;
    return false;
  }

  // Fails where the reader is, saying what should have been there.
  bool Expected(const char* what) {
    if (At('/')) return Fail(pos_, "comments are not allowed in JSON");
    return Fail(pos_, std::string(AtEnd() ? "unexpected end of text, expected " : "expected ") + what);
  }

  // True, having failed, when an array or object at `depth` would be one level too many.
  bool TooDeep(int depth) {
    if (depth <= kMaxDepth) return false;
    Fail(pos_, "arrays and objects nested deeper than " + std::to_string(kMaxDepth) + " levels");
    return true;
  }

  // `depth`: how many arrays and objects the value is inside.
  bool ReadValue(Value* out, int depth) {
    SkipSpace();
    if (AtEnd()) return Expected("a value");
    const char c = text_[pos_];
    if (c == '{') return ReadObject(out, depth + 1);
    if (c == '[') return ReadArray(out, depth + 1);
    if (c == '"') {
      std::string chars;
      if (!ReadString(&chars)) return false;
      *out = Value::String(std::move(chars));
      return true;
    }
    if (c == '-' || IsDigit(c)) return ReadNumber(out);
    if (IsLetter(c)) return ReadWord(out);
    return Expected("a value");
  }

  bool ReadArray(Value* out, int depth) {
    if (TooDeep(depth)) return false;
    ++pos_;  // the '['
    Value array = Value::Array();
    SkipSpace();
    if (At(']')) {
      ++pos_;
      *out = std::move(array);
      return true;
    }
    for (;;) {
      Value item;
      if (!ReadValue(&item, depth)) return false;
      array.Push(std::move(item));
      SkipSpace();
      if (At(']')) {
        ++pos_;
        break;
      }
      if (!At(',')) return Expected("',' or ']'");
      const size_t comma = pos_++;
      SkipSpace();
      if (At(']')) return Fail(comma, "trailing comma");
    }
    *out = std::move(array);
    return true;
  }

  bool ReadObject(Value* out, int depth) {
    if (TooDeep(depth)) return false;
    ++pos_;  // the '{'
    Value object = Value::Object();
    // Where each name stands among the members.
    std::unordered_map<std::string, size_t> places;
    SkipSpace();
    if (At('}')) {
      ++pos_;
      *out = std::move(object);
      return true;
    }
    for (;;) {
      SkipSpace();
      if (!At('"')) return Expected("a member name in double quotes");
      std::string name;
      if (!ReadString(&name)) return false;
      SkipSpace();
      if (!At(':')) return Expected("':'");
      ++pos_;
      Value member;
      if (!ReadValue(&member, depth)) return false;
      // A name given twice: the later value wins, in the earlier one's place, as Set has it.
      const auto known = places.find(name);
      if (known != places.end()) {
        object.members_[known->second].second = std::move(member);
      } else {
        places.emplace(name, object.members_.size());
        object.members_.emplace_back(std::move(name), std::move(member));
      }
      SkipSpace();
      if (At('}')) {
        ++pos_;
        break;
      }
      if (!At(',')) return Expected("',' or '}'");
      const size_t comma = pos_++;
      SkipSpace();
      if (At('}')) return Fail(comma, "trailing comma");
    }
    *out = std::move(object);
    return true;
  }

  // A string, from its opening quote where the reader is.
  bool ReadString(std::string* out) {
    const size_t open = pos_++;
    std::string chars;
    for (;;) {
      // A string ends on its own line: a line break in it means its closing quote is missing.
      if (AtEnd() || At('\n') || At('\r')) return Fail(open, "unterminated string");
      const char c = text_[pos_];
      if (c == '"') {
        ++pos_;
        break;
      }
      if (static_cast<unsigned char>(c) < 0x20) return Fail(pos_, "control character in a string");
      if (c != '\\') {
        chars.push_back(c);
        ++pos_;
        continue;
      }
      const size_t escape = pos_++;
      if (AtEnd()) return Fail(open, "unterminated string");
      const char kind = text_[pos_++];
      switch (kind) {
        case '"': chars.push_back('"'); break;
        case '\\': chars.push_back('\\'); break;
        case '/': chars.push_back('/'); break;
        case 'b': chars.push_back('\b'); break;
        case 'f': chars.push_back('\f'); break;
        case 'n': chars.push_back('\n'); break;
        case 'r': chars.push_back('\r'); break;
        case 't': chars.push_back('\t'); break;
        case 'u': {
          uint32_t code = 0;
          if (!ReadCodePoint(escape, &code)) return false;
          AppendUtf8(code, &chars);
          break;
        }
        default:
          return Fail(escape, "unknown escape");
      }
    }
    *out = std::move(chars);
    return true;
  }

  // The character of a \u escape whose backslash is at `escape`, read from just past its 'u'.
  // One past U+FFFF is two escapes in a row: a high surrogate, then a low one.
  bool ReadCodePoint(size_t escape, uint32_t* code) {
    uint32_t unit = 0;
    if (!ReadHex4(escape, &unit)) return false;
    if (unit >= 0xDC00 && unit <= 0xDFFF) return Fail(escape, "lone surrogate in a \\u escape");
    if (unit < 0xD800 || unit > 0xDBFF) {
      *code = unit;
      return true;
    }
    if (pos_ + 1 >= text_.size() || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
      return Fail(escape, "lone surrogate in a \\u escape");
    }
    const size_t second = pos_;
    pos_ += 2;
    uint32_t low = 0;
    if (!ReadHex4(second, &low)) return false;
    if (low < 0xDC00 || low > 0xDFFF) return Fail(escape, "lone surrogate in a \\u escape");
    *code = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
    return true;
  }

  bool ReadHex4(size_t escape, uint32_t* unit) {
    uint32_t value = 0;
    for (size_t i = 0; i < 4; ++i) {
      const int digit = pos_ + i < text_.size() ? HexDigit(text_[pos_ + i]) : -1;
      if (digit < 0) return Fail(escape, "a \\u escape needs four hex digits");
      value = (value << 4) | static_cast<uint32_t>(digit);
    }
    pos_ += 4;
    *unit = value;
    return true;
  }

  bool ReadNumber(Value* out) {
    const size_t start = pos_;
    if (At('-')) ++pos_;
    if (AtEnd() || !IsDigit(text_[pos_])) return Expected("a digit");
    if (At('0') && pos_ + 1 < text_.size() && IsDigit(text_[pos_ + 1])) {
      return Fail(start, "number with a leading zero");
    }
    while (pos_ < text_.size() && IsDigit(text_[pos_])) ++pos_;
    if (At('.')) {
      ++pos_;
      if (AtEnd() || !IsDigit(text_[pos_])) return Expected("a digit after the decimal point");
      while (pos_ < text_.size() && IsDigit(text_[pos_])) ++pos_;
    }
    if (At('e') || At('E')) {
      ++pos_;
      if (At('+') || At('-')) ++pos_;
      if (AtEnd() || !IsDigit(text_[pos_])) return Expected("a digit in the exponent");
      while (pos_ < text_.size() && IsDigit(text_[pos_])) ++pos_;
    }
    // The text is a number by JSON's grammar now; strtod turns it into a double.
    const std::string digits(text_.substr(start, pos_ - start));
    char* end = nullptr;
    const double number = std::strtod(digits.c_str(), &end);
    if (end != digits.c_str() + digits.size()) return Fail(start, "unreadable number");
    if (!std::isfinite(number)) return Fail(start, "number too large");
    *out = Value::Number(number);
    return true;
  }

  // true, false or null. Any other word is not JSON, NaN and Infinity among them.
  bool ReadWord(Value* out) {
    const size_t start = pos_;
    while (pos_ < text_.size() && (IsLetter(text_[pos_]) || IsDigit(text_[pos_]) || text_[pos_] == '_')) ++pos_;
    const std::string_view word = text_.substr(start, pos_ - start);
    if (word == "true") {
      *out = Value::Bool(true);
    } else if (word == "false") {
      *out = Value::Bool(false);
    } else if (word == "null") {
      *out = Value();
    } else {
      return Fail(start, "'" + std::string(word) + "' is not a JSON value");
    }
    return true;
  }

  std::string_view text_;
  size_t start_ = 0;   // where the text begins: past a byte order mark
  size_t pos_ = 0;     // where the reader is
  std::string error_;
};

std::string Write(const Value& value) {
  std::string out;
  WriteValue(value, 0, &out);
  out.push_back('\n');
  return out;
}

bool Parse(std::string_view text, Value* out, std::string* error) {
  Reader reader(text);
  Value value;
  if (!reader.Read(&value)) {
    if (error) *error = reader.error();
    return false;
  }
  if (out) *out = std::move(value);
  return true;
}

}  // namespace bf6d::json
