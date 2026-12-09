#include "check.h"
#include "core/watch_registers.h"

using namespace bf6d;

namespace {

void TestDr7ArmsEachAddressForWrites() {
  // Slot 0, 8 bytes: local enable (bit 0), RW 01 (bits 16-17), LEN 10 (bits 18-19).
  CHECK(WatchDr7(1, 8) == 0x90001ull);
  // Four slots of 4 bytes: enables 0x55, RW 01 and LEN 11 in each slot's four bits.
  CHECK(WatchDr7(4, 4) == 0xDDDD0055ull);
  CHECK(WatchDr7(2, 1) == 0x110005ull);
  CHECK(WatchDr7(1, 2) == 0x50001ull);
  CHECK(WatchDr7(0, 4) == 0);
}

WatchRegisters Armed() {
  WatchRegisters r;
  r.dr[0] = 0x1000;
  r.dr[1] = 0x2000;
  r.dr[2] = 0;
  r.dr[3] = 0;
  r.dr6 = 0xFFFF0FF1ull;              // slot 0 hit
  r.dr7 = WatchDr7(2, 8) | 0x400;     // bit 10 is always set by the processor
  return r;
}

void TestAWatchThatIsOnSendsTheThreadBackArmed() {
  WatchRegisters r = Armed();
  AfterWatchTrap(true, &r);
  CHECK(r.dr6 == 0);
  CHECK(r.dr[0] == 0x1000 && r.dr[1] == 0x2000);
  CHECK(r.dr7 == (WatchDr7(2, 8) | 0x400));
}

// Windows gives a thread back the registers its exception record holds, not those Stop set while it
// was on its way (2026-12-09 review: a thread mid-trap at Stop went back armed, and its next write,
// after the handler was gone, was an exception nobody handled).
void TestAWatchThatIsOffSendsNobodyBackArmed() {
  WatchRegisters r = Armed();
  AfterWatchTrap(false, &r);
  CHECK(r.dr6 == 0);
  CHECK(r.dr[0] == 0 && r.dr[1] == 0 && r.dr[2] == 0 && r.dr[3] == 0);
  CHECK((r.dr7 & 0xFFull) == 0);          // no slot enabled, locally or globally
  CHECK((r.dr7 & 0xFFFF0000ull) == 0);    // no slot's kind or length left
  CHECK((r.dr7 & 0x400ull) == 0x400ull);  // the rest as it was
  // Global enables too, in case another hand set them.
  r = Armed();
  r.dr7 |= 0xAA;
  AfterWatchTrap(false, &r);
  CHECK((r.dr7 & 0xFFull) == 0);
}

}  // namespace

int main() {
  TestDr7ArmsEachAddressForWrites();
  TestAWatchThatIsOnSendsTheThreadBackArmed();
  TestAWatchThatIsOffSendsNobodyBackArmed();
  return test::Finish("watch_registers_tests");
}
