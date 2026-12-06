#pragma once

// Search for the command palette: every action of the editor is found by typing a few
// letters of its name.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace bf6d {

// How well `query` matches `text`. Negative: no match (the query's letters do not appear in
// order). Zero: empty query. Otherwise higher is better; matches at the start of the text
// and at the starts of its words outrank letters scattered through it. Case is ignored.
int MatchScore(std::string_view query, std::string_view text);

// Indices of the titles that match, best first; equal scores keep their original order.
std::vector<size_t> FilterCommands(const std::vector<std::string>& titles, std::string_view query,
                                   size_t limit);

}  // namespace bf6d
