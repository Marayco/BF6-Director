#pragma once

// Names of the game's animation clips, as the animation browser shows and searches them.
// A clip's name is the path the game gives it, such as "Animations/Soldier/Idle/Stand_01".

#include <cstddef>
#include <string>
#include <vector>

namespace bf6d {

// Printable ASCII of a sensible length: what a name read out of the game's memory must be.
bool PlausibleClipName(const char* text, size_t length);
// What follows the last '/': the clip itself, as a list shows it.
std::string ClipShortName(const std::string& name);
// Where the clip sits: the path before the last '/', without the "Animations/" every clip
// starts with.
std::string ClipFolder(const std::string& name);
// True when every word of `filter` (words split on spaces) is somewhere in `name`, in any
// case. An empty filter matches every name.
bool ClipMatches(const std::string& name, const std::string& filter);
// A clip's length: "6.3 s" when its frame rate is known, "188 frames" when not, nothing when
// the length itself is not known.
std::string ClipLength(float frames, float fps);

// True when the clip is in `folder` or in a folder inside it, folders named as ClipFolder names
// them. Every clip is in the empty folder: the top of the tree.
bool ClipInFolder(const std::string& name, const std::string& folder);

// Whether a film's clip names a clip of the game by its path rather than a cue of the level by its
// name (core/film.h Clip::label): a path has a '/', a cue's name (a sequence's) none.
bool IsClipPath(const std::string& label);
// A clip's length as the browser shows it, from the engine's own length in 60ths of a second
// (core/clip_table.h ClipSixtieths): "3.1 s", "23 s"; nothing when it is not known.
std::string ClipLengthText(int sixtieths);

// The browser's sections, before its folders: a person looks for a body's motion, a cinematic's, a
// cue's, before a folder.
enum class ClipSection { Body, Cinematics, AiCues, Weapons, FirstPerson, Other };
inline constexpr int kClipSections = 6;
// By its path: first person (1P), the cinematics (Campaign/Cinematics, Cinematic), the campaign's AI
// cues (AI_3P_...), the body holding a weapon (3P/Weapons), the body (3P), everything else.
ClipSection SectionOf(const std::string& name);
const char* SectionLabel(ClipSection section);

// The order the browser lists names in: as a person reads them, numbers by their value (_2 before
// _10), letters in any case (the case only breaks a tie), so a clip's variants stay together.
bool ClipNameLess(const std::string& a, const std::string& b);

// The words the browser offers as chips under its search: stance, action and direction words of the
// game's names. A chip chosen is another word every name must have (ClipMatches).
const std::vector<std::string>& ClipChips();
std::string FilterWithChips(const std::string& filter, const std::vector<std::string>& chips);

// Whether a clip stretched on the film past its end starts over (an idle, a loop) rather than
// holding its last moment: its short name has Idle or Loop as a word of its own, or begins with C_
// (the game's own name for a cycle: a walk, a run, a crawl).
bool ClipLoops(const std::string& name);

// Whether a clip is a full, usable third-person animation for the browser's default "Curated" view:
// hides engine micro-transitions (T_), static single-frame poses (P_, HPoses_), additives (Adtv_),
// deprecated/placeholder/face/vehicle-seat fragments, and clips shorter than 0.4 s (24 sixtieths).
// Clips whose length is not yet known (sixtieths <= 0) are checked by name alone.
bool ClipCurated(const std::string& name, int sixtieths);

// A clip's title, as a person would say it: what the body does and how ("Stumble from front",
// "Prone reload tactical", "Sharp turn back to forward running right foot"), from the words of its
// name. A name with none of the words it knows keeps its own, cleaned ("Patrol check watch"). No
// number.
std::string ClipTitle(const std::string& name);
// A clip's title with the game's own number (its name's last part, when all digits): "Stumble from
// front 2". What a clip is called wherever it is shown without its list.
std::string ClipTitleAlone(const std::string& name);
// The names of a list of clips, in its order: each as ClipTitleAlone calls it, except where two clips
// of one folder would be called the same: then every clip of that title in the folder is numbered
// 1, 2, 3 in the order of their names (ClipNameLess) instead.
std::vector<std::string> ClipTitles(const std::vector<std::string>& names);

// A folder of the animation browser's tree.
struct ClipFolderNode {
  std::string path;     // as ClipFolder gives it: "3P/Weapons/Rifles"
  std::string label;    // its last part: "Rifles"
  int depth = 0;        // 0 at the top of the tree
  size_t clips = 0;     // the clips in it and in the folders inside it
};
// The folders the clips are in, and every folder above those, as a tree lists them: each folder
// right before the folders inside it, and folders side by side in name order, whatever the case
// of their letters.
std::vector<ClipFolderNode> ClipFolders(const std::vector<std::string>& names);

}  // namespace bf6d
