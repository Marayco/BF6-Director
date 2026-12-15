#include <cmath>
#include <string>

#include "check.h"
#include "core/accent.h"
#include "core/keymap.h"
#include "core/settings_io.h"

using namespace bf6d;

namespace {

bool SameKeys(const Keymap& a, const Keymap& b) {
  if (a.bindings().size() != b.bindings().size()) return false;
  for (size_t i = 0; i < a.bindings().size(); ++i) {
    const KeyBinding& x = a.bindings()[i];
    const KeyBinding& y = b.bindings()[i];
    if (x.id != y.id || x.chords[0] != y.chords[0] || x.chords[1] != y.chords[1]) return false;
  }
  return true;
}

Settings Read(const std::string& text, bool* ok = nullptr, std::string* error = nullptr) {
  Settings settings;
  std::string ignored;
  const bool read = SettingsFromText(text, &settings, error ? error : &ignored);
  if (ok) *ok = read;
  return settings;
}

void TestTheDefaultsComeBack() {
  const Settings settings;
  bool ok = false;
  const Settings back = Read(SettingsToText(settings), &ok);
  CHECK(ok);
  CHECK(SameKeys(back.keys, Keymap()));
  CHECK(back.interface_size == 1.0f);
}

void TestPathOverlayModesComeBack() {
  CHECK(Read(R"({"format":"bf6-director-settings","version":2})").path_overlays == PathOverlayMode::Selected);
  for (const auto mode : {PathOverlayMode::Selected, PathOverlayMode::Always, PathOverlayMode::Transparent}) {
    Settings settings;
    settings.path_overlays = mode;
    bool ok = false;
    const Settings back = Read(SettingsToText(settings), &ok);
    CHECK(ok);
    CHECK(back.path_overlays == mode);
  }
  CHECK(Read(R"({"format":"bf6-director-settings","path_overlays":"unknown"})").path_overlays ==
        PathOverlayMode::Selected);
}

void TestChangedKeysComeBack() {
  Settings settings;
  CHECK(settings.keys.Set("pause", 0, Chord{'P', false, false, false}));
  CHECK(settings.keys.Set("save-film", 1, Chord{'W', true, true, false}));
  settings.keys.Clear("free-camera", 1);
  settings.interface_size = 1.25f;
  bool ok = false;
  const Settings back = Read(SettingsToText(settings), &ok);
  CHECK(ok);
  CHECK(SameKeys(back.keys, settings.keys));
  CHECK(back.keys.Get("pause") == (Chord{'P', false, false, false}));
  CHECK(back.keys.Get("free-camera", 1).key == 0);
  CHECK(back.interface_size == 1.25f);
}

void TestTheFileNamesTheKeys() {
  const std::string text = SettingsToText(Settings());
  CHECK(text.find("\"format\": \"bf6-director-settings\"") != std::string::npos);
  CHECK(text.find("\"free-camera\"") != std::string::npos);
  CHECK(text.find("\"F8\"") != std::string::npos);
  CHECK(text.find("\"Ctrl+Shift+S\"") != std::string::npos);
}

// A file written by hand, or by an older or newer editor, keeps what it can.
void TestWhatTheFileDoesNotSayStaysAsItWas() {
  bool ok = false;
  const Settings back = Read(R"({"format": "bf6-director-settings", "version": 1,
                                "keys": {"freeze": ["P", ""], "no-such-action": ["Q", ""]}})",
                             &ok);
  CHECK(ok);
  CHECK(back.keys.Get("pause") == (Chord{'P', false, false, false}));
  CHECK(back.keys.Get("cinematic") == Keymap().Get("cinematic"));
  CHECK(back.keys.IsDefault("play"));
  CHECK(back.interface_size == 1.0f);
}

void TestAKeyItCannotReadLeavesTheBindingAsItWas() {
  bool ok = false;
  const Settings back = Read(R"({"format": "bf6-director-settings", "version": 1,
                                "keys": {"freeze": ["Hyper+N", "P"], "cinematic": ["Esc", ""], "stop": 4}})",
                             &ok);
  CHECK(ok);
  CHECK(back.keys.IsDefault("pause"));
  CHECK(back.keys.IsDefault("cinematic"));
  CHECK(back.keys.IsDefault("stop"));
}

void TestAKeyGivenTwiceGoesToTheLaterBinding() {
  bool ok = false;
  const Settings back = Read(R"({"format": "bf6-director-settings", "version": 1,
                                "keys": {"freeze": ["P", ""], "cinematic": ["P", ""]}})",
                             &ok);
  CHECK(ok);
  CHECK(back.keys.Get("cinematic") == (Chord{'P', false, false, false}));
  CHECK(back.keys.Get("pause").key == 0);
}

// Regression (2026-12-08): N was "freeze", the world and the film stopped together, until it became
// the timeline's pause key. A file from before that (version 1, or none) keeps the person's pause
// key under "freeze": it is read as the timeline's ("pause"), and freezing the world keeps no key,
// as by default. A file of this version means what it says.
void TestAnOlderFilesFreezeKeyIsThePauseKey() {
  bool ok = false;
  Settings back = Read(R"({"format": "bf6-director-settings", "version": 1,
                           "keys": {"freeze": ["N", ""], "cinematic": ["F3", ""]}})",
                       &ok);
  CHECK(ok);
  CHECK(back.keys.Get("pause") == (Chord{'N', false, false, false}));
  CHECK(back.keys.Get("freeze") == Chord());
  back = Read(R"({"format": "bf6-director-settings", "version": 1, "keys": {"freeze": ["P", "Shift+N"]}})");
  CHECK(back.keys.Get("pause", 0) == (Chord{'P', false, false, false}));
  CHECK(back.keys.Get("pause", 1) == (Chord{'N', false, true, false}));
  CHECK(back.keys.Get("freeze") == Chord());
  back = Read(R"({"format": "bf6-director-settings", "keys": {"freeze": ["M", ""]}})");   // no version: an old one
  CHECK(back.keys.Get("pause") == (Chord{'M', false, false, false}));
  back = Read(R"({"format": "bf6-director-settings", "version": 2,
                  "keys": {"freeze": ["P", ""], "pause": ["N", ""]}})",
              &ok);
  CHECK(ok);
  CHECK(back.keys.Get("freeze") == (Chord{'P', false, false, false}));
  CHECK(back.keys.Get("pause") == (Chord{'N', false, false, false}));
  // And what is written is of this version, with both.
  const std::string text = SettingsToText(Settings());
  CHECK(text.find("\"version\": 2") != std::string::npos);
  CHECK(text.find("\"pause\"") != std::string::npos && text.find("\"freeze\"") != std::string::npos);
  CHECK(SameKeys(Read(text).keys, Keymap()));
}

void TestTheInterfaceSizeStaysInItsRange() {
  CHECK(Read(R"({"format": "bf6-director-settings", "interface_size": 9})").interface_size == kInterfaceSizeMost);
  CHECK(Read(R"({"format": "bf6-director-settings", "interface_size": 0.1})").interface_size == kInterfaceSizeLeast);
  CHECK(Read(R"({"format": "bf6-director-settings", "interface_size": "big"})").interface_size == 1.0f);
}

// The panels' sizes the person dragged (2026-12-09: "can we make it possible to change the size of
// top left right bottom timeline/sidebars ?"), in units, come back as they were left; a panel the
// layout sizes (0) is not named in the file.
void TestPanelSizesComeBack() {
  const Settings defaults;
  CHECK(defaults.panels.left == 0 && defaults.panels.right == 0 && defaults.panels.timeline == 0);
  Settings settings;
  settings.panels = {312, 405, 260};
  bool ok = false;
  Settings back = Read(SettingsToText(settings), &ok);
  CHECK(ok);
  CHECK(back.panels.left == 312 && back.panels.right == 405 && back.panels.timeline == 260);
  const std::string text = SettingsToText(settings);
  CHECK(text.find("\"panels\"") != std::string::npos && text.find("\"outliner\": 312") != std::string::npos &&
        text.find("\"properties\": 405") != std::string::npos && text.find("\"timeline\": 260") != std::string::npos);

  settings.panels = {0, 405, 0};
  back = Read(SettingsToText(settings), &ok);
  CHECK(ok && back.panels.left == 0 && back.panels.right == 405 && back.panels.timeline == 0);
  CHECK(SettingsToText(settings).find("\"outliner\"") == std::string::npos);
  CHECK(SettingsToText(Settings()).find("\"outliner\"") == std::string::npos);

  // Kept to the unit.
  settings.panels = {312.4f, 0, 0};
  CHECK(Read(SettingsToText(settings)).panels.left == 312);
}

// A file from before the panels could be sized leaves them to the layout; a size that cannot be
// read is passed over; one past what a panel can be is brought into its range.
void TestPanelSizesFromAnOlderOrAHandMadeFile() {
  bool ok = false;
  Settings back = Read(R"({"format": "bf6-director-settings", "version": 2, "interface_size": 0.9})", &ok);
  CHECK(ok && back.interface_size == 0.9f);
  CHECK(back.panels.left == 0 && back.panels.right == 0 && back.panels.timeline == 0);
  back = Read(R"({"format": "bf6-director-settings",
                  "panels": {"outliner": 20, "properties": 99999, "timeline": "tall", "other": 5}})",
              &ok);
  CHECK(ok);
  CHECK(back.panels.left == kOutlinerLeast);
  CHECK(back.panels.right == kPanelMost);
  CHECK(back.panels.timeline == 0);
  back = Read(R"({"format": "bf6-director-settings", "panels": {"outliner": 0, "properties": -40, "timeline": 150}})", &ok);
  CHECK(ok && back.panels.left == 0 && back.panels.right == 0 && back.panels.timeline == 150);
  back = Read(R"({"format": "bf6-director-settings", "panels": [1, 2, 3]})", &ok);
  CHECK(ok && back.panels.left == 0 && back.panels.right == 0 && back.panels.timeline == 0);
}

// The camera's label on the picture and the editor's small motions are on unless switched off
// (Settings > Editor), and come back as they were left.
void TestTheLabelAndTheMotionsComeBack() {
  const Settings defaults;
  CHECK(defaults.camera_label);
  CHECK(defaults.motion);
  bool ok = false;
  const Settings back = Read(SettingsToText(defaults), &ok);
  CHECK(ok);
  CHECK(back.camera_label);
  CHECK(back.motion);

  Settings off;
  off.camera_label = false;
  off.motion = false;
  const std::string text = SettingsToText(off);
  CHECK(text.find("\"camera_label\": false") != std::string::npos);
  CHECK(text.find("\"animations\": false") != std::string::npos);
  const Settings off_back = Read(text, &ok);
  CHECK(ok);
  CHECK(!off_back.camera_label);
  CHECK(!off_back.motion);

  // A file from before they were there, or one that says something else, leaves them on.
  CHECK(Read(R"({"format": "bf6-director-settings", "version": 1})").camera_label);
  CHECK(Read(R"({"format": "bf6-director-settings", "camera_label": "no", "animations": 0})").motion);
  CHECK(Read(R"({"format": "bf6-director-settings", "camera_label": "no", "animations": 0})").camera_label);
}

// R turns the picked actors with the mouse at once, no click, until R again; Settings > Editor can
// make it turn only while an actor is dragged, as before. Kept in the file.
void TestHowRTurnsActorsComesBack() {
  const Settings defaults;
  CHECK(defaults.turn_follows_mouse);
  bool ok = false;
  CHECK(Read(SettingsToText(defaults), &ok).turn_follows_mouse);
  CHECK(ok);
  Settings drag;
  drag.turn_follows_mouse = false;
  const std::string text = SettingsToText(drag);
  CHECK(text.find("\"turn_follows_mouse\": false") != std::string::npos);
  CHECK(!Read(text, &ok).turn_follows_mouse);
  CHECK(Read(R"({"format": "bf6-director-settings", "version": 1})").turn_follows_mouse);
  CHECK(Read(R"({"format": "bf6-director-settings", "turn_follows_mouse": "no"})").turn_follows_mouse);
}

// The catalog shows the soldier chosen in the game's own picture only when asked to: off until its
// eye is pressed, and kept.
void TestTheCatalogsPreviewComesBack() {
  const Settings defaults;
  CHECK(!defaults.catalog_preview);
  bool ok = false;
  CHECK(!Read(SettingsToText(defaults), &ok).catalog_preview);
  CHECK(ok);
  Settings shown;
  shown.catalog_preview = true;
  const std::string text = SettingsToText(shown);
  CHECK(text.find("\"catalog_preview\": true") != std::string::npos);
  CHECK(Read(text, &ok).catalog_preview);
  CHECK(ok);
  CHECK(!Read(R"({"format": "bf6-director-settings", "version": 1})").catalog_preview);
  CHECK(!Read(R"({"format": "bf6-director-settings", "catalog_preview": "yes"})").catalog_preview);
}

// The mission is held while the director works unless the person says otherwise (World > Level), and
// what they said is kept.
void TestTheMissionIsHeldUnlessSaidOtherwise() {
  const Settings defaults;
  CHECK(defaults.hold_mission);
  bool ok = false;
  CHECK(Read(SettingsToText(defaults), &ok).hold_mission);
  CHECK(ok);
  Settings running;
  running.hold_mission = false;
  const std::string text = SettingsToText(running);
  CHECK(text.find("\"hold_mission\": false") != std::string::npos);
  CHECK(!Read(text, &ok).hold_mission);
  CHECK(ok);
  // A file from before the setting, or one that says something else than yes or no: held.
  CHECK(Read(R"({"format": "bf6-director-settings", "version": 1})").hold_mission);
  CHECK(Read(R"({"format": "bf6-director-settings", "hold_mission": "no"})").hold_mission);
}

// The Actor page's Perform section folds away: open at first, and folded it stays folded the next
// time.
void TestPerformStaysFolded() {
  const Settings defaults;
  CHECK(defaults.perform_open);
  bool ok = false;
  CHECK(Read(SettingsToText(defaults), &ok).perform_open);
  CHECK(ok);
  Settings folded;
  folded.perform_open = false;
  const std::string text = SettingsToText(folded);
  CHECK(text.find("\"perform_open\": false") != std::string::npos);
  CHECK(!Read(text, &ok).perform_open);
  CHECK(ok);
  CHECK(Read(R"({"format": "bf6-director-settings", "version": 1})").perform_open);
}

// File > Export video keeps its last choices (2026-12-08): they come back as they were left; a file
// without them (every file before) gives the Quick preset of the camera's path.
void TestTheExportsChoicesComeBack() {
  bool ok = false;
  const Settings old = Read(R"({"format": "bf6-director-settings", "version": 2})", &ok);
  CHECK(ok);
  ExportPreset preset = ExportPreset::Best;
  CHECK(PresetOf(old.video, &preset) && preset == ExportPreset::Quick);
  CHECK(old.video.range == ExportRange::CameraKeys && old.video.fps == 0 && old.video.height == 0);
  Settings chosen;
  ApplyPreset(ExportPreset::Editing, &chosen.video);
  chosen.video.range = ExportRange::Custom;
  chosen.video.in = 30;
  chosen.video.out = 240;
  chosen.video.fps = 24;
  chosen.video.height = 720;
  const Settings back = Read(SettingsToText(chosen), &ok);
  CHECK(ok);
  CHECK(back.video.format == ExportFormat::Png16Sequence && back.video.range == ExportRange::Custom);
  CHECK(back.video.in == 30 && back.video.out == 240 && back.video.fps == 24 && back.video.height == 720);
  CHECK(PresetOf(back.video, &preset) && preset == ExportPreset::Editing);
}

// File > Export still keeps its last choices too ("still" in the file); a file without them gives
// the best still: 16 bits a channel, drawn at twice the size.
void TestTheStillsChoicesComeBack() {
  bool ok = false;
  const Settings old = Read(R"({"format": "bf6-director-settings", "version": 2})", &ok);
  CHECK(ok);
  StillPreset preset = StillPreset::Quick;
  CHECK(StillPresetOf(old.still, &preset) && preset == StillPreset::Best);
  Settings chosen;
  ApplyStillPreset(StillPreset::Quick, &chosen.still);
  chosen.still.supersample = 1.5f;
  chosen.still.height = 1080;
  chosen.still.hide_interface = false;
  const Settings back = Read(SettingsToText(chosen), &ok);
  CHECK(ok);
  CHECK(back.still == chosen.still);
}

// The shelf of the animation browser (core/pose_shelf.h): poses, starred clips and the clips used
// last are the person's, kept with the settings ("shelf" in the file) and read back as they were. A
// file without one (every file before) gives an empty shelf.
void TestTheShelfComesBack() {
  bool ok = false;
  const Settings old = Read(R"({"format": "bf6-director-settings", "version": 2})", &ok);
  CHECK(ok && old.shelf.poses.empty() && old.shelf.favourites.empty() && old.shelf.recent.empty());
  Settings kept;
  Pose kneel;
  kneel.name = "Kneel and aim";
  kneel.clip = "Game/Anim/Soldier/Kneel_Aim_01";
  kneel.moment = 45;
  KeepPose(&kept.shelf, kneel);
  ToggleFavourite(&kept.shelf, "Game/Anim/Soldier/Wave_01");
  NoteRecent(&kept.shelf, "Game/Anim/Soldier/Wave_01");
  NoteRecent(&kept.shelf, "Halt, raise fist");
  const std::string text = SettingsToText(kept);
  CHECK(text.find("\"shelf\"") != std::string::npos && text.find("Kneel and aim") != std::string::npos);
  const Settings back = Read(text, &ok);
  CHECK(ok);
  CHECK(back.shelf == kept.shelf);
  CHECK(back.shelf.recent.size() == 2 && back.shelf.recent[0] == "Halt, raise fist");
}

// The accent (Settings > Editor) is amber until another is chosen, is kept as #RRGGBB, and comes
// back as it was left. A file that names a colour some other way, or not at all, leaves it be.
void TestTheAccentComesBack() {
  const Settings defaults;
  CHECK(defaults.accent == kDefaultAccent);
  CHECK(SettingsToText(defaults).find("\"accent\": \"#FFB224\"") != std::string::npos);

  Settings blue;
  blue.accent = 0x6CB6FF;
  const std::string text = SettingsToText(blue);
  CHECK(text.find("\"accent\": \"#6CB6FF\"") != std::string::npos);
  bool ok = false;
  const Settings back = Read(text, &ok);
  CHECK(ok);
  CHECK(back.accent == 0x6CB6FFu);

  Settings own;
  own.accent = 0x123ABC;   // a colour of the person's own, not one of those offered
  CHECK(Read(SettingsToText(own)).accent == 0x123ABCu);

  CHECK(Read(R"({"format": "bf6-director-settings", "accent": "violet"})").accent == 0xBF9BFFu);
  CHECK(Read(R"({"format": "bf6-director-settings", "accent": "3cd3d3"})").accent == 0x3CD3D3u);
  CHECK(Read(R"({"format": "bf6-director-settings", "accent": "#12345"})").accent == kDefaultAccent);
  CHECK(Read(R"({"format": "bf6-director-settings", "accent": 7})").accent == kDefaultAccent);
  CHECK(Read(R"({"format": "bf6-director-settings", "version": 1})").accent == kDefaultAccent);
}

bool Near(float a, float b) { return a > b - 1e-4f && a < b + 1e-4f; }

// The editor's size multiplies the scale it takes by itself, to the hundredth, and never so
// small that its words cannot be read.
void TestTheEditorSizeScalesTheEditor() {
  CHECK(Near(EditorScale(1.0f, 1.0f), 1.0f));
  CHECK(Near(EditorScale(0.7f, 1.0f), 0.7f));
  CHECK(Near(EditorScale(1.0f, 1.15f), 1.15f));
  CHECK(Near(EditorScale(1.0f, 0.75f), 0.75f));
  CHECK(Near(EditorScale(2.0f, 1.3f), 2.5f));       // 2.6, the most there is
  CHECK(Near(EditorScale(0.7f, 0.75f), 0.6f));      // 0.525, the least there is
  CHECK(Near(EditorScale(0.85f, 1.15f), 0.98f));    // 0.9775 to the nearest hundredth
  CHECK(Near(EditorScale(1.0f, 0.0f), 0.6f));       // a size out of its range is brought into it
  CHECK(Near(EditorScale(1.0f, 9.0f), 1.5f));
  for (float automatic = 0.7f; automatic <= 2.5f; automatic += 0.05f) {
    for (const float size : {0.5f, 0.75f, 0.87f, 0.9f, 1.0f, 1.15f, 1.3f, 1.5f}) {
      const float scale = EditorScale(automatic, size);
      const float steps = scale / 0.01f;
      CHECK(std::fabs(steps - std::round(steps)) < 1e-2f);
      CHECK(scale >= 0.6f - 1e-4f && scale <= 2.5f + 1e-4f);
    }
  }
}

// A size of one's own is kept to the percent, so that 87 is not the same as 85 or 90.
void TestASizeOfOnesOwnIsKeptToThePercent() {
  CHECK(Near(EditorScale(1.0f, 0.87f), 0.87f));
  CHECK(Near(EditorScale(1.0f, 1.07f), 1.07f));
  CHECK(Near(EditorScale(0.8f, 0.87f), 0.7f));      // 0.696
  CHECK(EditorScale(0.95f, 0.85f) < EditorScale(0.95f, 0.87f));
  CHECK(EditorScale(0.95f, 0.87f) < EditorScale(0.95f, 0.9f));
}

// The number as it is typed: a percentage, with or without its sign, brought into the range.
void TestTheSizeIsTypedAsAPercentage() {
  float size = 0;
  CHECK(InterfaceSizeFromText("87", &size) && Near(size, 0.87f));
  CHECK(InterfaceSizeFromText("87%", &size) && Near(size, 0.87f));
  CHECK(InterfaceSizeFromText(" 110 % ", &size) && Near(size, 1.1f));
  CHECK(InterfaceSizeFromText("112.5", &size) && Near(size, 1.13f));   // to the percent
  CHECK(InterfaceSizeFromText("20", &size) && size == kInterfaceSizeLeast);
  CHECK(InterfaceSizeFromText("900", &size) && size == kInterfaceSizeMost);
  size = 0.42f;
  CHECK(!InterfaceSizeFromText("", &size) && size == 0.42f);
  CHECK(!InterfaceSizeFromText("big", &size) && size == 0.42f);
  CHECK(!InterfaceSizeFromText("87 percent", &size) && size == 0.42f);
  CHECK(!InterfaceSizeFromText("-87", &size) && size == 0.42f);
  CHECK(!InterfaceSizeFromText("%", &size) && size == 0.42f);
  CHECK(InterfaceSizeText(0.87f) == "87");
  CHECK(InterfaceSizeText(1.0f) == "100");
  CHECK(InterfaceSizeText(1.149999f) == "115");
  CHECK(kInterfaceSizeLeast == 0.5f && kInterfaceSizeMost == 1.5f);
}

void TestWhatIsNotSettingsIsRefused() {
  Settings settings;
  CHECK(settings.keys.Set("pause", 0, Chord{'P', false, false, false}));
  const Settings before = settings;
  std::string error;
  CHECK(!SettingsFromText("{\"format\": \"bf6-director-film\"}", &settings, &error));
  CHECK(error.find("not BF6 Director settings") != std::string::npos);
  CHECK(!SettingsFromText("{\"format\": \"bf6-director-settings\", \"version\": 3}", &settings, &error));
  CHECK(error.find("newer") != std::string::npos);
  CHECK(!SettingsFromText("{\n  \"format\": \"bf6-director-settings\",\n}", &settings, &error));
  CHECK(error.find("line 2") != std::string::npos);   // where the comma that has nothing after it is
  CHECK(error.find("trailing comma") != std::string::npos);
  CHECK(!SettingsFromText("[]", &settings, &error));
  CHECK(SameKeys(settings.keys, before.keys));
}

}  // namespace

int main() {
  TestTheDefaultsComeBack();
  TestPathOverlayModesComeBack();
  TestChangedKeysComeBack();
  TestTheFileNamesTheKeys();
  TestWhatTheFileDoesNotSayStaysAsItWas();
  TestAKeyItCannotReadLeavesTheBindingAsItWas();
  TestAKeyGivenTwiceGoesToTheLaterBinding();
  TestAnOlderFilesFreezeKeyIsThePauseKey();
  TestTheInterfaceSizeStaysInItsRange();
  TestPanelSizesComeBack();
  TestPanelSizesFromAnOlderOrAHandMadeFile();
  TestWhatIsNotSettingsIsRefused();
  TestTheEditorSizeScalesTheEditor();
  TestASizeOfOnesOwnIsKeptToThePercent();
  TestTheSizeIsTypedAsAPercentage();
  TestTheLabelAndTheMotionsComeBack();
  TestTheAccentComesBack();
  TestHowRTurnsActorsComesBack();
  TestTheCatalogsPreviewComesBack();
  TestTheMissionIsHeldUnlessSaidOtherwise();
  TestPerformStaysFolded();
  TestTheExportsChoicesComeBack();
  TestTheStillsChoicesComeBack();
  TestTheShelfComesBack();
  return test::Finish("settings_io_tests");
}
