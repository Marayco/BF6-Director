#include "check.h"
#include "core/last_words.h"

using namespace bf6d;

namespace {

void TestAFrameInAModuleIsItsNameAndOffset() {
  // The offset is what bf6director.map names; the folder says nothing a reader needs.
  CHECK(StackFrameLine(3, 0x7FFFDC1C33B3, "F:\\x\\build\\live\\bf6director-23588-34bec9d.dll", 0x7FFFDC110000) ==
        "  #3 bf6director-23588-34bec9d.dll+0xB33B3");
  CHECK(StackFrameLine(0, 0x180001000, "bf6director.dll", 0x180000000) == "  #0 bf6director.dll+0x1000");
  CHECK(StackFrameLine(1, 0x140001000, "C:/games/bf6.exe", 0x140000000) == "  #1 bf6.exe+0x1000");
}

void TestAFrameNoModuleHoldsIsItsAddress() {
  CHECK(StackFrameLine(7, 0x7FF8E4ACDDA7, "", 0) == "  #7 0x7FF8E4ACDDA7");
  // A base above the address is not the module that holds it.
  CHECK(StackFrameLine(2, 0x1000, "a.dll", 0x2000) == "  #2 0x1000");
}

}  // namespace

int main() {
  TestAFrameInAModuleIsItsNameAndOffset();
  TestAFrameNoModuleHoldsIsItsAddress();
  return test::Finish("last_words_tests");
}
