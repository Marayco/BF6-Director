#include "core/light_track.h"

#include <string>

#include "check.h"
#include "core/film.h"
#include "core/film_io.h"

#define CHECK_EQ(a, b) CHECK((a) == (b))

using namespace bf6d;

namespace {

Item Lamp(std::vector<int> keys, std::vector<uint8_t> switches) {
  Item light;
  light.id = 7;
  light.kind = ItemKind::Light;
  light.keys = std::move(keys);
  light.switches = std::move(switches);
  return light;
}

// Before its first key a light is as the level has it: the film asks nothing of it.
void BeforeItsFirstKeyALightIsTheLevels() {
  const Item light = Lamp({30, 90}, {0, 1});
  CHECK_EQ(LightAt(light, 0), kLightAsTheLevelHasIt);
  CHECK_EQ(LightAt(light, 29), kLightAsTheLevelHasIt);
}

// From a key on, the light is as that key says, until the next key.
void FromAKeyOnALightIsAsItSays() {
  const Item light = Lamp({30, 90}, {0, 1});
  CHECK_EQ(LightAt(light, 30), 0);
  CHECK_EQ(LightAt(light, 89), 0);
  CHECK_EQ(LightAt(light, 90), 1);
  CHECK_EQ(LightAt(light, 100000), 1);
}

// A light with no keys, and anything that is no light, are always the level's.
void NoKeysOrNoLightIsTheLevels() {
  CHECK_EQ(LightAt(Lamp({}, {}), 50), kLightAsTheLevelHasIt);
  Item camera;
  camera.kind = ItemKind::Camera;
  camera.keys = {0};
  CHECK_EQ(LightAt(camera, 10), kLightAsTheLevelHasIt);
}

// A key whose switch was lost (a file with fewer switches than keys) reads as on: the light shows.
void AKeyWithoutASwitchIsOn() {
  const Item light = Lamp({10, 20}, {0});
  CHECK_EQ(LightAt(light, 15), 0);
  CHECK_EQ(LightAt(light, 25), 1);
}

// The film asks a light the level has on to go off: the keeper remembers the level had it on, and
// switches it off at once while the film stands (scrubbed), with the lamp's own fade while it plays.
void TheFirstAskRemembersTheLevelsAndSwitches() {
  LightHeld held;
  LightStep step = StepLight(0, true, false, 1.0, &held);
  CHECK(step.act == LightAct::Switch);
  CHECK(!step.on);
  CHECK(step.instant);
  CHECK(held.held);
  CHECK(held.own);
  LightHeld playing;
  step = StepLight(0, true, true, 1.0, &playing);
  CHECK(step.act == LightAct::Switch);
  CHECK(!step.instant);
}

// A light that is already as the film wants is left alone, but held: the level's state is kept to
// give back.
void ALightAsWantedIsLeftAloneButHeld() {
  LightHeld held;
  const LightStep step = StepLight(1, true, false, 1.0, &held);
  CHECK(step.act == LightAct::None);
  CHECK(held.held);
  CHECK(held.own);
}

// When the film no longer asks (the playhead went back before the first key, the film closed, the
// free camera was left), the light goes back to the level's state at once, and is let go.
void ALightNoLongerAskedGoesBackToTheLevels() {
  LightHeld held;
  StepLight(0, true, false, 1.0, &held);
  const LightStep step = StepLight(kLightAsTheLevelHasIt, false, true, 2.0, &held);
  CHECK(step.act == LightAct::GiveBack);
  CHECK(step.on);
  CHECK(step.instant);
  CHECK(!held.held);
  // Asked nothing again: nothing more is done.
  CHECK(StepLight(kLightAsTheLevelHasIt, true, false, 3.0, &held).act == LightAct::None);
}

// A light let go that is already as the level had it is only forgotten.
void ALightLetGoAsItWasIsOnlyForgotten() {
  LightHeld held;
  StepLight(1, true, false, 1.0, &held);
  const LightStep step = StepLight(kLightAsTheLevelHasIt, true, false, 2.0, &held);
  CHECK(step.act == LightAct::None);
  CHECK(!held.held);
}

// The level switches a held light back by itself (its own script): the film's state wins, but not
// more often than every quarter of a second, and each time is counted.
void TheFilmWinsOverTheLevelButNotInATightLoop() {
  LightHeld held;
  CHECK(StepLight(0, true, false, 1.0, &held).act == LightAct::Switch);
  // The game has it off now; then the level turns it on again 0.1 s later.
  CHECK(StepLight(0, false, false, 1.05, &held).act == LightAct::None);
  CHECK(StepLight(0, true, false, 1.1, &held).act == LightAct::None);   // too soon after the last switch
  const LightStep again = StepLight(0, true, false, 1.3, &held);
  CHECK(again.act == LightAct::Switch);
  CHECK_EQ(held.fights, 1);
}

// The level's own state is the one it had when the film first held the light, not one the film
// made: a light switched off and then asked on stays remembered as on.
void TheLevelsStateIsTakenOnce() {
  LightHeld held;
  StepLight(0, true, false, 1.0, &held);
  StepLight(1, false, false, 2.0, &held);
  CHECK(held.own);
}

// Kinds have names for files and commands, and titles for the editor.
void KindsHaveNamesAndTitles() {
  for (const LightKind kind : {LightKind::Lamp, LightKind::Spot, LightKind::Sphere, LightKind::Panel, LightKind::Tube}) {
    LightKind back = LightKind::Tube;
    CHECK(LightKindFromName(LightKindName(kind), &back));
    CHECK(back == kind);
    CHECK(std::string(LightKindTitle(kind)).size() > 3);
  }
  LightKind none = LightKind::Spot;
  CHECK(!LightKindFromName("torch", &none));
  CHECK(none == LightKind::Spot);
}

// Keying a light at the playhead: a new key, or the key there switched; one undo step each.
void KeyingALightAtThePlayhead() {
  Document doc(GameFilm());
  const int id = doc.AddItem(ItemKind::Light, "Lamp 1");
  doc.SetPlayhead(30);
  CHECK(doc.KeyLight(id, false));
  doc.SetPlayhead(90);
  CHECK(doc.KeyLight(id, true));
  doc.SetPlayhead(30);
  CHECK(doc.KeyLight(id, true));   // switches the key that is there
  const Item* light = doc.selected();
  CHECK(light && light->keys == std::vector<int>({30, 90}));
  CHECK(light && light->switches == std::vector<uint8_t>({1, 1}));
  CHECK(!doc.KeyLight(id, true));   // already so: nothing to do, no undo step
  CHECK(doc.Undo());
  light = doc.selected();
  CHECK(light && light->switches == std::vector<uint8_t>({0, 1}));
  // Only a light takes them.
  const int camera = doc.AddItem(ItemKind::Camera, "Camera 2");
  CHECK(!doc.KeyLight(camera, true));
}

// K on a light keys the other state than the one the film has there; off where it asks nothing.
void ToggleKeyOnALightKeysTheOtherState() {
  Document doc(GameFilm());
  doc.AddItem(ItemKind::Light, "Lamp 1");
  doc.SetPlayhead(10);
  CHECK(doc.ToggleKey());
  doc.SetPlayhead(20);
  CHECK(doc.ToggleKey());
  const Item* light = doc.selected();
  CHECK(light && light->switches == std::vector<uint8_t>({0, 1}));
}

// Moving and removing keys keeps each key's switch with it.
void KeysKeepTheirSwitchesWhenMovedOrRemoved() {
  Document doc(GameFilm());
  const int id = doc.AddItem(ItemKind::Light, "Lamp 1");
  for (const auto& [frame, on] : std::vector<std::pair<int, bool>>{{10, false}, {20, true}, {30, false}}) {
    doc.SetPlayhead(frame);
    doc.KeyLight(id, on);
  }
  CHECK(doc.MoveKey(id, 10, 25));   // the off key now sits between the on and the last off
  const Item* light = doc.selected();
  CHECK(light && light->keys == std::vector<int>({20, 25, 30}));
  CHECK(light && light->switches == std::vector<uint8_t>({1, 0, 0}));
  CHECK(doc.MoveKeys(id, {20, 25}, 30) == 30);
  light = doc.selected();
  CHECK(light && light->keys == std::vector<int>({30, 50, 55}));
  CHECK(light && light->switches == std::vector<uint8_t>({0, 1, 0}));
  CHECK(doc.RemoveKeys(id, {50}) == 1);
  light = doc.selected();
  CHECK(light && light->switches == std::vector<uint8_t>({0, 0}));
  CHECK(doc.RemoveKey(id, 30));
  light = doc.selected();
  CHECK(light && light->keys == std::vector<int>({55}));
  CHECK(light && light->switches == std::vector<uint8_t>({0}));
}

// A light is saved with the film and read back: its kind, its place, its keys and their switches.
void ALightIsSavedWithTheFilm() {
  Film film = GameFilm();
  Item light;
  light.id = 9;
  light.kind = ItemKind::Light;
  light.name = "Lamp over the door";
  light.light = LightKind::Sphere;
  light.position[0] = -951.0f;
  light.position[1] = 201.6f;
  light.position[2] = 171.8f;
  light.keys = {30, 90};
  light.switches = {0, 1};
  film.shots[0].items.push_back(light);
  Film back;
  std::string error;
  CHECK(FilmFromText(FilmToText(film), &back, &error));
  const Item* read = nullptr;
  for (const Item& item : back.shots[0].items) {
    if (item.kind == ItemKind::Light) read = &item;
  }
  CHECK(read != nullptr);
  if (!read) return;
  CHECK(read->light == LightKind::Sphere);
  CHECK(read->name == "Lamp over the door");
  CHECK(read->position[0] == -951.0f && read->position[2] == 171.8f);
  CHECK(read->keys == std::vector<int>({30, 90}));
  CHECK(read->switches == std::vector<uint8_t>({0, 1}));
}

// A file with fewer switches than keys (or none) reads every key without one as on; switches
// follow their keys when the file has them out of order, and of two keys on one frame the later
// wins with its switch.
void AFileWithMissingOrUnorderedSwitchesReadsSafely() {
  const std::string text = R"({"format": "bf6-director-film", "version": 1, "fps": 60, "shots": [{"id": 1, "length": 600,
    "items": [{"id": 3, "kind": "light", "light": "tube", "keys": [90, 30, 30, 60], "switches": [0, 1, 0]}]}]})";
  Film film;
  std::string error;
  CHECK(FilmFromText(text, &film, &error));
  const Item& light = film.shots[0].items[0];
  CHECK(light.light == LightKind::Tube);
  CHECK(light.keys == std::vector<int>({30, 60, 90}));
  CHECK(light.switches == std::vector<uint8_t>({0, 1, 0}));
  // An unknown kind of light is read as a lamp: the film still opens.
  const std::string odd = R"({"format": "bf6-director-film", "version": 1, "shots": [{"items": [{"kind": "light", "light": "torch", "keys": [5]}]}]})";
  CHECK(FilmFromText(odd, &film, &error));
  CHECK(film.shots[0].items[0].light == LightKind::Lamp);
  CHECK(film.shots[0].items[0].switches == std::vector<uint8_t>({1}));
}

// The wishes the keeper is given: every light of the shot with keys, what it should be now, in
// the shot's order; hidden lights ask nothing (they go back to the level's).
void WishesFollowTheShot() {
  Document doc(GameFilm());
  const int a = doc.AddItem(ItemKind::Light, "Lamp 1");
  doc.SetPlayhead(30);
  doc.KeyLight(a, false);
  const int b = doc.AddItem(ItemKind::Light, "Lamp 2");
  doc.SetPlayhead(60);
  doc.KeyLight(b, true);
  if (Item* edit = doc.EditItem(b, "Move")) {
    edit->light = LightKind::Spot;
    edit->position[1] = 5.0f;
  }
  std::vector<LightWish> wishes = LightWishes(doc.shot(), 45);
  CHECK_EQ(wishes.size(), 2u);
  if (wishes.size() == 2) {
    CHECK_EQ(wishes[0].item, a);
    CHECK_EQ(wishes[0].wanted, 0);
    CHECK_EQ(wishes[1].item, b);
    CHECK_EQ(wishes[1].wanted, kLightAsTheLevelHasIt);
    CHECK(wishes[1].kind == LightKind::Spot);
    CHECK(wishes[1].position[1] == 5.0f);
  }
  if (Item* edit = doc.EditItem(a, "Hide")) edit->hidden = true;
  wishes = LightWishes(doc.shot(), 45);
  CHECK(wishes.size() == 2 && wishes[0].wanted == kLightAsTheLevelHasIt);
}

}  // namespace

int main() {
  BeforeItsFirstKeyALightIsTheLevels();
  FromAKeyOnALightIsAsItSays();
  NoKeysOrNoLightIsTheLevels();
  AKeyWithoutASwitchIsOn();
  TheFirstAskRemembersTheLevelsAndSwitches();
  ALightAsWantedIsLeftAloneButHeld();
  ALightNoLongerAskedGoesBackToTheLevels();
  ALightLetGoAsItWasIsOnlyForgotten();
  TheFilmWinsOverTheLevelButNotInATightLoop();
  TheLevelsStateIsTakenOnce();
  KindsHaveNamesAndTitles();
  KeyingALightAtThePlayhead();
  ToggleKeyOnALightKeysTheOtherState();
  KeysKeepTheirSwitchesWhenMovedOrRemoved();
  ALightIsSavedWithTheFilm();
  AFileWithMissingOrUnorderedSwitchesReadsSafely();
  WishesFollowTheShot();
  return test::Finish("light_track_tests");
}
