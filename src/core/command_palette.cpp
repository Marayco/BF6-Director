#include "core/command_palette.h"

#include <algorithm>

namespace bf6d {
namespace {

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool WordStart(std::string_view text, size_t index) {
  if (index == 0) return true;
  const char before = text[index - 1];
  return before == ' ' || before == '-' || before == '_' || before == '/' || before == '.';
}

// Scores the match that starts with the query's first letter at `start` and takes each later
// letter at its first occurrence, preferring the one right after the previous match.
bool ScoreFrom(std::string_view query, std::string_view text, size_t start, int* out) {
  int score = 0;
  size_t at = start;
  for (size_t q = 0; q < query.size(); ++q) {
    if (q > 0) {
      const size_t previous = at;
      ++at;
      // Prefer the next word start when the adjacent letter does not match.
      if (at >= text.size() || Lower(text[at]) != Lower(query[q])) {
        size_t found = std::string_view::npos;
        size_t fallback = std::string_view::npos;
        for (size_t i = at; i < text.size(); ++i) {
          if (Lower(text[i]) != Lower(query[q])) continue;
          if (WordStart(text, i)) {
            found = i;
            break;
          }
          if (fallback == std::string_view::npos) fallback = i;
        }
        if (found == std::string_view::npos) found = fallback;
        if (found == std::string_view::npos) return false;
        at = found;
      }
      if (at == previous + 1) {
        score += 6;                                           // letters in a row
      } else {
        score -= static_cast<int>(std::min<size_t>(at - previous - 1, 3));   // a gap
      }
    }
    if (at == 0) {
      score += 10;                                            // start of the title
    } else if (WordStart(text, at)) {
      score += 7;                                             // start of a word
    } else {
      score += 1;
    }
  }
  *out = score;
  return true;
}

}  // namespace

int MatchScore(std::string_view query, std::string_view text) {
  if (query.empty()) return 0;
  if (query.size() > text.size()) return -1;
  bool matched = false;
  int best = 0;
  for (size_t start = 0; start + query.size() <= text.size(); ++start) {
    if (Lower(text[start]) != Lower(query[0])) continue;
    int score = 0;
    if (!ScoreFrom(query, text, start, &score)) continue;
    best = matched ? std::max(best, score) : score;
    matched = true;
  }
  // A real match never scores below 1, so that "no match" stays the only negative.
  return matched ? std::max(best, 1) : -1;
}

std::vector<size_t> FilterCommands(const std::vector<std::string>& titles, std::string_view query,
                                   size_t limit) {
  std::vector<std::pair<int, size_t>> scored;
  for (size_t i = 0; i < titles.size(); ++i) {
    const int score = MatchScore(query, titles[i]);
    if (score >= 0) scored.emplace_back(score, i);
  }
  std::stable_sort(scored.begin(), scored.end(),
                   [](const auto& a, const auto& b) { return a.first > b.first; });
  std::vector<size_t> out;
  for (const auto& entry : scored) {
    if (out.size() >= limit) break;
    out.push_back(entry.second);
  }
  return out;
}

}  // namespace bf6d
