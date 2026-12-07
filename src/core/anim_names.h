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
