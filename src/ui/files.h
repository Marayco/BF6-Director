#pragma once

// Where the editor keeps what it saves, and the reading and writing of it. Everything goes
// under Documents\BF6 Director: films in its Films folder, the settings beside them. Paths
// are UTF-8 strings, as the rest of the editor keeps text.

#include <cstdint>
#include <string>
#include <vector>

namespace bf6d::ui {

// Documents\BF6 Director, made when missing. Empty when Windows cannot say where Documents is.
std::string HomeFolder();
// Its Films folder, made when missing; empty as above.
std::string FilmsFolder();
// Its Stills folder, where File > Export still writes, made when missing; empty as above.
std::string StillsFolder();
// Where videos go: Documents\BF6 Director\Videos, made when it is not there. Empty when it cannot be.
std::string VideosFolder();
// The extension of a film's file.
constexpr char kFilmExtension[] = ".bf6film";

// The whole of a file as text. False with a reason a person can act on.
bool ReadText(const std::string& path, std::string* text, std::string* error);
// Writes a file whole: to a file beside it first, then into its place, so that a crash
// halfway never leaves half a film. False with a reason.
bool WriteText(const std::string& path, const std::string& text, std::string* error);
bool FileExists(const std::string& path);

struct SavedFilm {
  std::string name;        // the file's name without its extension
  std::string path;
  int64_t modified = 0;    // seconds since 1970 (UTC)
};
// The films in the Films folder, the one saved last first.
std::vector<SavedFilm> SavedFilms();

// When a film was saved, as a person reads it: "Today 14:05", "Yesterday 09:12", "3 Dec 2026".
std::string WhenText(int64_t seconds);

// Opens a folder in Explorer. Explorer is started as a program of its own, so nothing here
// waits on it.
bool ShowFolder(const std::string& folder, std::string* error);

// Whether the process `pid` still runs (the game that kept a film on disk).
bool ProcessRunning(uint32_t pid);

}  // namespace bf6d::ui
