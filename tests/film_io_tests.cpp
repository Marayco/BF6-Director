// A film as a .bf6film file: written and read back exactly, and the rules the reader holds a file
// to, or puts it right by.

#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <vector>

#include "check.h"
#include "core/film.h"
#include "core/film_io.h"

using namespace bf6d;

namespace {

bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// The same float, down to the sign of a zero.
bool Exact(float a, float b) { return a == b && std::signbit(a) == std::signbit(b); }

bool Same(const CameraView& a, const CameraView& b) {
  for (int i = 0; i < 3; ++i) {
    if (!Exact(a.position[i], b.position[i])) return false;
  }
  if (a.anchored != b.anchored || !Exact(a.anchor_heading, b.anchor_heading)) return false;
  for (int i = 0; i < 3; ++i) {
    if (!Exact(a.anchor[i], b.anchor[i])) return false;
  }
  return Exact(a.yaw, b.yaw) && Exact(a.pitch, b.pitch) && Exact(a.roll, b.roll) && Exact(a.fov, b.fov) &&
         a.ease == b.ease;
}

bool Same(const Clip& a, const Clip& b) {
  return a.start == b.start && a.length == b.length && a.label == b.label && Exact(a.speed, b.speed) &&
         a.reverse == b.reverse && a.in == b.in && a.hold == b.hold;
}

bool Same(const Walk& a, const Walk& b) {
  if (a.start != b.start || a.gait != b.gait || a.points.size() != b.points.size()) return false;
  if (!(a.gait_keys == b.gait_keys)) return false;
  if (!Exact(a.curve, b.curve) || !Exact(a.pace, b.pace)) return false;
  if (a.name != b.name || a.take.size() != b.take.size()) return false;
  for (size_t i = 0; i < a.take.size(); ++i) {
    if (!Exact(a.take[i].seconds, b.take[i].seconds) || !Exact(a.take[i].heading, b.take[i].heading)) return false;
    for (size_t k = 0; k < 3; ++k) {
      if (!Exact(a.take[i].place[k], b.take[i].place[k])) return false;
    }
  }
  for (size_t i = 0; i < a.points.size(); ++i) {
    for (size_t k = 0; k < 3; ++k) {
      if (!Exact(a.points[i][k], b.points[i][k])) return false;
    }
  }
  return true;
}

bool Same(const Drive& a, const Drive& b) {
  if (a.start != b.start || a.points.size() != b.points.size() || !Exact(a.curve, b.curve) || !Exact(a.speed, b.speed) ||
      a.rolling_start != b.rolling_start || a.rolling_end != b.rolling_end) {
    return false;
  }
  if (a.name != b.name || a.take.size() != b.take.size()) return false;
  for (size_t i = 0; i < a.take.size(); ++i) {
    if (!Exact(a.take[i].seconds, b.take[i].seconds) || !Exact(a.take[i].heading, b.take[i].heading)) return false;
    for (size_t k = 0; k < 3; ++k) {
      if (!Exact(a.take[i].place[k], b.take[i].place[k])) return false;
    }
  }
  for (size_t i = 0; i < a.points.size(); ++i) {
    for (size_t k = 0; k < 3; ++k) {
      if (!Exact(a.points[i][k], b.points[i][k])) return false;
    }
  }
  return true;
}

bool Same(const Item& a, const Item& b) {
  if (a.id != b.id || a.kind != b.kind || a.name != b.name || a.detail != b.detail || a.tape != b.tape ||
      a.hidden != b.hidden || a.locked != b.locked || a.keys != b.keys || a.clips.size() != b.clips.size() ||
      a.views.size() != b.views.size() || a.animation != b.animation || a.hud != b.hud || a.kit != b.kit ||
      a.walks.size() != b.walks.size() || a.drives.size() != b.drives.size() || a.rig != b.rig ||
      a.subject != b.subject) {
    return false;
  }
  for (size_t i = 0; i < a.walks.size(); ++i) {
    if (!Same(a.walks[i], b.walks[i])) return false;
  }
  for (size_t i = 0; i < a.drives.size(); ++i) {
    if (!Same(a.drives[i], b.drives[i])) return false;
  }
  for (size_t i = 0; i < a.clips.size(); ++i) {
    if (!Same(a.clips[i], b.clips[i])) return false;
  }
  for (size_t i = 0; i < a.views.size(); ++i) {
    if (!Same(a.views[i], b.views[i])) return false;
  }
  for (int i = 0; i < 3; ++i) {
    if (!Exact(a.position[i], b.position[i])) return false;
  }
  return a.marked == b.marked && Exact(a.heading, b.heading) && a.faced == b.faced && Exact(a.speed, b.speed) && Exact(a.focal_mm, b.focal_mm) &&
         Exact(a.aperture, b.aperture) && Exact(a.focus_m, b.focus_m) && Exact(a.shake, b.shake) &&
         Exact(a.time_of_day, b.time_of_day) && Exact(a.fog, b.fog) && Exact(a.time_scale, b.time_scale);
}

bool Same(const Shot& a, const Shot& b) {
  if (a.id != b.id || a.name != b.name || a.length != b.length || a.note != b.note ||
      a.items.size() != b.items.size()) {
    return false;
  }
  for (size_t i = 0; i < a.items.size(); ++i) {
    if (!Same(a.items[i], b.items[i])) return false;
  }
  return true;
}

bool Same(const Film& a, const Film& b) {
  if (a.title != b.title || a.fps != b.fps || a.shots.size() != b.shots.size()) return false;
  for (size_t i = 0; i < a.shots.size(); ++i) {
    if (!Same(a.shots[i], b.shots[i])) return false;
  }
  return true;
}

CameraView Seen(float x, float y, float z, float yaw, float pitch, float roll, float fov) {
  CameraView view;
  view.position[0] = x;
  view.position[1] = y;
  view.position[2] = z;
  view.yaw = yaw;
  view.pitch = pitch;
  view.roll = roll;
  view.fov = fov;
  return view;
}

Item NewItem(int id, ItemKind kind, const char* name) {
  Item item;
  item.id = id;
  item.kind = kind;
  item.name = name;
  return item;
}

// A film in the form the editor keeps, with something in every field: two shots, the first with a
// camera that has three keys and their views, an actor with clips, a vehicle and the world. The
// floats run from the smallest to the largest a float has, a negative zero among them.
Film Sample() {
  constexpr float kMost = std::numeric_limits<float>::max();
  constexpr float kLeast = std::numeric_limits<float>::denorm_min();
  Film film;
  film.title = "Night \"raid\"\\take 2\n\xC3\xA9t\xC3\xA9";
  film.fps = 30;

  Shot first;
  first.id = 1;
  first.name = "Opening";
  first.length = 240;
  first.note = "Wide, then in.\tSlow.";

  Item camera = NewItem(2, ItemKind::Camera, "A camera");
  camera.detail = "35 mm, dolly back";
  camera.tape = 4;
  camera.locked = true;
  camera.keys = {0, 60, 239};
  camera.views = {Seen(0.1f, 1.62f, -3.75f, 0.5f, -0.25f, 0.0f, 55.0f),
                  Seen(1.0f / 3.0f, 123456.789f, -0.0f, -3.14159265f, 1e-3f, 0.125f, 40.0f),
                  Seen(kMost, -kMost, kLeast, 6.02214076e23f, -1e-7f, 2.0f, 150.0f)};
  camera.views[1].ease = KeyEase::EaseIn;
  camera.views[2].ease = KeyEase::Hold;
  camera.clips = {{0, 240, "Dolly back"}};
  camera.focal_mm = 50.0f;
  camera.aperture = 2.8f;
  camera.focus_m = 6.5f;
  camera.shake = 0.35f;

  Item lead = NewItem(3, ItemKind::Actor, "Lead");
  lead.detail = "Rifleman, front of column";
  lead.hidden = true;
  lead.keys = {10, 40};
  lead.clips = {{0, 150, "Patrol walk"}, {150, 60, "Halt, raise fist"}, {-5, 0, ""}};
  lead.position[0] = 12.4f;
  lead.position[1] = -0.0f;
  lead.position[2] = -3.0f;
  lead.marked = true;
  lead.heading = 85.0f;
  lead.faced = true;
  lead.kit = "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Assault_M01";   // the kind of soldier he is
  lead.animation = "Animations/Glacier/Assets/3P/A_3P_Stand_Walk_01";
  lead.speed = 1.25f;
  // His walks: the path of each, and walking or running.
  Walk out;
  out.start = 20;
  out.points = {{14.5f, 0.25f, -3.0f}, {14.5f, -0.0f, 2.125f}};
  Walk back;
  back.start = 400;
  back.gait = Gait::Run;
  back.points = {{12.4f, 0.0f, -3.0f}};
  lead.walks = {out, back};

  Item heli = NewItem(4, ItemKind::Vehicle, "Helicopter");
  heli.tape = 3;
  heli.keys = {96, 228};
  heli.clips = {{96, 132, "Low pass"}};
  heli.position[1] = 40.0f;
  heli.heading = 110.0f;
  heli.speed = 1.2f;
  // Its drives: a drawn flight at its own speed, starting at speed, and one recorded by hand.
  Drive pass;
  pass.start = 96;
  pass.points = {{30.5f, 42.0f, -0.0f}, {-kMost, 1e-3f, kLeast}};
  pass.curve = 0.875f;
  pass.rolling_start = true;
  Drive flown;
  flown.start = 300;
  flown.name = "Drive 1";
  BodyKey off;
  off.place = {1.0f, 40.0f, 2.0f};
  off.heading = -1.5f;
  BodyKey on;
  on.seconds = 2.25f;
  on.place = {9.5f, 41.25f, -6.0f};
  on.heading = 3.0f;
  flown.take = {off, on};
  heli.drives = {pass, flown};

  Item world = NewItem(5, ItemKind::World, "World");
  world.tape = 6;
  world.keys = {0};
  world.time_of_day = 6.25f;
  world.fog = 0.3f;
  world.time_scale = 0.5f;
  world.hud = true;
  first.items = {camera, lead, heli, world};

  Shot second;
  second.id = 7;
  second.name = "Close";
  second.length = 1;
  Item other = NewItem(6, ItemKind::Camera, "B camera");   // ids need not follow the film's order
  other.tape = -3;
  second.items = {other};

  film.shots = {first, second};
  return film;
}

// The film `text` holds. When it does not read: a film without shots and with a rate of 0, which
// no check expects.
Film Opened(const std::string& text) {
  Film film;
  std::string error;
  if (FilmFromText(text, &film, &error)) return film;
  Film none;
  none.fps = 0;
  return none;
}

// A shot of the film, or a default one when it has no such shot, so that a film that did not read
// fails the checks rather than the program.
const Shot& ShotOf(const Film& film, size_t index) {
  static const Shot none{};
  return index < film.shots.size() ? film.shots[index] : none;
}

// An item of a shot, or a default one when there is no such item.
const Item& ItemOf(const Film& film, size_t shot, size_t index) {
  static const Item none{};
  const Shot& in = ShotOf(film, shot);
  return index < in.items.size() ? in.items[index] : none;
}

// A film's text around one shot: `fields` are the shot's, `items` its items.
std::string OneShot(const std::string& items, const std::string& fields = "\"id\": 1, \"length\": 100") {
  return "{\"format\": \"bf6-director-film\", \"version\": 1, \"fps\": 60, \"shots\": [{" + fields + ", \"items\": [" +
         items + "]}]}";
}

// A film's text with these fields before its one shot, which is empty.
std::string WithFields(const std::string& fields) {
  return "{\"format\": \"bf6-director-film\", " + fields + "\"shots\": [{}]}";
}

// A camera's view, told apart from the others by where it is.
std::string ViewAt(int x) { return "{\"position\": [" + std::to_string(x) + ", 0, 0]}"; }

void TestAFilmComesBackAsItWas() {
  const Film film = Sample();
  const std::string text = FilmToText(film);
  CHECK(text.find("{\n  \"format\": \"bf6-director-film\",\n  \"version\": 1,\n") == 0);   // what it is, first
  Film back;
  std::string error;
  CHECK(FilmFromText(text, &back, &error) && error.empty());
  CHECK(Same(film, back));
  CHECK(FilmToText(back) == text);
}

void TestTheGameFilmComesBack() {
  const Film film = GameFilm();
  Film back;
  std::string error;
  CHECK(FilmFromText(FilmToText(film), &back, &error) && Same(film, back));
  // With nowhere to put the film or the reason, a text still reads, or not.
  CHECK(FilmFromText(FilmToText(film), nullptr, nullptr) && !FilmFromText("{}", nullptr, nullptr));
}

void TestTheFileAsWritten() {
  // Every field written out, here for the film the editor starts with. A number that is not
  // whole has nine significant digits: the float 2.8 is 2.79999995.
  const std::string expected =
      "{\n"
      "  \"format\": \"bf6-director-film\",\n"
      "  \"version\": 1,\n"
      "  \"title\": \"\",\n"
      "  \"fps\": 60,\n"
      "  \"shots\": [\n"
      "    {\n"
      "      \"id\": 1,\n"
      "      \"name\": \"Scene\",\n"
      "      \"length\": 600,\n"
      "      \"note\": \"\",\n"
      "      \"items\": [\n"
      "        {\n"
      "          \"id\": 2,\n"
      "          \"kind\": \"camera\",\n"
      "          \"name\": \"Camera 1\",\n"
      "          \"detail\": \"\",\n"
      "          \"tape\": 4,\n"
      "          \"hidden\": false,\n"
      "          \"locked\": false,\n"
      "          \"keys\": [],\n"
      "          \"views\": [],\n"
      "          \"clips\": [],\n"
      "          \"position\": [0, 0, 0],\n"
      "          \"marked\": false,\n"
      "          \"heading\": 0,\n"
      "          \"faced\": false,\n"
      "          \"kit\": \"\",\n"
      "          \"animation\": \"\",\n"
      "          \"speed\": 1,\n"
      "          \"focal_mm\": 35,\n"
      "          \"aperture\": 2.79999995,\n"
      "          \"focus_m\": 5,\n"
      "          \"shake\": 0,\n"
      "          \"time_of_day\": 12,\n"
      "          \"fog\": 0,\n"
      "          \"time_scale\": 1,\n"
      "          \"hud\": false\n"
      "        }\n"
      "      ]\n"
      "    }\n"
      "  ]\n"
      "}\n";
  CHECK(FilmToText(GameFilm()) == expected);
}

void TestOnlyAFilmIsRead() {
  Film film;
  film.title = "as it was";
  std::string error;
  CHECK(!FilmFromText("{\"format\": \"something-else\", \"shots\": [{}]}", &film, &error));
  CHECK(error == "not a BF6 Director film");
  error.clear();
  CHECK(!FilmFromText("{\"shots\": [{}]}", &film, &error) && error == "not a BF6 Director film");
  error.clear();
  CHECK(!FilmFromText("[\"bf6-director-film\"]", &film, &error) && error == "not a BF6 Director film");
  // Text that is not JSON: the reason says where it goes wrong.
  CHECK(!FilmFromText("{\"format\": \"bf6-director-film\",\n \"shots\": [}", &film, &error));
  CHECK(error == "not a BF6 Director film (line 2, column 12: expected a value)");
  CHECK(!FilmFromText("", &film, &error) && Has(error, "not a BF6 Director film") && Has(error, "line 1, column 1"));
  CHECK(film.title == "as it was" && film.shots.empty());   // untouched
}

void TestANewerFilmIsRefused() {
  Film film;
  std::string error;
  CHECK(!FilmFromText("{\"format\": \"bf6-director-film\", \"version\": 2, \"shots\": [{}]}", &film, &error));
  CHECK(error == "made by a newer BF6 Director (format version 2)" && film.shots.empty());
  CHECK(FilmFromText("{\"format\": \"bf6-director-film\", \"version\": 1, \"shots\": [{}]}", &film, &error));
  CHECK(FilmFromText(WithFields(""), &film, &error));   // no version: the first
}

void TestAFilmNeedsShots() {
  Film film;
  std::string error;
  for (const char* shots : {"", "\"shots\": [], ", "\"shots\": {}, ", "\"shots\": null, "}) {
    error.clear();
    CHECK(!FilmFromText(std::string("{") + shots + "\"format\": \"bf6-director-film\"}", &film, &error));
    CHECK(error == "the film has no shots");
  }
  CHECK(!FilmFromText("{\"format\": \"bf6-director-film\", \"shots\": [{}, 3]}", &film, &error));
  CHECK(error == "shot 2 is not an object" && film.shots.empty());
}

void TestAnUnknownKindIsNamed() {
  Film film;
  std::string error;
  CHECK(!FilmFromText(OneShot("{\"id\": 2, \"kind\": \"camera\"}, {\"id\": 3, \"kind\": \"drone\"}"), &film, &error));
  CHECK(error == "unknown item kind \"drone\" (shot 1, item 2)");
  CHECK(!FilmFromText(OneShot("{\"kind\": 3}"), &film, &error) && error == "unknown item kind 3 (shot 1, item 1)");
  CHECK(!FilmFromText(OneShot("{\"id\": 2}, \"camera\""), &film, &error));
  CHECK(error == "item 2 of shot 1 is not an object" && film.shots.empty());
  // An item that does not say what it is is an actor, as an item starts out.
  const Film plain = Opened(OneShot("{\"id\": 2}"));
  CHECK(ItemOf(plain, 0, 0).id == 2 && ItemOf(plain, 0, 0).kind == ItemKind::Actor);
  const Film four = Opened(OneShot("{\"id\": 2, \"kind\": \"actor\"}, {\"id\": 3, \"kind\": \"vehicle\"}, "
                                   "{\"id\": 4, \"kind\": \"camera\"}, {\"id\": 5, \"kind\": \"world\"}"));
  CHECK(ShotOf(four, 0).items.size() == 4 && ItemOf(four, 0, 0).kind == ItemKind::Actor &&
        ItemOf(four, 0, 1).kind == ItemKind::Vehicle && ItemOf(four, 0, 2).kind == ItemKind::Camera &&
        ItemOf(four, 0, 3).kind == ItemKind::World);
}

void TestKeysAreSortedWithTheirViews() {
  const Film film = Opened(OneShot("{\"id\": 2, \"kind\": \"camera\", \"keys\": [60, 0, 30, 60], \"views\": [" +
                                   ViewAt(1) + ", " + ViewAt(2) + ", " + ViewAt(3) + ", " + ViewAt(4) +
                                   "]}, {\"id\": 3, \"keys\": [5, 1, 5]}"));
  const Item& camera = ItemOf(film, 0, 0);
  CHECK(camera.keys == std::vector<int>({0, 30, 60}));
  // Each key keeps the view it came with; of the two at 60, the later in the file wins.
  CHECK(camera.views.size() == 3 && camera.views[0].position[0] == 2.0f && camera.views[1].position[0] == 3.0f &&
        camera.views[2].position[0] == 4.0f);
  CHECK(ItemOf(film, 0, 1).keys == std::vector<int>({1, 5}) && ItemOf(film, 0, 1).views.empty());
}

void TestViewsAreMadeToMatchTheKeys() {
  const Film film = Opened(OneShot(
      "{\"id\": 2, \"kind\": \"camera\", \"keys\": [0, 10, 20], \"views\": [{\"position\": [7, 0, 0], \"fov\": 40}]}, "
      "{\"id\": 3, \"kind\": \"camera\", \"keys\": [5], \"views\": [{\"fov\": 30}, {\"fov\": 20}]}, "
      "{\"id\": 4, \"kind\": \"camera\", \"keys\": [5], \"views\": [12]}, "
      "{\"id\": 5, \"kind\": \"actor\", \"keys\": [5], \"views\": [{\"fov\": 30}]}"));
  const CameraView blank{};
  // Too few: a default view for each key without one.
  const Item& few = ItemOf(film, 0, 0);
  CHECK(few.keys.size() == 3 && few.views.size() == 3 && few.views[0].position[0] == 7.0f && few.views[0].fov == 40.0f);
  CHECK(few.views.size() == 3 && Same(few.views[1], blank) && Same(few.views[2], blank));
  // Too many: the view without a key goes.
  const Item& many = ItemOf(film, 0, 1);
  CHECK(many.keys.size() == 1 && many.views.size() == 1 && many.views[0].fov == 30.0f);
  // A view that is not an object is a default one.
  const Item& odd = ItemOf(film, 0, 2);
  CHECK(odd.keys.size() == 1 && odd.views.size() == 1 && Same(odd.views[0], blank));
  // Nothing but a camera has views.
  const Item& actor = ItemOf(film, 0, 3);
  CHECK(actor.keys.size() == 1 && actor.views.empty());
}

void TestKeysThatAreNotFramesAreDropped() {
  const Film film = Opened(OneShot(
      "{\"id\": 2, \"kind\": \"camera\", \"keys\": [-5, 0, 10, \"x\", null], "
      "\"views\": [{\"fov\": 1}, {\"fov\": 2}, {\"fov\": 3}, {\"fov\": 4}, {\"fov\": 5}]}"));
  const Item& camera = ItemOf(film, 0, 0);
  // A key before frame 0, or one that is not a number, goes, and its view with it.
  CHECK(camera.keys == std::vector<int>({0, 10}));
  CHECK(camera.views.size() == 2 && camera.views[0].fov == 2.0f && camera.views[1].fov == 3.0f);
}

void TestAKeyPastTheEndLengthensTheShot() {
  // OneShot's shot is 100 frames long.
  CHECK(ShotOf(Opened(OneShot("{\"id\": 2, \"keys\": [0, 150]}")), 0).length == 151);
  CHECK(ShotOf(Opened(OneShot("{\"id\": 2, \"keys\": [100]}")), 0).length == 101);
  CHECK(ShotOf(Opened(OneShot("{\"id\": 2, \"keys\": [99]}")), 0).length == 100);
  // A shot is a frame long at least, and then as long as its keys need.
  CHECK(ShotOf(Opened(OneShot("", "\"id\": 1, \"length\": 0")), 0).length == 1);
  CHECK(ShotOf(Opened(OneShot("", "\"id\": 1, \"length\": -40")), 0).length == 1);
  CHECK(ShotOf(Opened(OneShot("{\"id\": 2, \"keys\": [3]}", "\"id\": 1, \"length\": -40")), 0).length == 4);
}

void TestBadIdsGetNewOnes() {
  const Film film = Opened(
      "{\"format\": \"bf6-director-film\", \"shots\": ["
      "{\"id\": 0, \"items\": [{\"id\": 5}, {\"id\": 5}, {\"id\": -1}]}, "
      "{\"id\": 3, \"items\": [{\"id\": 3}, {}]}]}");
  // The first to have an id keeps it. The others get new ones above the largest in the file, 5, in
  // the order they come: the shot without one, the second 5, the -1, the second 3, the one without.
  CHECK(film.shots.size() == 2);
  CHECK(ShotOf(film, 0).id == 6 && ItemOf(film, 0, 0).id == 5 && ItemOf(film, 0, 1).id == 7 &&
        ItemOf(film, 0, 2).id == 8);
  CHECK(ShotOf(film, 1).id == 3 && ItemOf(film, 1, 0).id == 9 && ItemOf(film, 1, 1).id == 10);
  // Up against the largest int there is no id above it: the lowest that is free instead.
  const Film top = Opened(
      "{\"format\": \"bf6-director-film\", \"shots\": [{\"id\": 2147483647, "
      "\"items\": [{\"id\": 2147483647}, {\"id\": 1}]}]}");
  CHECK(ShotOf(top, 0).id == 2147483647 && ItemOf(top, 0, 0).id == 2 && ItemOf(top, 0, 1).id == 1);
}

void TestNumbersThatAreNotFiniteAreDefaults() {
  constexpr float kInfinity = std::numeric_limits<float>::infinity();
  constexpr float kNotANumber = std::numeric_limits<float>::quiet_NaN();
  Film film = GameFilm();
  Item& camera = film.shots[0].items[0];
  camera.keys = {0};
  CameraView view;
  view.position[1] = 3.5f;
  view.yaw = kInfinity;
  view.fov = kNotANumber;
  camera.views = {view};
  camera.speed = -kInfinity;
  camera.focal_mm = kNotANumber;
  // JSON has no such numbers: they are written as null, and null reads as the field's default.
  const std::string text = FilmToText(film);
  CHECK(Has(text, "\"yaw\": null") && Has(text, "\"fov\": null") && Has(text, "\"speed\": null") &&
        Has(text, "\"focal_mm\": null"));
  const Film opened = Opened(text);
  const Item& back = ItemOf(opened, 0, 0);
  CHECK(back.id == 2 && back.views.size() == 1 && back.views[0].position[1] == 3.5f && back.views[0].yaw == 0.0f &&
        back.views[0].fov == 55.0f);
  CHECK(back.speed == 1.0f && back.focal_mm == 35.0f);
  // Written by hand: null, and a number too large for a float, are the defaults as well.
  const Film by_hand = Opened(
      "{\"format\": \"bf6-director-film\", \"fps\": null, \"shots\": [{\"length\": null, \"items\": [{\"kind\": "
      "\"world\", \"tape\": null, \"time_of_day\": null, \"fog\": 1e300, \"time_scale\": -1e39, \"hud\": null}]}]}");
  CHECK(by_hand.fps == 60 && ShotOf(by_hand, 0).length == 240);
  const Item& world = ItemOf(by_hand, 0, 0);
  CHECK(world.kind == ItemKind::World && world.tape == 0 && world.time_of_day == 12.0f && world.fog == 0.0f &&
        world.time_scale == 1.0f && !world.hud);
}

void TestTheRateIsHeldInRange() {
  CHECK(Opened(WithFields("\"fps\": 0, ")).fps == 1);
  CHECK(Opened(WithFields("\"fps\": -30, ")).fps == 1);
  CHECK(Opened(WithFields("\"fps\": 1000, ")).fps == 240);
  CHECK(Opened(WithFields("\"fps\": 23.976, ")).fps == 24);
  CHECK(Opened(WithFields("\"fps\": 24, ")).fps == 24);
  CHECK(Opened(WithFields("\"fps\": \"fast\", ")).fps == 60);   // not a number: the default
  CHECK(Opened(WithFields("")).fps == 60);                       // none given: the game's rate
}

void TestMissingFieldsAreDefaults() {
  const Film film = Opened(
      "{\"format\": \"bf6-director-film\", \"shots\": [{\"items\": [{\"kind\": \"camera\", \"keys\": [0], "
      "\"name\": \"  two  spaces  \"}]}]}");
  CHECK(film.title.empty() && film.fps == 60 && film.shots.size() == 1);
  const Shot& shot = ShotOf(film, 0);
  CHECK(shot.id == 1 && shot.name.empty() && shot.length == 240 && shot.note.empty() && shot.items.size() == 1);
  const Item& camera = ItemOf(film, 0, 0);
  const Item defaults{};
  CHECK(camera.id == 2 && camera.kind == ItemKind::Camera && camera.name == "  two  spaces  ");   // kept as it is
  CHECK(camera.detail.empty() && camera.tape == defaults.tape && !camera.hidden && !camera.locked &&
        camera.clips.empty());
  CHECK(camera.keys == std::vector<int>({0}) && camera.views.size() == 1 && Same(camera.views[0], CameraView{}));
  CHECK(Exact(camera.position[0], 0.0f) && Exact(camera.position[1], 0.0f) && Exact(camera.position[2], 0.0f));
  CHECK(!camera.marked && Exact(camera.heading, defaults.heading) && !camera.faced && camera.animation.empty() && Exact(camera.speed, defaults.speed));
  CHECK(camera.kit.empty());   // a film from before actors had a kind: none, so none is made
  CHECK(Exact(camera.focal_mm, defaults.focal_mm) && Exact(camera.aperture, defaults.aperture) &&
        Exact(camera.focus_m, defaults.focus_m) && Exact(camera.shake, defaults.shake));
  CHECK(Exact(camera.time_of_day, defaults.time_of_day) && Exact(camera.fog, defaults.fog) &&
        Exact(camera.time_scale, defaults.time_scale) && camera.hud == defaults.hud);
}

void TestClipsAreKeptAsTheyAre() {
  const Film film =
      Opened(OneShot("{\"id\": 2, \"clips\": [{\"start\": 150, \"length\": -3, \"label\": \"Halt\"}, 7, {}]}"));
  const Item& actor = ItemOf(film, 0, 0);
  // In their order and as they are; what is not a clip is left out.
  CHECK(actor.clips.size() == 2 && actor.clips[0].start == 150 && actor.clips[0].length == -3 &&
        actor.clips[0].label == "Halt" && actor.clips[1].start == 0 && actor.clips[1].length == 0 &&
        actor.clips[1].label.empty());
}

// A clip of the animation browser is kept by the clip's path, never by where the game holds it: a
// film opened again (or in another session of the game) looks the path up afresh.
void TestAnAnimationClipIsKeptByItsPath() {
  Film film = GameFilm();
  Item actor;
  actor.id = 7;
  actor.kind = ItemKind::Actor;
  actor.name = "Actor 1";
  const std::string path = "Animations/Glacier/Assets/3P/Locomotion/Stand/A_3P_Stand_Idle_01";
  actor.clips = {{30, 188, path}, {218, 90, "AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Back_01"}};
  film.shots[0].items.push_back(actor);
  const std::string text = FilmToText(film);
  CHECK(Has(text, "\"label\": \"" + path + "\""));
  CHECK(!Has(text, "0x"));   // no address of the game's
  const Film back = Opened(text);
  const Item& again = ItemOf(back, 0, 1);
  CHECK(again.clips.size() == 2 && again.clips[0].label == path && again.clips[0].start == 30 && again.clips[0].length == 188);
  CHECK(again.clips.size() == 2 && again.clips[1].label == "AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Back_01");
}

// A clip's speed, direction, in point and freeze frame are kept with it; a clip that has none of them
// is written as clips were before they existed, and a film from before reads them as none.
void TestAClipsSettingsAreWrittenAndRead() {
  Film film = GameFilm();
  Item actor = NewItem(3, ItemKind::Actor, "Lead");
  Clip plain;
  plain.start = 10;
  plain.length = 40;
  plain.label = "Kneel";
  Clip set = plain;
  set.start = 60;
  set.speed = 0.25f;
  set.reverse = true;
  set.in = 45;
  set.hold = true;
  actor.clips = {plain, set};
  film.shots[0].items.push_back(actor);
  const std::string text = FilmToText(film);
  CHECK(Has(text, "\"speed\": 0.25") && Has(text, "\"reverse\": true") && Has(text, "\"in\": 45") &&
        Has(text, "\"hold\": true"));
  const Film back = Opened(text);
  const Item& read = ItemOf(back, 0, 1);
  CHECK(read.clips.size() == 2 && Same(read.clips[0], plain) && Same(read.clips[1], set));
  // The plain one says none of them.
  Film only = GameFilm();
  Item one = NewItem(3, ItemKind::Actor, "Lead");
  one.clips = {plain};
  only.shots[0].items.push_back(one);
  const std::string plain_text = FilmToText(only);
  CHECK(!Has(plain_text, "\"reverse\"") && !Has(plain_text, "\"in\"") && !Has(plain_text, "\"hold\""));
  CHECK(Has(plain_text, "\"label\": \"Kneel\"\n"));   // its last field, as before
  // Read with care: a speed past the ends is held to them, one that is no number or no speed is 1, an
  // in point before the cue's start is its start.
  const Film odd = Opened(OneShot(
      "{\"id\": 2, \"clips\": [{\"start\": 0, \"length\": 10, \"label\": \"A\", \"speed\": 99, \"in\": -4},"
      "{\"start\": 20, \"length\": 10, \"label\": \"B\", \"speed\": \"fast\", \"reverse\": 1},"
      "{\"start\": 40, \"length\": 10, \"label\": \"C\", \"speed\": 0},"
      "{\"start\": 60, \"length\": 10, \"label\": \"D\", \"speed\": 0.01}]}"));
  const Item& clips = ItemOf(odd, 0, 0);
  CHECK(clips.clips.size() == 4);
  if (clips.clips.size() == 4) {
    CHECK(Exact(clips.clips[0].speed, kFastestClipSpeed) && clips.clips[0].in == 0);
    CHECK(Exact(clips.clips[1].speed, 1.0f) && !clips.clips[1].reverse);
    CHECK(Exact(clips.clips[2].speed, 1.0f));
    CHECK(Exact(clips.clips[3].speed, kSlowestClipSpeed));
  }
}

void TestAnActorsWalksAreWrittenAndRead() {
  Film film = GameFilm();
  Item actor = NewItem(3, ItemKind::Actor, "Lead");
  Walk walk;
  walk.start = 30;
  walk.gait = Gait::Run;
  walk.points = {{1.5f, 0.0f, -2.0f}, {4.0f, 0.5f, 6.25f}};
  actor.walks = {walk};
  film.shots[0].items.push_back(actor);
  const std::string text = FilmToText(film);
  CHECK(Has(text, "\"walks\": [") && Has(text, "\"gait\": \"run\"") && Has(text, "\"start\": 30"));
  const Film back = Opened(text);
  const Item& read = ItemOf(back, 0, 1);
  CHECK(read.walks.size() == 1 && Same(read.walks[0], walk));
  // A straight walk at the gait's own pace says neither; a curved one at a gentler pace says both.
  CHECK(!Has(text, "\"curve\"") && !Has(text, "\"pace\""));
  actor.walks[0].curve = 0.75f;
  actor.walks[0].pace = 0.5f;
  film.shots[0].items.back() = actor;
  const std::string shaped = FilmToText(film);
  CHECK(Has(shaped, "\"curve\": 0.75") && Has(shaped, "\"pace\": 0.5"));
  CHECK(Same(ItemOf(Opened(shaped), 0, 1).walks[0], actor.walks[0]));
  // An item with no walks writes none: a film without them reads as it was written before walks.
  CHECK(!Has(FilmToText(GameFilm()), "walks"));
  // Crouched.
  actor.walks[0].gait = Gait::Crouch;
  film.shots[0].items.back() = actor;
  const std::string crouched = FilmToText(film);
  CHECK(Has(crouched, "\"gait\": \"crouch\""));
  CHECK(ItemOf(Opened(crouched), 0, 1).walks[0].gait == Gait::Crouch);
  // Gait keys (core/walk.h GaitKey): written with the walk, read back in order, none written when there are none.
  CHECK(!Has(crouched, "gait_keys"));
  actor.walks[0].gait = Gait::Walk;
  actor.walks[0].gait_keys = {{240, Gait::Crouch}, {90, Gait::Run}};
  film.shots[0].items.back() = actor;
  const std::string keyed = FilmToText(film);
  CHECK(Has(keyed, "\"gait_keys\": [") && Has(keyed, "\"at\": 90") && Has(keyed, "\"gait\": \"crouch\""));
  const Film keyed_back = Opened(keyed);
  const std::vector<GaitKey>& keys = ItemOf(keyed_back, 0, 1).walks[0].gait_keys;
  CHECK(keys.size() == 2 && (keys[0] == GaitKey{90, Gait::Run}) && (keys[1] == GaitKey{240, Gait::Crouch}));
  // What is no key is left out, none sits before frame 1, two at a frame are one.
  const Film odd = Opened(OneShot(
      "{\"id\": 2, \"kind\": \"actor\", \"walks\": [{\"start\": 0, \"gait\": \"walk\", \"points\": [[1, 0, 1]], "
      "\"gait_keys\": [{\"at\": 60, \"gait\": \"run\"}, 5, {\"at\": 0, \"gait\": \"crouch\"}, {\"at\": 60, \"gait\": \"crouch\"}, "
      "{\"at\": 30, \"gait\": \"sprint\"}]}]}"));
  const std::vector<GaitKey>& left = ItemOf(odd, 0, 0).walks[0].gait_keys;
  CHECK(left.size() == 2 && (left[0] == GaitKey{1, Gait::Crouch}) && (left[1] == GaitKey{60, Gait::Crouch}));
}

// A take (a walk the person recorded) is written as its keys, [seconds, x, y, z, heading] each, with its
// name; nothing of a drawn walk's.
void TestAnActorsTakeIsWrittenAndRead() {
  Film film = GameFilm();
  Item actor = NewItem(3, ItemKind::Actor, "Lead");
  Walk take;
  take.start = 40;
  take.name = "Take 2";
  BodyKey a;
  a.seconds = 0;
  a.place = {1.25f, 2.0f, -3.0f};
  a.heading = 0.5f;
  BodyKey b;
  b.seconds = 0.375f;
  b.place = {1.5f, 2.0625f, -3.5f};
  b.heading = -2.75f;
  take.take = {a, b};
  actor.walks = {take};
  film.shots[0].items.push_back(actor);
  const std::string text = FilmToText(film);
  CHECK(Has(text, "\"take\": [") && Has(text, "\"name\": \"Take 2\"") && Has(text, "\"start\": 40"));
  CHECK(!Has(text, "\"points\"") && !Has(text, "\"gait\""));
  const Film back = Opened(text);
  const Item& read = ItemOf(back, 0, 1);
  CHECK(read.walks.size() == 1 && Same(read.walks[0], take));

  // Keys that are not five numbers, or do not come after the one before, are left out; a take left
  // with fewer than two keys is no walk at all.
  const Film odd = Opened(OneShot(
      "{\"id\": 2, \"kind\": \"actor\", \"walks\": ["
      "{\"start\": 10, \"name\": \"Take 1\", \"take\": [[0, 0, 0, 0, 0], [0.5, 1, 0, 0], \"x\", [0.25, 1, 0, 0, 0],"
      " [1, 2, 0, 0, 1]]},"
      "{\"start\": 50, \"take\": [[0, 0, 0, 0, 0]]}]}"));
  const Item& actor_read = ItemOf(odd, 0, 0);
  CHECK(actor_read.walks.size() == 1);
  if (actor_read.walks.size() == 1) {
    const Walk& w = actor_read.walks[0];
    CHECK(w.take.size() == 3 && w.name == "Take 1");
    if (w.take.size() == 3) CHECK(Exact(w.take[1].seconds, 0.25f) && Exact(w.take[2].heading, 1.0f));
  }
}

void TestWalksAreReadInOrderAndWhatIsNotAWalkIsLeftOut() {
  const Film film = Opened(OneShot(
      "{\"id\": 2, \"kind\": \"actor\", \"walks\": ["
      "{\"start\": 300, \"gait\": \"walk\", \"points\": [[1, 0, 1]]},"
      "{\"start\": -20, \"gait\": \"crawl\", \"points\": [[2, 0, 2], \"far\", [3, 0], 4]},"
      "7,"
      "{\"start\": 100, \"points\": []}]}"));
  const Item& actor = ItemOf(film, 0, 0);
  CHECK(actor.walks.size() == 3);
  if (actor.walks.size() == 3) {
    // By their starts; none before the first frame; a gait no version knows walks.
    CHECK(actor.walks[0].start == 0 && actor.walks[1].start == 100 && actor.walks[2].start == 300);
    CHECK(actor.walks[0].gait == Gait::Walk && actor.walks[2].gait == Gait::Walk);
    // A point is three numbers: one short of them is made up with 0, one that is not a list goes.
    CHECK(actor.walks[0].points.size() == 2 && Exact(actor.walks[0].points[1][0], 3.0f) &&
          Exact(actor.walks[0].points[1][2], 0.0f));
    CHECK(actor.walks[1].points.empty());
  }
}

// A vehicle's drives (core/drive.h): written with the vehicle, read back exactly, each field by its
// name; a drive recorded by hand as its keys and name only, as a walk's take is.
void TestAVehiclesDrivesAreWrittenAndRead() {
  Film film = GameFilm();
  Item tank = NewItem(3, ItemKind::Vehicle, "M1 Abrams");
  tank.kit = "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/CombatGround/Vehicle_Abrams_SP";
  tank.position[0] = 10.0f;
  tank.heading = 90.0f;
  Drive drive;
  drive.start = 30;
  drive.points = {{20.0f, 1.5f, -4.0f}, {35.25f, 2.0f, 8.0f}};
  drive.curve = 0.25f;
  drive.speed = 11.5f;
  drive.rolling_end = true;
  tank.drives = {drive};
  film.shots[0].items.push_back(tank);
  const std::string text = FilmToText(film);
  CHECK(Has(text, "\"drives\": [") && Has(text, "\"start\": 30") && Has(text, "\"curve\": 0.25") &&
        Has(text, "\"speed\": 11.5") && Has(text, "\"rolling_end\": true") && Has(text, "\"rolling_start\": false"));
  const Film opened = Opened(text);
  const Item& read = ItemOf(opened, 0, 1);
  CHECK(read.kind == ItemKind::Vehicle && read.drives.size() == 1);
  if (read.drives.size() == 1) CHECK(Same(read.drives[0], drive));
  // Its own speed (0) and the default curve are written as they are: the kind's speed is the reader's.
  tank.drives[0].speed = 0;
  tank.drives[0].curve = kDriveCurve;
  film.shots[0].items.back() = tank;
  const Film reopened = Opened(FilmToText(film));
  const Item& plain = ItemOf(reopened, 0, 1);
  CHECK(plain.drives.size() == 1 && Exact(plain.drives[0].speed, 0.0f) && Exact(plain.drives[0].curve, kDriveCurve));

  // Recorded by hand: its name and keys, nothing of a drawn drive's.
  Drive driven;
  driven.start = 200;
  driven.name = "Drive 2";
  BodyKey a;
  a.place = {10.0f, 0.0f, 0.0f};
  a.heading = 1.5f;
  BodyKey b;
  b.seconds = 1.75f;
  b.place = {30.0f, 0.5f, -2.0f};
  b.heading = 1.25f;
  driven.take = {a, b};
  tank.drives.push_back(driven);
  film.shots[0].items.back() = tank;
  const std::string taken = FilmToText(film);
  CHECK(Has(taken, "\"name\": \"Drive 2\"") && Has(taken, "\"take\": ["));
  const Film retaken = Opened(taken);
  const Item& back = ItemOf(retaken, 0, 1);
  CHECK(back.drives.size() == 2);
  if (back.drives.size() == 2) CHECK(Same(back.drives[1], driven) && back.drives[1].points.empty());
}

// Only an item that has drives writes them: a film without any is written exactly as before drives,
// a vehicle without one included (TestTheFileAsWritten holds the rest of that text).
// A vehicle's cues (core/vehicle_cue.h): written with the vehicle, read back, put in order, an unknown kind
// left out; a film without any writes none, and a cue on anything but a vehicle is not read.
void TestAVehiclesCuesAreWrittenAndRead() {
  Film film = GameFilm();
  Item tank = NewItem(3, ItemKind::Vehicle, "M1 Abrams");
  CHECK(!Has(FilmToText(film), "cues"));
  tank.cues = {{400, VehicleCueKind::Explode}, {120, VehicleCueKind::Explode}};
  film.shots[0].items.push_back(tank);
  const std::string text = FilmToText(film);
  CHECK(Has(text, "\"cues\": [") && Has(text, "\"frame\": 120") && Has(text, "\"kind\": \"explode\""));
  const Film opened = Opened(text);
  const Item& read = ItemOf(opened, 0, 1);
  CHECK(read.cues.size() == 2 && read.cues[0].frame == 120 && read.cues[1].frame == 400);
  const Film odd = Opened(OneShot(
      "{\"id\": 2, \"kind\": \"vehicle\", \"cues\": [{\"frame\": 90, \"kind\": \"explode\"}, "
      "{\"frame\": 50, \"kind\": \"sink\"}, {\"frame\": -4, \"kind\": \"explode\"}, 7]},"
      "{\"id\": 3, \"kind\": \"actor\", \"cues\": [{\"frame\": 10, \"kind\": \"explode\"}]}"));
  CHECK(ItemOf(odd, 0, 0).cues.size() == 2 && ItemOf(odd, 0, 0).cues[0].frame == 0 && ItemOf(odd, 0, 0).cues[1].frame == 90);
  CHECK(ItemOf(odd, 0, 1).cues.empty());
}

// A vehicle's engine is on unless the film says off: only an engine switched off is written, and a film
// without the word reads every engine on. Fails if an older film's helicopters come back with still rotors.
void TestAVehiclesEngineIsWrittenOnlyWhenOff() {
  Film film = GameFilm();
  Item heli = NewItem(3, ItemKind::Vehicle, "UH-60 Black Hawk");
  CHECK(heli.engine);
  film.shots[0].items.push_back(heli);
  CHECK(!Has(FilmToText(film), "engine"));
  CHECK(ItemOf(Opened(FilmToText(film)), 0, 1).engine);
  CHECK(!Has(FilmToText(film), "spin_out"));
  film.shots[0].items.back().spin_out = 415;
  CHECK(ItemOf(Opened(FilmToText(film)), 0, 1).spin_out == 415);
  film.shots[0].items.back().engine = false;
  const std::string text = FilmToText(film);
  CHECK(Has(text, "\"engine\": false"));
  CHECK(!ItemOf(Opened(text), 0, 1).engine);
  CHECK(ItemOf(Opened(OneShot("{\"id\": 2, \"kind\": \"vehicle\"}")), 0, 0).engine);
}

void TestAFilmWithoutDrivesWritesNone() {
  CHECK(!Has(FilmToText(GameFilm()), "drives"));
  CHECK(!Has(FilmToText(GameFilm()), "rolling"));
  Film film = GameFilm();
  Item car = NewItem(3, ItemKind::Vehicle, "Marauder");
  car.position[2] = 4.0f;
  film.shots[0].items.push_back(car);
  const std::string text = FilmToText(film);
  CHECK(!Has(text, "drives") && !Has(text, "rolling"));
  CHECK(ItemOf(Opened(text), 0, 1).drives.empty());
}

// A drive is read by its fields' names, and what does not fit is put right: by their starts (none before
// frame 0), the curve inside 0..1 (the default when it is no number), the speed inside 0..400 m/s (its
// kind's own when it is no number), a take of fewer than two keys left out, a point short of three
// numbers made up with 0.
void TestDrivesAreReadInOrderAndHeldInRange() {
  const Film film = Opened(OneShot(
      "{\"id\": 2, \"kind\": \"vehicle\", \"drives\": ["
      "{\"start\": 500, \"points\": [[1, 0, 1]], \"curve\": 7, \"speed\": 9000},"
      "{\"start\": -20, \"points\": [[2, 0, 2], \"far\", [3, 0], 4], \"curve\": -1, \"speed\": -5,"
      " \"rolling_start\": true},"
      "7,"
      "{\"start\": 100, \"points\": [], \"curve\": \"round\", \"speed\": null},"
      "{\"start\": 50, \"name\": \"Drive 1\", \"take\": [[0, 0, 0, 0, 0]]},"
      "{\"start\": 60, \"name\": \"Drive 2\", \"take\": [[0, 0, 0, 0, 0], [0.5, 1, 0, 0, 0], [0.25, 2, 0, 0, 0]]}]}"));
  const Item& vehicle = ItemOf(film, 0, 0);
  CHECK(vehicle.drives.size() == 4);
  if (vehicle.drives.size() == 4) {
    const std::vector<Drive>& d = vehicle.drives;
    CHECK(d[0].start == 0 && d[1].start == 60 && d[2].start == 100 && d[3].start == 500);
    CHECK(Exact(d[0].curve, 0.0f) && Exact(d[0].speed, 0.0f) && d[0].rolling_start && !d[0].rolling_end);
    CHECK(d[0].points.size() == 2 && Exact(d[0].points[1][0], 3.0f) && Exact(d[0].points[1][2], 0.0f));
    // The take keeps its keys that come one after another; the third, earlier than the second, goes.
    CHECK(d[1].name == "Drive 2" && d[1].take.size() == 2);
    CHECK(Exact(d[2].curve, kDriveCurve) && Exact(d[2].speed, 0.0f) && d[2].points.empty());
    CHECK(Exact(d[3].curve, 1.0f) && Exact(d[3].speed, 400.0f));
  }
}

// Only a vehicle drives: "drives" on another kind of item is left out, and the rest of that item is
// read as it would be without it (as a build from before drives reads every item: by name).
void TestDrivesOfAnythingButAVehicleAreLeftOut() {
  const Film film = Opened(OneShot(
      "{\"id\": 2, \"kind\": \"actor\", \"name\": \"Lead\", \"kit\": \"k\","
      " \"drives\": [{\"start\": 5, \"points\": [[1, 0, 1]]}],"
      " \"walks\": [{\"start\": 7, \"gait\": \"run\", \"points\": [[2, 0, 2]]}], \"heading\": 45}"));
  const Item& actor = ItemOf(film, 0, 0);
  CHECK(actor.kind == ItemKind::Actor && actor.drives.empty());
  CHECK(actor.name == "Lead" && actor.kit == "k" && Exact(actor.heading, 45.0f));
  CHECK(actor.walks.size() == 1 && actor.walks[0].start == 7 && actor.walks[0].gait == Gait::Run);
}

void TestAKeysEaseIsWrittenByName() {
  Film film = GameFilm();
  Item& camera = film.shots[0].items[0];
  camera.keys = {0, 30};
  camera.views.resize(2);
  camera.views[1].ease = KeyEase::EaseOut;
  const std::string text = FilmToText(film);
  CHECK(Has(text, "\"ease\": \"smooth\"") && Has(text, "\"ease\": \"ease-out\""));
  const Film back = Opened(text);
  CHECK(ItemOf(back, 0, 0).views.size() == 2 && ItemOf(back, 0, 0).views[0].ease == KeyEase::Smooth &&
        ItemOf(back, 0, 0).views[1].ease == KeyEase::EaseOut);
}

void TestAnEaseThatIsNoneIsSmooth() {
  // A film from before keys had an ease, and eases no version knows: flown as they always were.
  const Film film = Opened(OneShot(
      "{\"id\": 2, \"kind\": \"camera\", \"keys\": [0, 10, 20, 30, 40], \"views\": [{\"fov\": 40}, "
      "{\"fov\": 41, \"ease\": \"hold\"}, {\"fov\": 42, \"ease\": \"bouncy\"}, {\"fov\": 43, \"ease\": 3}, "
      "{\"fov\": 44, \"ease\": \"LINEAR\"}]}"));
  const Item& camera = ItemOf(film, 0, 0);
  CHECK(camera.views.size() == 5);
  if (camera.views.size() == 5) {
    CHECK(camera.views[0].ease == KeyEase::Smooth && camera.views[1].ease == KeyEase::Hold);
    CHECK(camera.views[2].ease == KeyEase::Smooth && camera.views[3].ease == KeyEase::Smooth &&
          camera.views[4].ease == KeyEase::Smooth);
    CHECK(camera.views[4].fov == 44.0f);                 // the rest of such a view is kept
  }
}

// A camera that works with an actor (core/camera_rig.h): its way, its actor and where he stood at each
// of its keys, written only where there is something to say.
void TestACamerasRigIsWrittenAndRead() {
  Film film = GameFilm();
  Item actor = NewItem(50, ItemKind::Actor, "Actor 1");
  actor.marked = true;
  film.shots[0].items.push_back(actor);
  Item& camera = film.shots[0].items[0];
  const std::string own = FilmToText(film);
  CHECK(!Has(own, "\"rig\"") && !Has(own, "\"subject\"") && !Has(own, "\"anchor\""));
  camera.rig = CameraRig::Follow;
  camera.subject = 50;
  camera.keys = {0, 30};
  camera.views = {Seen(1, 2, 3, 0.5f, -0.25f, 0, 50), Seen(4, 5, 6, 1, 0, 0, 40)};
  camera.views[0].anchored = true;
  camera.views[0].anchor[0] = -0.0f;
  camera.views[0].anchor[1] = 1.5f;
  camera.views[0].anchor[2] = -1234.5678f;
  camera.views[0].anchor_heading = 2.75f;
  const std::string text = FilmToText(film);
  CHECK(Has(text, "\"rig\": \"follow\"") && Has(text, "\"subject\": 50") && Has(text, "\"anchor\": ["));
  const Film back = Opened(text);
  CHECK(Same(back, film));
  const Item& read = ItemOf(back, 0, 0);
  CHECK(read.rig == CameraRig::Follow && read.subject == 50 && read.views.size() == 2);
  if (read.views.size() == 2) {
    CHECK(read.views[0].anchored && !read.views[1].anchored);
    CHECK(Exact(read.views[0].anchor[2], -1234.5678f) && Exact(read.views[0].anchor_heading, 2.75f));
  }
  for (CameraRig rig : {CameraRig::Watch, CameraRig::Eyes}) {
    camera.rig = rig;
    CHECK(ItemOf(Opened(FilmToText(film)), 0, 0).rig == rig);
  }
  // Its own camera that remembers its actor keeps him.
  camera.rig = CameraRig::Own;
  const Film kept = Opened(FilmToText(film));
  CHECK(ItemOf(kept, 0, 0).rig == CameraRig::Own && ItemOf(kept, 0, 0).subject == 50);
}

void TestAFilmFromBeforeRigsFliesItsOwnPaths() {
  const Film film = Opened(OneShot(
      "{\"id\": 2, \"kind\": \"camera\", \"keys\": [0, 10], \"views\": [{\"fov\": 40}, {\"fov\": 41}]}, "
      "{\"id\": 3, \"kind\": \"actor\", \"marked\": true}"));
  const Item& camera = ItemOf(film, 0, 0);
  CHECK(camera.rig == CameraRig::Own && camera.subject == 0 && camera.views.size() == 2);
  if (camera.views.size() == 2) CHECK(!camera.views[0].anchored && !camera.views[1].anchored);
}

// A rig whose actor is not one of its shot's, or of a way no version knows, is a camera of its own; an
// anchor that is not four numbers is none.
void TestARigWithoutItsActorIsItsOwn() {
  const Film film = Opened(
      "{\"format\": \"bf6-director-film\", \"version\": 1, \"fps\": 60, \"shots\": ["
      "{\"id\": 1, \"length\": 100, \"items\": ["
      "{\"id\": 2, \"kind\": \"camera\", \"rig\": \"watch\", \"subject\": 3}, "
      "{\"id\": 3, \"kind\": \"vehicle\"}, "
      "{\"id\": 4, \"kind\": \"camera\", \"rig\": \"follow\", \"subject\": 9}, "
      "{\"id\": 5, \"kind\": \"camera\", \"rig\": \"orbit\", \"subject\": 6}, "
      "{\"id\": 6, \"kind\": \"actor\"}, "
      "{\"id\": 7, \"kind\": \"camera\", \"rig\": \"eyes\", \"subject\": 8, \"keys\": [0, 10, 20], \"views\": ["
      "{\"anchor\": [1, 2]}, {\"anchor\": [1, 2, \"x\", 4]}, {\"anchor\": [1, 2, 3, 0.5]}]}]}, "
      "{\"id\": 10, \"length\": 100, \"items\": [{\"id\": 8, \"kind\": \"actor\"}]}]}");
  CHECK(film.shots.size() == 2);
  CHECK(ItemOf(film, 0, 0).rig == CameraRig::Own && ItemOf(film, 0, 0).subject == 0);   // a vehicle
  CHECK(ItemOf(film, 0, 2).rig == CameraRig::Own && ItemOf(film, 0, 2).subject == 0);   // no one
  CHECK(ItemOf(film, 0, 3).rig == CameraRig::Own && ItemOf(film, 0, 3).subject == 6);   // no such way
  const Item& eyes = ItemOf(film, 0, 5);
  CHECK(eyes.rig == CameraRig::Own && eyes.subject == 0);   // an actor of another shot
  CHECK(eyes.views.size() == 3);
  if (eyes.views.size() == 3) {
    CHECK(!eyes.views[0].anchored && !eyes.views[1].anchored && eyes.views[2].anchored);
    CHECK(eyes.views[2].anchor[2] == 3.0f && eyes.views[2].anchor_heading == 0.5f);
  }
}

void TestLookAndSpeedCurvesRoundTrip() {
  Film film = GameFilm();
  Shot& shot = film.shots[0];
  SetLookKey(&shot.dof_focus_keys, 0, 5.0f, KeyEase::Smooth);
  SetLookKey(&shot.dof_focus_keys, 120, 22.5f, KeyEase::Ease);
  SetLookKey(&shot.dof_blur_keys, 0, 0.8f, KeyEase::Linear);
  SetLookKey(&shot.exposure_keys, 60, -1.25f, KeyEase::Hold);
  SetLookKey(&shot.fade_keys, 0, 1.0f, KeyEase::EaseOut);
  SetLookKey(&shot.fade_keys, 30, 0.0f, KeyEase::EaseIn);
  SetSpeedKey(&shot.speed_keys, 0, 1.0f, KeyEase::Ease);
  SetSpeedKey(&shot.speed_keys, 60, 0.25f, KeyEase::Ease);
  SetSpeedKey(&shot.speed_keys, 120, 1.0f, KeyEase::Ease);
  shot.dof_focus_actor = 3;

  const std::string text = FilmToText(film);
  CHECK(text.find("look_keys") != std::string::npos);
  CHECK(text.find("speed_keys") != std::string::npos);
  CHECK(text.find("dof_focus_actor") != std::string::npos);
  const Film back = Opened(text);
  CHECK(back.shots.size() == 1);
  const Shot& out = back.shots[0];
  CHECK(out.dof_focus_keys.size() == 2 && out.dof_focus_keys[1].frame == 120 && out.dof_focus_keys[1].ease == KeyEase::Ease);
  CHECK(std::fabs(out.dof_focus_keys[1].value - 22.5f) < 1e-4f);
  CHECK(out.dof_blur_keys.size() == 1 && out.dof_blur_keys[0].ease == KeyEase::Linear);
  CHECK(out.exposure_keys.size() == 1 && out.exposure_keys[0].ease == KeyEase::Hold);
  CHECK(out.fade_keys.size() == 2 && std::fabs(out.fade_keys[0].value - 1.0f) < 1e-4f);
  CHECK(out.speed_keys.size() == 3 && std::fabs(out.speed_keys[1].speed - 0.25f) < 1e-4f);
  CHECK(out.dof_focus_actor == 3);

  // A film without curves omits the keys cleanly for backward compatibility.
  const std::string plain = FilmToText(GameFilm());
  CHECK(plain.find("look_keys") == std::string::npos);
  CHECK(plain.find("speed_keys") == std::string::npos);
  CHECK(plain.find("dof_focus_actor") == std::string::npos);
}

void TestActorAimTargetRoundTrip() {
  Film film = GameFilm();
  Shot& shot = film.shots[0];
  const int cam_id = shot.items.front().id;
  Item a = NewItem(3, ItemKind::Actor, "Actor 1");
  a.aim_target = cam_id;  // Camera 1
  Item b = NewItem(4, ItemKind::Actor, "Actor 2");
  b.aim_has_point = true;
  b.aim_point[0] = 10.0f;
  b.aim_point[1] = 2.0f;
  b.aim_point[2] = -5.0f;
  Item stale = NewItem(5, ItemKind::Actor, "Actor 3");
  stale.aim_target = 999;  // nonexistent target should clear on load
  shot.items.push_back(a);
  shot.items.push_back(b);
  shot.items.push_back(stale);
  const std::string text = FilmToText(film);
  CHECK(text.find("aim_target") != std::string::npos);
  CHECK(text.find("aim_point") != std::string::npos);
  const Film back = Opened(text);
  const auto find = [&](int id) -> const Item* {
    for (const Item& one : back.shots[0].items)
      if (one.id == id) return &one;
    return nullptr;
  };
  CHECK(find(3) && find(3)->aim_target == cam_id && !find(3)->aim_has_point);
  CHECK(find(4) && find(4)->aim_target == 0 && find(4)->aim_has_point && std::fabs(find(4)->aim_point[2] - (-5.0f)) < 1e-4f);
  CHECK(find(5) && find(5)->aim_target == 0);
}

// An actor's weapon (core/weapon_names.h) is kept by its path; a film without one is written as
// before actors had any, and only an actor has one.
void TestAnActorsWeaponIsWrittenAndRead() {
  Film film = GameFilm();
  Shot& shot = film.shots[0];
  CHECK(FilmToText(film).find("\"weapon\"") == std::string::npos);
  Item armed = NewItem(3, ItemKind::Actor, "Actor 1");
  armed.weapon = "Common/Hardware/Weapons/MG/M250/M250_Ability";
  Item plain = NewItem(4, ItemKind::Actor, "Actor 2");
  shot.items.push_back(armed);
  shot.items.push_back(plain);
  const std::string text = FilmToText(film);
  CHECK(text.find("\"weapon\": \"Common/Hardware/Weapons/MG/M250/M250_Ability\"") != std::string::npos);
  const Film back = Opened(text);
  const auto find = [&](int id) -> const Item* {
    for (const Item& one : back.shots[0].items)
      if (one.id == id) return &one;
    return nullptr;
  };
  CHECK(find(3) && find(3)->weapon == "Common/Hardware/Weapons/MG/M250/M250_Ability");
  CHECK(find(4) && find(4)->weapon.empty());
  // What is not text is no weapon, and a camera has none.
  Film odd;
  std::string error;
  CHECK(FilmFromText("{\"format\": \"bf6-director-film\", \"version\": 1, \"title\": \"t\", \"fps\": 24, "
                     "\"shots\": [{\"id\": 1, \"name\": \"s\", \"length\": 10, \"items\": ["
                     "{\"id\": 2, \"kind\": \"actor\", \"name\": \"Lead\", \"weapon\": 7},"
                     "{\"id\": 3, \"kind\": \"camera\", \"name\": \"Cam\", \"weapon\": \"Common/Hardware/Weapons/MG/M250/M250_Ability\"}]}]}",
                     &odd, &error));
  CHECK(odd.shots.size() == 1 && odd.shots[0].items.size() == 2);
  if (odd.shots.size() == 1 && odd.shots[0].items.size() == 2) {
    CHECK(odd.shots[0].items[0].weapon.empty());
    CHECK(odd.shots[0].items[1].weapon.empty());
  }
}

}  // namespace

int main() {
  {
    bf6d::Document doc(bf6d::GameFilm());
    doc.SetFilePath("scene.bf6film");
    doc.MarkRecovered();
    CHECK(doc.dirty());
    doc.MarkSaved();
    CHECK(!doc.dirty());
    bf6d::Film film;
    std::string name, error;
    CHECK(bf6d::FilmFromText(bf6d::FilmToText(doc.film(), &doc.file_path()), &film, &error, &name));
    CHECK(name == "scene.bf6film");
    CHECK(bf6d::FilmToText(film).find("recovery_file") == std::string::npos);
    doc = bf6d::Document(bf6d::GameFilm());
    CHECK(doc.file_path().empty());
    CHECK(bf6d::FilmFromText(bf6d::FilmToText(doc.film(), &doc.file_path()), &film, &error, &name));
    CHECK(name.empty());
  }
  TestAFilmComesBackAsItWas();
  TestTheGameFilmComesBack();
  TestTheFileAsWritten();
  TestOnlyAFilmIsRead();
  TestANewerFilmIsRefused();
  TestAFilmNeedsShots();
  TestAnUnknownKindIsNamed();
  TestKeysAreSortedWithTheirViews();
  TestViewsAreMadeToMatchTheKeys();
  TestKeysThatAreNotFramesAreDropped();
  TestAKeyPastTheEndLengthensTheShot();
  TestBadIdsGetNewOnes();
  TestNumbersThatAreNotFiniteAreDefaults();
  TestTheRateIsHeldInRange();
  TestMissingFieldsAreDefaults();
  TestClipsAreKeptAsTheyAre();
  TestAnAnimationClipIsKeptByItsPath();
  TestAClipsSettingsAreWrittenAndRead();
  TestAnActorsWalksAreWrittenAndRead();
  TestAnActorsTakeIsWrittenAndRead();
  TestWalksAreReadInOrderAndWhatIsNotAWalkIsLeftOut();
  TestAnActorsWeaponIsWrittenAndRead();
  TestAVehiclesDrivesAreWrittenAndRead();
  TestAVehiclesCuesAreWrittenAndRead();
  TestAVehiclesEngineIsWrittenOnlyWhenOff();
  TestAFilmWithoutDrivesWritesNone();
  TestDrivesAreReadInOrderAndHeldInRange();
  TestDrivesOfAnythingButAVehicleAreLeftOut();
  TestAKeysEaseIsWrittenByName();
  TestAnEaseThatIsNoneIsSmooth();
  TestACamerasRigIsWrittenAndRead();
  TestAFilmFromBeforeRigsFliesItsOwnPaths();
  TestARigWithoutItsActorIsItsOwn();
  TestLookAndSpeedCurvesRoundTrip();
  TestActorAimTargetRoundTrip();
  return test::Finish("film_io_tests");
}
