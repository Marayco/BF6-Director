#include <string>
#include <vector>

#include "check.h"
#include "core/command_palette.h"

using namespace bf6d;

namespace {

void TestMatchScore() {
  CHECK(MatchScore("", "Record take") == 0);            // an empty query matches everything
  CHECK(MatchScore("xyz", "Record take") < 0);
  CHECK(MatchScore("tr", "Record take") < 0);           // letters must come in order
  CHECK(MatchScore("REC", "Record take") > 0);          // case does not matter
  CHECK(MatchScore("rec", "record take") == MatchScore("REC", "Record take"));
  CHECK(MatchScore("record take now", "Record take") < 0);

  // What a person means by a short query: the start of the title, then the starts of its
  // words, and only then letters scattered through it.
  CHECK(MatchScore("rec", "Record take") > MatchScore("rec", "Remove selected clip"));
  CHECK(MatchScore("ak", "Add key") > MatchScore("ak", "Make backup"));
  CHECK(MatchScore("cam", "New camera") > MatchScore("cam", "Clear all marks"));
  CHECK(MatchScore("key", "Add key") > MatchScore("key", "Keep every layer"));
}

void TestFilter() {
  const std::vector<std::string> titles = {
      "Play or pause", "Add key", "Remove key", "New camera", "Record take",
      "Remove selected", "Undo", "Redo", "Show shortcuts", "Clean view"};

  auto all = FilterCommands(titles, "", 100);
  CHECK(all.size() == titles.size());
  CHECK(all.front() == 0 && all.back() == titles.size() - 1);   // untouched order

  auto limited = FilterCommands(titles, "", 3);
  CHECK(limited.size() == 3 && limited[2] == 2);

  auto key = FilterCommands(titles, "key", 100);
  CHECK(key.size() == 2 && key[0] == 1 && key[1] == 2);         // equal scores keep their order

  auto re = FilterCommands(titles, "re", 100);
  CHECK(!re.empty() && titles[re[0]].rfind("Re", 0) == 0);      // prefix matches lead
  for (const size_t index : re) CHECK(MatchScore("re", titles[index]) > 0);

  CHECK(FilterCommands(titles, "zzz", 100).empty());
  CHECK(FilterCommands(titles, "undo", 100) == std::vector<size_t>{6});
}

}  // namespace

int main() {
  TestMatchScore();
  TestFilter();
  return test::Finish("command_palette_tests");
}
