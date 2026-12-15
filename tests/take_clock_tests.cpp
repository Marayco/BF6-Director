#include "core/take_clock.h"

#include <cmath>

#include "check.h"

using namespace bf6d;

namespace {

bool Near(double a, double b) { return std::fabs(a - b) < 1e-9; }

// The game's ticks do not come evenly: under load one takes 43 ms where another took 33.
TickClock Uneven() {
  TickClock clock(16);
  CHECK(clock.Mark(0, 0.0));
  CHECK(clock.Mark(1, 0.033));
  CHECK(clock.Mark(2, 0.066));
  CHECK(clock.Mark(3, 0.166));   // a hitch
  CHECK(clock.Mark(4, 0.2));
  return clock;
}

void FindsTheTickThatWasBeingMadeAtAMoment() {
  const TickClock clock = Uneven();
  CHECK(clock.ticks() == 5);
  CHECK(clock.TickAt(0.0) == 0);
  CHECK(clock.TickAt(0.02) == 0);
  CHECK(clock.TickAt(0.033) == 1);
  CHECK(clock.TickAt(0.05) == 1);
  CHECK(clock.TickAt(0.066) == 2);
  // Through the hitch the scene stood as the tick before it left it.
  CHECK(clock.TickAt(0.1) == 2);
  CHECK(clock.TickAt(0.165) == 2);
  CHECK(clock.TickAt(0.166) == 3);
  CHECK(clock.TickAt(0.2) == 4);
}

void OutsideTheTakeItGivesItsEnds() {
  const TickClock clock = Uneven();
  CHECK(clock.TickAt(-5.0) == 0);
  CHECK(clock.TickAt(900.0) == 4);
  CHECK(clock.TickAt(std::nan("")) == 0);
  CHECK(Near(clock.length(), 0.2));
}

void SaysWhenATickBegan() {
  const TickClock clock = Uneven();
  CHECK(Near(clock.SecondsOf(0), 0.0));
  CHECK(Near(clock.SecondsOf(3), 0.166));
  // Past the end: when the last one began.
  CHECK(Near(clock.SecondsOf(40), 0.2));
}

void TakesTicksInOrderOnly() {
  TickClock clock(4);
  CHECK(clock.Mark(0, 0.0));
  CHECK(!clock.Mark(2, 0.1));    // one was left out
  CHECK(!clock.Mark(0, 0.1));    // told already
  CHECK(clock.Mark(1, 0.05));
  CHECK(!clock.Mark(2, 0.01));   // the clock does not go back
  CHECK(!clock.Mark(2, std::nan("")));
  CHECK(clock.Mark(2, 0.05));    // two ticks in one moment: the later one is the one that shows
  CHECK(clock.TickAt(0.05) == 2);
  CHECK(clock.Mark(3, 0.1));
  CHECK(!clock.Mark(4, 0.2));    // no room
  CHECK(clock.ticks() == 4);
  CHECK(clock.TickAt(5.0) == 3);
}

void AnEmptyClockHasNothing() {
  TickClock clock(8);
  CHECK(clock.ticks() == 0);
  CHECK(clock.TickAt(1.0) == 0);
  CHECK(Near(clock.SecondsOf(0), 0.0));
  CHECK(Near(clock.length(), 0.0));
  TickClock none(0);
  CHECK(!none.Mark(0, 0.0));
  CHECK(none.ticks() == 0);
}

void StartsOverWhenReset() {
  TickClock clock = Uneven();
  clock.Reset();
  CHECK(clock.ticks() == 0);
  CHECK(clock.Mark(0, 0.0));
  CHECK(clock.Mark(1, 1.0));
  CHECK(clock.TickAt(0.5) == 0);
  CHECK(clock.TickAt(1.5) == 1);
}

// A take recorded with the playhead at frame 120 of a 60 fps film, 2.5 s long.
SceneSpan Span() {
  SceneSpan span;
  span.item = 7;
  span.start = 120;
  span.fps = 60;
  span.seconds = 2.5;
  return span;
}

void TheFilmsTimeGivesTheTakesSeconds() {
  const SceneSpan span = Span();
  double seconds = -1;
  CHECK(SecondsIn(span, 120.0, &seconds) && Near(seconds, 0.0));
  CHECK(SecondsIn(span, 150.0, &seconds) && Near(seconds, 0.5));
  CHECK(SecondsIn(span, 195.5, &seconds) && Near(seconds, 75.5 / 60.0));
  // Its last moment is in it.
  CHECK(SecondsIn(span, 270.0, &seconds) && Near(seconds, 2.5));
}

void OutsideItsSpanTheFilmHasNoTake() {
  const SceneSpan span = Span();
  double seconds = -1;
  CHECK(!SecondsIn(span, 119.9, &seconds));
  CHECK(!SecondsIn(span, 270.1, &seconds));
  CHECK(!SecondsIn(span, 0.0, &seconds));
  CHECK(!SecondsIn(span, std::nan(""), &seconds));
  CHECK(Near(seconds, -1));      // left as it was
}

void ATakeThatBeganBeforeItsPlaceOnTheFilmSkipsItsLead() {
  // An actor's take is cut to where the person arrived in the actor's place: the film's first frame
  // of it is 0.75 s into the recording.
  SceneSpan span = Span();
  span.lead = 0.75;
  double seconds = -1;
  CHECK(SecondsIn(span, 120.0, &seconds) && Near(seconds, 0.75));
  CHECK(SecondsIn(span, 180.0, &seconds) && Near(seconds, 1.75));
  // It ends with the recording: 1.75 s of it are left after the lead.
  CHECK(SecondsIn(span, 225.0, &seconds) && Near(seconds, 2.5));
  CHECK(!SecondsIn(span, 226.0, &seconds));
}

void ASpanWithoutATakeIsNowhere() {
  SceneSpan span;
  double seconds = -1;
  CHECK(!SecondsIn(span, 0.0, &seconds));
  span = Span();
  span.fps = 0;
  CHECK(!SecondsIn(span, 130.0, &seconds));
  span = Span();
  span.seconds = 0;
  CHECK(!SecondsIn(span, 120.0, &seconds));
  span = Span();
  span.lead = 3.0;               // longer than the take
  CHECK(!SecondsIn(span, 120.0, &seconds));
}

void TheSpansEndOnTheFilm() {
  CHECK(Near(EndOf(Span()), 270.0));
  SceneSpan span = Span();
  span.lead = 0.75;
  CHECK(Near(EndOf(span), 225.0));
  CHECK(Near(EndOf(SceneSpan()), 0.0));
}

}  // namespace

int main() {
  FindsTheTickThatWasBeingMadeAtAMoment();
  OutsideTheTakeItGivesItsEnds();
  SaysWhenATickBegan();
  TakesTicksInOrderOnly();
  AnEmptyClockHasNothing();
  StartsOverWhenReset();
  TheFilmsTimeGivesTheTakesSeconds();
  OutsideItsSpanTheFilmHasNoTake();
  ATakeThatBeganBeforeItsPlaceOnTheFilmSkipsItsLead();
  ASpanWithoutATakeIsNowhere();
  TheSpansEndOnTheFilm();
  return test::Finish("take_clock_tests");
}
