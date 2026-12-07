// The JSON the editor's files are written in: values, the writer's layout, and the reader's
// refusals with where they happen.

#include <cmath>
#include <limits>
#include <string>

#include "check.h"
#include "core/json.h"

using namespace bf6d::json;

namespace {

bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// True when `text` reads; the value goes to `*value`.
bool Reads(const std::string& text, Value* value) {
  std::string error;
  return Parse(text, value, &error);
}

// Why Parse refuses `text`. Empty when it reads it, or when it changes the value it was given.
std::string Refusal(const std::string& text) {
  Value value = Value::Number(7);
  std::string error;
  if (Parse(text, &value, &error)) return std::string();
  if (!value.is_number() || value.as_number() != 7) return std::string();
  return error;
}

// `levels` objects, each the only member of the one around it.
std::string NestedObjects(int levels) {
  std::string text;
  for (int i = 0; i < levels; ++i) text += "{\"a\": ";
  text += "1";
  for (int i = 0; i < levels; ++i) text += "}";
  return text;
}

void TestNumberForms() {
  Value value;
  CHECK(Reads("-0", &value) && value.is_number() && value.as_number() == 0.0 && std::signbit(value.as_number()));
  CHECK(Write(value) == "-0\n");                     // the sign of a zero is kept
  CHECK(Reads("0", &value) && !std::signbit(value.as_number()) && Write(value) == "0\n");
  CHECK(Reads("1e3", &value) && value.as_number() == 1000.0 && Write(value) == "1000\n");
  CHECK(Reads("1E+2", &value) && value.as_number() == 100.0);
  CHECK(Reads("25e-2", &value) && value.as_number() == 0.25);
  CHECK(Reads("0.5", &value) && value.as_number() == 0.5 && Write(value) == "0.5\n");
  CHECK(Reads("-12.25", &value) && value.as_number() == -12.25 && Write(value) == "-12.25\n");
  // A whole number a double holds exactly has no decimal point; any other number has nine
  // significant digits at most.
  CHECK(Write(Value::Number(600)) == "600\n");
  CHECK(Write(Value::Number(-3)) == "-3\n");
  CHECK(Write(Value::Number(9007199254740992.0)) == "9007199254740992\n");
  CHECK(Write(Value::Number(1e20)) == "1e+20\n");
  CHECK(Write(Value::Number(0.1f)) == "0.100000001\n");   // the float nearest 0.1, as nine digits tell it
  CHECK(Write(Value::Number(1.0 / 3.0)) == "0.333333333\n");
  // A number that is not finite is not JSON: it is written as null.
  CHECK(Write(Value::Number(std::numeric_limits<double>::infinity())) == "null\n");
  CHECK(Write(Value::Number(-std::numeric_limits<double>::infinity())) == "null\n");
  CHECK(Write(Value::Number(std::numeric_limits<double>::quiet_NaN())) == "null\n");
}

void TestFloatsComeBackExactly() {
  // Nine significant digits are enough to give back any float.
  const float floats[] = {0.1f, -3.75f, 1.0f / 3.0f, 123456.789f, 1e-3f, -2.5e-7f, 6.02214076e23f, 16777215.0f,
                          std::numeric_limits<float>::min(), std::numeric_limits<float>::denorm_min()};
  for (const float f : floats) {
    Value value;
    CHECK(Reads(Write(Value::Number(f)), &value) && static_cast<float>(value.as_number()) == f);
  }
}

void TestEscapes() {
  Value value;
  CHECK(Reads("\"q\\\" b\\\\ s\\/ \\b\\f\\n\\r\\t \\u0041\\u00e9\\u00E9 \\ud83c\\udfac\"", &value));
  // A surrogate pair is one character: U+1F3AC, four bytes of UTF-8.
  CHECK(value.as_string() == "q\" b\\ s/ \b\f\n\r\t A\xC3\xA9\xC3\xA9 \xF0\x9F\x8E\xAC");
  // Written back: the escapes JSON has names for, the slash as it is, UTF-8 as it is.
  CHECK(Write(value) == "\"q\\\" b\\\\ s/ \\b\\f\\n\\r\\t A\xC3\xA9\xC3\xA9 \xF0\x9F\x8E\xAC\"\n");
  // Other control characters as \u escapes, a NUL among them: in a string it is a character.
  CHECK(Write(Value::String(std::string("a\x01" "b\x1f" "c\0d", 7))) == "\"a\\u0001b\\u001fc\\u0000d\"\n");
  CHECK(Reads("\"a\\u0000b\"", &value) && value.as_string() == std::string("a\0b", 3));
}

void TestTheWrittenLayout() {
  Value object = Value::Object();
  object.Set("name", Value::String("Scene \"one\""));
  Value& keys = object.Set("keys", Value::Array());
  keys.Push(Value::Number(0));
  keys.Push(Value::Number(60));
  keys.Push(Value::Number(120));
  object.Set("none", Value::Array());
  object.Set("empty", Value::Object());
  Value mixed = Value::Array();
  mixed.Push(Value::Bool(true));
  mixed.Push(Value());
  mixed.Push(Value::Number(0.5));
  object.Set("mixed", std::move(mixed));
  Value inner = Value::Object();
  inner.Set("fov", Value::Number(55));
  object.Set("inner", std::move(inner));
  // Two spaces a level, a member a line; numbers only, or nothing, on one line.
  const std::string expected =
      "{\n"
      "  \"name\": \"Scene \\\"one\\\"\",\n"
      "  \"keys\": [0, 60, 120],\n"
      "  \"none\": [],\n"
      "  \"empty\": {},\n"
      "  \"mixed\": [\n"
      "    true,\n"
      "    null,\n"
      "    0.5\n"
      "  ],\n"
      "  \"inner\": {\n"
      "    \"fov\": 55\n"
      "  }\n"
      "}\n";
  CHECK(Write(object) == expected);
  CHECK(Write(Value()) == "null\n" && Write(Value::Bool(false)) == "false\n" && Write(Value::String("x")) == "\"x\"\n");
}

void TestTextComesBackAsItWas() {
  // Text in the writer's own layout reads, and writes back to the same text.
  const std::string text =
      "{\n"
      "  \"title\": \"First light\",\n"
      "  \"fps\": 24,\n"
      "  \"keys\": [0, -12.25, 1e+20],\n"
      "  \"flags\": [\n"
      "    true,\n"
      "    false,\n"
      "    null\n"
      "  ],\n"
      "  \"nested\": {\n"
      "    \"lists\": [\n"
      "      [1, 2],\n"
      "      []\n"
      "    ],\n"
      "    \"empty\": {}\n"
      "  }\n"
      "}\n";
  Value value;
  CHECK(Reads(text, &value) && Write(value) == text);
  // Text in any other layout comes out in the writer's, which then reads back the same.
  CHECK(Reads("{\"a\":[1,2],\"b\":{\"c\":\"d\"},\"e\":[{}]}", &value));
  const std::string laid_out = Write(value);
  CHECK(laid_out == "{\n  \"a\": [1, 2],\n  \"b\": {\n    \"c\": \"d\"\n  },\n  \"e\": [\n    {}\n  ]\n}\n");
  Value again;
  CHECK(Reads(laid_out, &again) && Write(again) == laid_out);
  // A name given twice: the later value, in the earlier one's place.
  CHECK(Reads("{\"a\": 1, \"b\": 2, \"a\": 3}", &value));
  CHECK(value.members().size() == 2 && value.members()[0].first == "a" && value.members()[1].first == "b");
  CHECK(value.Find("a") != nullptr && value.Find("a")->as_number() == 3);
}

void TestBrokenTextIsRefused() {
  CHECK(Has(Refusal("[1, 2,]"), "trailing comma"));
  CHECK(Has(Refusal("{\"a\": 1,}"), "trailing comma"));
  CHECK(Has(Refusal("\"never closed"), "unterminated string"));
  CHECK(Has(Refusal("[\"line\nbreak\"]"), "unterminated string"));   // a string ends on its line
  CHECK(Has(Refusal("\"a\tb\""), "control character"));
  CHECK(Has(Refusal("01"), "leading zero"));
  CHECK(Has(Refusal("[-012]"), "leading zero"));
  CHECK(Has(Refusal("\"\\ud83c\""), "lone surrogate"));                // a high half and nothing
  CHECK(Has(Refusal("\"\\ud83cx\""), "lone surrogate"));
  CHECK(Has(Refusal("\"\\ud83c\\u0041\""), "lone surrogate"));         // a high half and no low one
  CHECK(Has(Refusal("\"\\udfac\""), "lone surrogate"));                // a low half first
  CHECK(Has(Refusal("\"\\q\""), "unknown escape"));
  CHECK(Has(Refusal("\"\\u12g4\""), "four hex digits"));
  CHECK(Has(Refusal("{} x"), "after the value"));
  CHECK(Has(Refusal("[1] [2]"), "after the value"));
  CHECK(Has(Refusal("NaN"), "not a JSON value"));
  CHECK(Has(Refusal("Infinity"), "not a JSON value"));
  CHECK(Has(Refusal("[-Infinity]"), "expected a digit"));
  CHECK(Has(Refusal("tru"), "not a JSON value"));
  CHECK(Has(Refusal("// note\n1"), "comments"));
  CHECK(Has(Refusal("[1 /* note */]"), "comments"));
  CHECK(Has(Refusal("1."), "expected a digit"));
  CHECK(Has(Refusal("1e+"), "expected a digit"));
  CHECK(Has(Refusal(".5"), "expected a value"));
  CHECK(Has(Refusal("+1"), "expected a value"));
  CHECK(Has(Refusal("1e999"), "too large"));
  CHECK(Has(Refusal("[1 2]"), "expected ',' or ']'"));
  CHECK(Has(Refusal("{\"a\" 1}"), "expected ':'"));
  CHECK(Has(Refusal("{a: 1}"), "member name"));
  CHECK(Has(Refusal(""), "unexpected end of text"));
  CHECK(Has(Refusal("  \n "), "unexpected end of text"));
  CHECK(Has(Refusal("[1,"), "unexpected end of text"));
  // Nowhere to put the value or the reason: it still reads, or not.
  CHECK(!Parse("[", nullptr, nullptr) && Parse("[]", nullptr, nullptr));
}

void TestWhereItGoesWrong() {
  // Lines and columns count from 1, and a column is a character, however many bytes it takes.
  CHECK(Refusal("{\n  \"a\": 1,\n  \"b\" 2\n}") == "line 3, column 7: expected ':'");
  CHECK(Refusal("[\"\xC3\xA9\", x]") == "line 1, column 7: 'x' is not a JSON value");
  CHECK(Refusal("[1, 2,]") == "line 1, column 6: trailing comma");
  CHECK(Refusal("\n\n  \"open") == "line 3, column 3: unterminated string");   // where the string starts
}

void TestNestingIsLimited() {
  Value value;
  CHECK(Reads(std::string(64, '[') + std::string(64, ']'), &value));
  CHECK(Has(Refusal(std::string(65, '[') + std::string(65, ']')), "deeper than 64"));
  CHECK(Reads(NestedObjects(64), &value));
  CHECK(Has(Refusal(NestedObjects(65)), "deeper than 64"));
}

void TestAByteOrderMarkIsSkipped() {
  Value value;
  CHECK(Reads("\xEF\xBB\xBF{\"a\": [1]}", &value));
  CHECK(value.Find("a") != nullptr && value.Find("a")->items().size() == 1);
  // It is not a column of the first line.
  CHECK(Refusal("\xEF\xBB\xBF{]") == "line 1, column 2: expected a member name in double quotes");
  // Anywhere but at the start, it is text like any other.
  CHECK(Has(Refusal("[1]\xEF\xBB\xBF"), "after the value"));
}

void TestObjectsAndArrays() {
  Value object;                                      // null, until a member is set
  CHECK(object.is_null() && object.Find("a") == nullptr && object.members().empty());
  object.Set("a", Value::Number(1));                 // a null becomes an object
  CHECK(object.is_object() && object.Find("a") != nullptr && object.Find("a")->as_number() == 1);
  object.Set("b", Value::String("two"));
  Value& again = object.Set("a", Value::Bool(true));   // replaced where it stands
  again = Value::Bool(false);                          // and changed through the value as stored
  CHECK(object.members().size() == 2 && object.members()[0].first == "a" && object.members()[1].first == "b");
  CHECK(object.Find("a") != nullptr && object.Find("a")->is_bool() && !object.Find("a")->as_bool(true));
  CHECK(object.Find("b") != nullptr && object.Find("b")->as_string() == "two" && object.Find("c") == nullptr);
  Value& list = object.Set("c", Value());
  list.Push(Value::Number(5));                       // a null becomes an array
  list.Push(Value::String("six"));
  const Value* stored = object.Find("c");
  CHECK(stored != nullptr && stored->is_array() && stored->items().size() == 2 &&
        stored->items()[0].as_number() == 5 && stored->items()[1].as_string() == "six");
  // Anything but an array has no items, anything but an object no members.
  const Value number = Value::Number(3);
  CHECK(number.items().empty() && number.members().empty() && number.Find("a") == nullptr);
  CHECK(Value::Array().is_array() && Value::Array().items().empty());
  CHECK(Value::Object().is_object() && Value::Object().members().empty());
  // A value of another type becomes the container first.
  Value text = Value::String("x");
  text.Push(Value::Number(1));
  CHECK(text.is_array() && text.items().size() == 1 && text.as_string().empty());
  Value flag = Value::Bool(true);
  flag.Set("k", Value());
  CHECK(flag.is_object() && flag.members().size() == 1 && flag.Find("k") != nullptr && flag.Find("k")->is_null());
}

void TestTheWrongTypeGivesTheFallback() {
  CHECK(Value::Bool(true).as_bool() && !Value::Bool(false).as_bool(true));
  CHECK(Value::Number(1).as_bool(true) && !Value::Number(1).as_bool());   // a number is not a bool
  CHECK(Value().as_number(4) == 4 && Value::String("5").as_number() == 0);
  CHECK(Value::Number(-2.5).as_number(9) == -2.5);
  CHECK(Value::Number(3).as_string().empty() && Value::String("x").as_string() == "x");
  CHECK(Value().type() == Value::Type::Null && Value::String("").type() == Value::Type::String);
}

void TestIntsAreRoundedAndClamped() {
  CHECK(Value::Number(2.4).as_int() == 2);
  CHECK(Value::Number(2.5).as_int() == 3);
  CHECK(Value::Number(-2.5).as_int() == -3);         // halves away from zero
  CHECK(Value::Number(-0.4).as_int() == 0);
  CHECK(Value::Number(23.976).as_int() == 24);
  CHECK(Value::Number(2147483647.0).as_int() == std::numeric_limits<int>::max());
  CHECK(Value::Number(1e12).as_int() == std::numeric_limits<int>::max());    // held to int's range
  CHECK(Value::Number(-1e12).as_int() == std::numeric_limits<int>::min());
  CHECK(Value::Number(std::numeric_limits<double>::infinity()).as_int(7) == 7);
  CHECK(Value::Number(std::numeric_limits<double>::quiet_NaN()).as_int(7) == 7);
  CHECK(Value().as_int(7) == 7 && Value::String("3").as_int(7) == 7 && Value::Bool(true).as_int(7) == 7);
}

}  // namespace

int main() {
  TestNumberForms();
  TestFloatsComeBackExactly();
  TestEscapes();
  TestTheWrittenLayout();
  TestTextComesBackAsItWas();
  TestBrokenTextIsRefused();
  TestWhereItGoesWrong();
  TestNestingIsLimited();
  TestAByteOrderMarkIsSkipped();
  TestObjectsAndArrays();
  TestTheWrongTypeGivesTheFallback();
  TestIntsAreRoundedAndClamped();
  return test::Finish("json_tests");
}
