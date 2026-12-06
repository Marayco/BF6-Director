// Command-line protocol shared by the plugin and the bf6d tool: tokens, numbers, addresses,
// hex payloads and one-line JSON replies.

#include "core/protocol.h"

#include <cstdint>
#include <string>
#include <vector>

#include "check.h"

using namespace bf6d::protocol;

namespace {

std::vector<std::string> Tokens(const char* line, bool* ok = nullptr) {
  std::vector<std::string> out;
  std::string error;
  const bool result = Tokenize(line, &out, &error);
  if (ok) *ok = result;
  return out;
}

void TokenizeSplitsOnWhitespace() {
  const auto t = Tokens("  r   0x140000000\t64  ");
  CHECK(t.size() == 3);
  CHECK(t.size() == 3 && t[0] == "r" && t[1] == "0x140000000" && t[2] == "64");
}

void TokenizeKeepsQuotedTextTogether() {
  const auto t = Tokens("scan \"48 8B ?? 05\" .text");
  CHECK(t.size() == 3);
  CHECK(t.size() == 3 && t[1] == "48 8B ?? 05" && t[2] == ".text");
}

void TokenizeHandlesEscapesInsideQuotes() {
  const auto t = Tokens("log \"say \\\"hi\\\" \\\\ now\"");
  CHECK(t.size() == 2);
  CHECK(t.size() == 2 && t[1] == "say \"hi\" \\ now");
}

void TokenizeAcceptsEmptyLineAndEmptyQuotes() {
  bool ok = false;
  CHECK(Tokens("", &ok).empty() && ok);
  CHECK(Tokens("   \r\n", &ok).empty() && ok);
  const auto t = Tokens("log \"\"", &ok);
  CHECK(ok && t.size() == 2 && t[1].empty());
}

void TokenizeRejectsUnterminatedQuote() {
  std::vector<std::string> out;
  std::string error;
  CHECK(!Tokenize("log \"never closed", &out, &error));
  CHECK(!error.empty());
}

void ParseU64ReadsDecimalAndHex() {
  uint64_t v = 0;
  CHECK(ParseU64("0", &v) && v == 0);
  CHECK(ParseU64("64", &v) && v == 64);
  CHECK(ParseU64("0x140000000", &v) && v == 0x140000000ull);
  CHECK(ParseU64("0XfFfF", &v) && v == 0xFFFF);
  CHECK(ParseU64("18446744073709551615", &v) && v == UINT64_MAX);
  CHECK(ParseU64("0xFFFFFFFFFFFFFFFF", &v) && v == UINT64_MAX);
}

void ParseU64RejectsBadText() {
  uint64_t v = 7;
  CHECK(!ParseU64("", &v));
  CHECK(!ParseU64("0x", &v));
  CHECK(!ParseU64("-1", &v));
  CHECK(!ParseU64("+1", &v));
  CHECK(!ParseU64("12abc", &v));
  CHECK(!ParseU64("0x12g", &v));
  CHECK(!ParseU64(" 12", &v));
  CHECK(!ParseU64("18446744073709551616", &v));    // 2^64
  CHECK(!ParseU64("0x10000000000000000", &v));     // 2^64
  CHECK(v == 7);  // output untouched on failure
}

void ParseAddressReadsPlainNumbers() {
  AddressExpr a;
  CHECK(ParseAddress("0x149856950", &a) && a.module.empty() && a.offset == 0x149856950ull);
  CHECK(ParseAddress("4096", &a) && a.module.empty() && a.offset == 4096);
}

void ParseAddressReadsModuleRelativeForms() {
  AddressExpr a;
  CHECK(ParseAddress("exe+0x9856950", &a) && a.module == "exe" && a.offset == 0x9856950ull);
  CHECK(ParseAddress("d3d12.dll+0x10", &a) && a.module == "d3d12.dll" && a.offset == 0x10);
  CHECK(ParseAddress("exe", &a) && a.module == "exe" && a.offset == 0);
  CHECK(ParseAddress("Engine.Render.Core2.PlatformPcDx12.retail.dll+8", &a) &&
        a.module == "Engine.Render.Core2.PlatformPcDx12.retail.dll" && a.offset == 8);
}

void ParseAddressRejectsBadText() {
  AddressExpr a;
  CHECK(!ParseAddress("", &a));
  CHECK(!ParseAddress("+0x10", &a));
  CHECK(!ParseAddress("exe+", &a));
  CHECK(!ParseAddress("exe+zz", &a));
  CHECK(!ParseAddress("exe+1+2", &a));
}

void ParseHexBytesReadsBothSpellings() {
  std::vector<uint8_t> b;
  CHECK(ParseHexBytes("DE AD be ef", &b) && b == std::vector<uint8_t>({0xDE, 0xAD, 0xBE, 0xEF}));
  CHECK(ParseHexBytes("0000803f", &b) && b == std::vector<uint8_t>({0x00, 0x00, 0x80, 0x3F}));
  CHECK(ParseHexBytes("7", &b) == false);
}

void ParseHexBytesRejectsBadText() {
  std::vector<uint8_t> b;
  CHECK(!ParseHexBytes("", &b));
  CHECK(!ParseHexBytes("   ", &b));
  CHECK(!ParseHexBytes("abc", &b));     // odd digit count
  CHECK(!ParseHexBytes("zz", &b));
  CHECK(!ParseHexBytes("a b", &b));     // a byte may not be split by a space
}

void ToHexRoundTrips() {
  const uint8_t data[] = {0x00, 0x7F, 0x80, 0xFF};
  const std::string hex = ToHex(data, sizeof(data));
  CHECK(hex == "007f80ff");
  std::vector<uint8_t> back;
  CHECK(ParseHexBytes(hex, &back) && back == std::vector<uint8_t>(data, data + sizeof(data)));
  CHECK(ToHex(nullptr, 0).empty());
}

void ReplyWritesOneJsonObject() {
  Reply r;
  r.Bool("ok", true).U64("pid", 1234).Addr("base", 0x140000000ull).Str("exe", "bf6.exe");
  CHECK(r.Done() == "{\"ok\":true,\"pid\":1234,\"base\":\"0x140000000\",\"exe\":\"bf6.exe\"}");
  CHECK(Reply().Done() == "{}");
}

void ReplyEscapesStringsAndKeepsRawJson() {
  Reply r;
  r.Str("path", "E:\\Battlefield 6\\SP\\bf6.exe").Str("note", "line1\nline2\t\"q\"");
  r.Raw("list", "[1,2]");
  CHECK(r.Done() ==
        "{\"path\":\"E:\\\\Battlefield 6\\\\SP\\\\bf6.exe\","
        "\"note\":\"line1\\nline2\\t\\\"q\\\"\",\"list\":[1,2]}");
  // Control characters must not break the one-line framing.
  const std::string one_line = Reply().Str("s", std::string("a\x01" "b\r\n")).Done();
  CHECK(one_line.find('\n') == std::string::npos && one_line.find('\r') == std::string::npos);
  CHECK(one_line == "{\"s\":\"a\\u0001b\\r\\n\"}");
}

void ErrorReplyCarriesTheMessage() {
  CHECK(Error("unknown command: zap") == "{\"ok\":false,\"error\":\"unknown command: zap\"}");
}

}  // namespace

int main() {
  TokenizeSplitsOnWhitespace();
  TokenizeKeepsQuotedTextTogether();
  TokenizeHandlesEscapesInsideQuotes();
  TokenizeAcceptsEmptyLineAndEmptyQuotes();
  TokenizeRejectsUnterminatedQuote();
  ParseU64ReadsDecimalAndHex();
  ParseU64RejectsBadText();
  ParseAddressReadsPlainNumbers();
  ParseAddressReadsModuleRelativeForms();
  ParseAddressRejectsBadText();
  ParseHexBytesReadsBothSpellings();
  ParseHexBytesRejectsBadText();
  ToHexRoundTrips();
  ReplyWritesOneJsonObject();
  ReplyEscapesStringsAndKeepsRawJson();
  ErrorReplyCarriesTheMessage();
  return test::Finish("protocol_tests");
}
