#pragma once

// JSON (RFC 8259) for the files the editor keeps: a tree of values, a writer that lays the tree
// out for a person to read and for a change to show line by line, and a reader that says where a
// text goes wrong. Numbers are doubles. Nothing here throws.

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bf6d::json {

// One JSON value: null, true or false, a number, a string, an array or an object. An object
// keeps its members in the order they were set or read, and each name once.
class Value {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };

  Value();                                 // null
  static Value Bool(bool b);
  static Value Number(double n);
  static Value String(std::string s);
  static Value Array();                    // an empty one
  static Value Object();                   // an empty one

  Type type() const { return type_; }
  bool is_null() const { return type_ == Type::Null; }
  bool is_bool() const { return type_ == Type::Bool; }
  bool is_number() const { return type_ == Type::Number; }
  bool is_string() const { return type_ == Type::String; }
  bool is_array() const { return type_ == Type::Array; }
  bool is_object() const { return type_ == Type::Object; }

  // The value as C++ has it; `fallback` when it is of another type.
  bool as_bool(bool fallback = false) const;
  double as_number(double fallback = 0) const;
  // A number rounded to the nearest int (halves away from zero) and held to int's range;
  // `fallback` when the value is not a number, or not a finite one.
  int as_int(int fallback = 0) const;
  // A string's text; empty when the value is not a string.
  const std::string& as_string() const;

  // An array's items; none for anything else.
  const std::vector<Value>& items() const;
  // Appends to an array. A value that is not an array (a null, say) becomes an empty one first.
  void Push(Value v);

  // An object's members, in their order; none for anything else.
  const std::vector<std::pair<std::string, Value>>& members() const;
  // An object's member of that name; null when there is none, or when this is not an object.
  const Value* Find(std::string_view key) const;
  // Replaces the member of that name where it stands, or appends one. A value that is not an
  // object (a null, say) becomes an empty one first. Returns the value as stored; the reference
  // holds until this object is changed again.
  Value& Set(std::string key, Value v);

 private:
  friend class Reader;                     // json.cpp: Parse fills objects in place

  Type type_ = Type::Null;
  bool bool_ = false;
  double number_ = 0;
  std::string string_;
  std::vector<Value> items_;
  std::vector<std::pair<std::string, Value>> members_;
};

// The value as the text of a file: two spaces of indent a level and one member or item a line,
// but an array of numbers only (or an empty one) on one line, as [0, 60, 120]. A whole number a
// double holds exactly is written without a decimal point, any other number with up to nine
// significant digits (%.9g), which is enough to give back any float exactly; a number that is not
// finite is written as null. Strings are escaped as JSON needs, and UTF-8 goes through as it is.
// The text ends with a newline.
std::string Write(const Value& value);

// Reads a text that is one JSON value with nothing but whitespace around it; a UTF-8 byte order
// mark at the start is skipped. \u escapes become UTF-8, a surrogate pair one character. Refused:
// half a surrogate pair on its own, a control character in a string, a trailing comma, a leading
// zero, NaN and Infinity, comments, a number too large for a double, and arrays and objects more
// than 64 deep. On failure `*out` is untouched and `*error` says where, lines and columns
// (characters) counted from 1: "line 3, column 14: expected ':'". Either pointer may be null.
bool Parse(std::string_view text, Value* out, std::string* error);

}  // namespace bf6d::json
