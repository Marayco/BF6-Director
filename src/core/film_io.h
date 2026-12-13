#pragma once

// A film as a file. A .bf6film file is JSON (core/json.h): it says that it is a BF6 Director film
// and which version of the format it is, then holds the film as core/film.h has it, every field
// written out, so that a person can read it and an editor of another version can tell what it is.

#include <string>
#include <string_view>

#include "core/film.h"

namespace bf6d {

// The film as the text of a .bf6film file: JSON.
std::string FilmToText(const Film& film, const std::string* recovery_file = nullptr);

// Reads such a text. False, with a reason a person can act on in *error, when it is not one;
// *film is untouched then. It is not one when it is not JSON (the reason says where it goes
// wrong), does not say it is a film, is of a newer version of the format, has no shots, or holds
// an item of a kind this version does not know.
//
// Anything else is read, and put into the form the editor works with rather than refused: a
// field that is missing, null or of another type is its default (60 frames a second for the
// film's rate); the rate is held to 1..240; a shot is a frame long at least, and longer than its
// last key; an item's keys are in order, one a frame, none before frame 0, and of two on one frame
// the later in the file wins; a camera has one view for each key, the n-th view of the file going
// with the n-th key (a key without one gets a default view, a view without a key goes), and
// nothing else has views; an id that is not positive, or that the film has used already, is given
// a new one above the largest in the file. A camera's rig of a name this version does not know is
// its own path; a camera whose subject is not an actor of its shot flies its own path, with no
// subject (a film from before rigs has neither, and so flies as it did). A view's anchor is read
// only when it is four numbers (place, heading); anything else leaves the key unanchored.
// Strings are kept as they are. A film already in that
// form reads back exactly as it was written. Either pointer may be null.
bool FilmFromText(std::string_view text, Film* film, std::string* error, std::string* recovery_file = nullptr);

}  // namespace bf6d
