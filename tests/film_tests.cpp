#include <limits>
#include <set>
#include <string>
#include <vector>

#include "check.h"
#include "core/film.h"

using namespace bf6d;

namespace {

Film TwoShots() {
  Film film;
  film.title = "Test";
  film.fps = 24;
  Shot a;
  a.id = 1;
  a.name = "One";
  a.length = 100;
  Item actor;
  actor.id = 2;
  actor.kind = ItemKind::Actor;
  actor.name = "Lead";
  actor.keys = {10, 40};
  a.items.push_back(actor);
  Item camera;
  camera.id = 3;
  camera.kind = ItemKind::Camera;
  camera.name = "A cam";
  camera.keys = {0, 60};
  a.items.push_back(camera);
  Shot b;
  b.id = 4;
  b.name = "Two";
  b.length = 50;
  film.shots = {a, b};
  return film;
}

void TestSample() {
  const Film film = SampleFilm();
  CHECK(film.fps > 0 && !film.title.empty() && film.shots.size() >= 3);
  std::set<int> ids;
  size_t count = 0;
  bool has_camera = false;
  for (const Shot& shot : film.shots) {
    CHECK(shot.length > 0 && !shot.name.empty());
    ids.insert(shot.id);
    ++count;
    for (const Item& item : shot.items) {
      ids.insert(item.id);
      ++count;
      has_camera = has_camera || item.kind == ItemKind::Camera;
      for (const Clip& clip : item.clips) CHECK(clip.start >= 0 && clip.start + clip.length <= shot.length);
      for (size_t i = 1; i < item.keys.size(); ++i) CHECK(item.keys[i - 1] < item.keys[i]);
    }
  }
  CHECK(ids.size() == count);       // every shot and item has its own id
  CHECK(ids.count(0) == 0);         // 0 means "nothing selected"
  CHECK(has_camera);
}

void TestSelectionAndPlayhead() {
  Document doc(TwoShots());
  CHECK(doc.shot_index() == 0 && doc.selected_id() == 0 && doc.playhead() == 0);
  CHECK(!doc.dirty() && !doc.CanUndo() && !doc.CanRedo());

  doc.Select(3);
  CHECK(doc.selected() && doc.selected()->name == "A cam");
  doc.Select(999);                                   // not in this shot
  CHECK(doc.selected_id() == 0 && doc.selected() == nullptr);

  doc.SetPlayhead(60);
  CHECK(doc.playhead() == 60);
  doc.SetPlayhead(5000);
  CHECK(doc.playhead() == 99);                       // last frame of a 100-frame shot
  doc.SetPlayhead(-3);
  CHECK(doc.playhead() == 0);

  doc.Select(2);
  doc.SetPlayhead(80);
  doc.SelectShot(1);
  CHECK(doc.shot_index() == 1 && doc.shot().name == "Two");
  CHECK(doc.selected_id() == 0);                     // selection belongs to a shot
  CHECK(doc.playhead() == 49);                       // and the playhead stays inside it
  doc.SelectShot(7);
  CHECK(doc.shot_index() == 1);                      // out of range: ignored
  CHECK(!doc.dirty());                               // looking around is not an edit
}

void TestEditUndoRedo() {
  Document doc(TwoShots());
  doc.Select(2);
  Item* item = doc.EditSelected("Rename actor");
  CHECK(item != nullptr);
  item->name = "Point man";
  CHECK(doc.dirty() && doc.CanUndo() && doc.UndoLabel() == "Rename actor");

  CHECK(doc.Undo());
  CHECK(doc.shot().items[0].name == "Lead");
  CHECK(!doc.dirty() && !doc.CanUndo() && doc.CanRedo() && doc.RedoLabel() == "Rename actor");
  CHECK(doc.selected_id() == 2);                     // undo brings the selection back too

  CHECK(doc.Redo());
  CHECK(doc.shot().items[0].name == "Point man" && doc.dirty() && !doc.CanRedo());

  CHECK(doc.Undo());
  doc.EditSelected("Move actor")->position[0] = 4.0f;
  CHECK(!doc.CanRedo());                             // a new edit ends the redo history
  CHECK(doc.Undo());                                 // one step back,
  CHECK(!doc.Undo());                                // then nothing left

  doc.Select(0);
  CHECK(doc.EditSelected("Nothing") == nullptr);     // nothing selected: no edit, no undo step
  CHECK(!doc.CanUndo());
}

void TestGesturesCoalesce() {
  Document doc(TwoShots());
  doc.Select(3);
  // Dragging a slider edits every frame; it is still one undo step.
  for (int i = 0; i < 20; ++i) doc.EditSelected("Change focal length", "focal")->focal_mm = 35.0f + i;
  doc.EndGesture();
  for (int i = 0; i < 5; ++i) doc.EditSelected("Change focal length", "focal")->focal_mm = 85.0f + i;
  doc.EndGesture();
  doc.EditSelected("Change aperture", "aperture")->aperture = 1.4f;
  doc.EditSelected("Change focus", "focus")->focus_m = 9.0f;   // a different field: a new step

  CHECK(doc.selected()->focal_mm == 89.0f);
  CHECK(doc.Undo() && doc.selected()->focus_m != 9.0f);
  CHECK(doc.Undo() && doc.selected()->aperture != 1.4f && doc.selected()->focal_mm == 89.0f);
  CHECK(doc.Undo() && doc.selected()->focal_mm == 54.0f);
  CHECK(doc.Undo() && doc.selected()->focal_mm != 54.0f && !doc.CanUndo());
}

void TestSavedState() {
  Document doc(TwoShots());
  doc.Select(2);
  doc.EditSelected("Rename actor")->name = "X";
  doc.MarkSaved();
  CHECK(!doc.dirty());
  doc.Undo();
  CHECK(doc.dirty());                                // older than the saved state
  doc.Redo();
  CHECK(!doc.dirty());                               // back at exactly what was saved
}

void TestShots() {
  Document doc(TwoShots());
  const int index = doc.AddShot("Three");
  CHECK(index == 2 && doc.shot_index() == 2 && doc.film().shots.size() == 3);
  CHECK(doc.shot().name == "Three" && doc.shot().length > 0 && doc.shot().id != 0);
  CHECK(doc.UndoLabel() == "Add shot");

  doc.SelectShot(0);
  CHECK(doc.DuplicateShot());
  CHECK(doc.film().shots.size() == 4 && doc.shot_index() == 1);
  CHECK(doc.shot().name == "One copy" && doc.shot().items.size() == 2);
  std::set<int> ids;
  size_t count = 0;
  for (const Shot& shot : doc.film().shots) {
    ids.insert(shot.id);
    ++count;
    for (const Item& item : shot.items) {
      ids.insert(item.id);
      ++count;
    }
  }
  CHECK(ids.size() == count);                        // the copy got ids of its own

  CHECK(doc.DeleteShot());
  CHECK(doc.film().shots.size() == 3 && doc.shot().name == "One");
  CHECK(doc.Undo() && doc.film().shots.size() == 4);

  Film single;
  single.shots.push_back(Shot{});
  Document last(single);
  CHECK(!last.DeleteShot());                         // a film always has a shot
  CHECK(!last.CanUndo());
}

void TestItems() {
  Document doc(TwoShots());
  const int id = doc.AddItem(ItemKind::Vehicle, "Helicopter");
  CHECK(id != 0 && id != 2 && id != 3 && doc.selected_id() == id);
  CHECK(doc.shot().items.size() == 3 && doc.selected()->kind == ItemKind::Vehicle);
  CHECK(doc.selected()->tape == 1);                  // the first tape colour nothing else uses

  CHECK(doc.RemoveSelected());
  CHECK(doc.shot().items.size() == 2 && doc.selected_id() == 0);
  CHECK(!doc.RemoveSelected());                      // nothing selected
  CHECK(doc.Undo() && doc.shot().items.size() == 3 && doc.selected_id() == id);

  // Ids are never reused, not even after an undo.
  doc.Undo();
  const int second = doc.AddItem(ItemKind::Actor, "Extra");
  CHECK(second != id);
}

void TestKeys() {
  Document doc(TwoShots());
  doc.Select(2);                                     // keys at 10 and 40
  doc.SetPlayhead(25);
  CHECK(doc.ToggleKey());
  CHECK((doc.selected()->keys == std::vector<int>{10, 25, 40}));
  CHECK(doc.UndoLabel() == "Add key");
  CHECK(doc.ToggleKey());                            // a second press on a key removes it
  CHECK((doc.selected()->keys == std::vector<int>{10, 40}));
  CHECK(doc.UndoLabel() == "Remove key");

  int frame = -1;
  doc.SetPlayhead(25);
  CHECK(doc.NextKey(&frame) && frame == 40);
  CHECK(doc.PrevKey(&frame) && frame == 10);
  doc.SetPlayhead(40);
  CHECK(!doc.NextKey(&frame));
  CHECK(doc.PrevKey(&frame) && frame == 10);

  // With nothing selected, the keys of everything in the shot count: 0, 10, 40, 60.
  doc.Select(0);
  doc.SetPlayhead(40);
  CHECK(doc.NextKey(&frame) && frame == 60);
  doc.SetPlayhead(5);
  CHECK(doc.PrevKey(&frame) && frame == 0);
  CHECK(!doc.ToggleKey());                           // a key needs something to belong to
}

void TestShotEdits() {
  Document doc(TwoShots());
  doc.SetPlayhead(90);
  doc.EditShot("Change shot length")->length = 30;
  doc.SetPlayhead(doc.playhead());
  CHECK(doc.playhead() == 29);
  CHECK(doc.Undo() && doc.shot().length == 100);
}

void TestViewCamera() {
  // The monitor looks through the camera that was asked for, as long as it is a camera of
  // this shot and it is not hidden; otherwise through the first camera that is not hidden.
  Shot shot = TwoShots().shots[0];
  Item second;
  second.id = 9;
  second.kind = ItemKind::Camera;
  second.name = "B cam";
  shot.items.push_back(second);

  const Item* view = ViewCamera(shot, 9);
  CHECK(view && view->id == 9);
  view = ViewCamera(shot, 0);
  CHECK(view && view->id == 3);                     // nothing asked for: the first camera
  view = ViewCamera(shot, 2);
  CHECK(view && view->id == 3);                     // an actor is not something to look through
  view = ViewCamera(shot, 12345);
  CHECK(view && view->id == 3);                     // a camera that is not in this shot

  shot.items[2].hidden = true;                      // B cam
  view = ViewCamera(shot, 9);
  CHECK(view && view->id == 3);                     // a hidden camera is not looked through
  shot.items[1].hidden = true;                      // A cam as well
  CHECK(ViewCamera(shot, 9) == nullptr);            // none left: the game's own camera
  CHECK(ViewCamera(TwoShots().shots[1], 0) == nullptr);
}

bool Close(double a, double b) { return a - b < 1e-4 && b - a < 1e-4; }

CameraView Seen(float x, float fov = 55.0f) {
  CameraView view;
  view.position[0] = x;
  view.fov = fov;
  return view;
}

void TestCameraKeysCarryTheirViews() {
  Document doc(TwoShots());                           // the camera, id 3, comes with keys at 0 and 60
  doc.Select(3);
  CHECK(doc.selected()->views.size() == 2);           // every key of a camera has a view
  doc.SetPlayhead(30);
  CHECK(doc.KeyCamera(3, Seen(5.0f, 40.0f)));         // a new key, between the two
  CHECK(doc.selected()->keys == std::vector<int>({0, 30, 60}));
  CHECK(doc.selected()->views.size() == 3 && doc.selected()->views[1].position[0] == 5.0f &&
        doc.selected()->views[1].fov == 40.0f);
  CHECK(doc.UndoLabel() == "Add key");
  CHECK(doc.KeyCamera(3, Seen(7.0f)));                // on a key: the key is seen anew
  CHECK(doc.selected()->keys.size() == 3 && doc.selected()->views[1].position[0] == 7.0f);
  CHECK(doc.UndoLabel() == "Update key");
  CHECK(!doc.KeyCamera(2, Seen(1.0f)));               // an actor has no view to key
  CHECK(!doc.KeyCamera(999, Seen(1.0f)));

  const CameraView* at = doc.KeyView(3, 30);
  CHECK(at && at->position[0] == 7.0f);
  CHECK(doc.KeyView(3, 31) == nullptr && doc.KeyView(2, 10) == nullptr);

  CHECK(doc.Undo() && doc.selected()->views[1].position[0] == 5.0f);
  CHECK(doc.Undo() && doc.selected()->keys.size() == 2 && doc.selected()->views.size() == 2);
  CHECK(doc.Redo() && doc.Redo() && doc.selected()->views[1].position[0] == 7.0f);

  // Taking a key away takes its view with it, and the others keep theirs.
  doc.SetPlayhead(60);
  CHECK(doc.KeyCamera(3, Seen(9.0f)));
  doc.SetPlayhead(30);
  CHECK(doc.ToggleKey());
  CHECK(doc.selected()->keys == std::vector<int>({0, 60}));
  CHECK(doc.selected()->views.size() == 2 && doc.selected()->views[1].position[0] == 9.0f);
  CHECK(doc.RemoveKey(3, 60) && doc.selected()->keys == std::vector<int>({0}) && doc.selected()->views.size() == 1);
  CHECK(!doc.RemoveKey(3, 60) && !doc.RemoveKey(999, 0));

  // A key toggled on without a view still has one, so the two lists never part.
  doc.SetPlayhead(45);
  CHECK(doc.ToggleKey() && doc.selected()->keys.size() == 2 && doc.selected()->views.size() == 2);
}

void TestSameView() {
  CameraView a = Seen(1.0f, 50.0f);
  CameraView b = a;
  CHECK(SameView(a, b));
  b.position[2] += 0.0001f;                           // a tenth of a millimetre: the same view
  CHECK(SameView(a, b));
  b.position[2] += 0.01f;
  CHECK(!SameView(a, b));
  b = a;
  b.yaw += 0.01f;
  CHECK(!SameView(a, b));
  b = a;
  b.fov += 0.5f;
  CHECK(!SameView(a, b));
}

void TestMovingAKey() {
  Document doc(TwoShots());
  doc.Select(3);
  doc.SetPlayhead(0);
  doc.KeyCamera(3, Seen(1.0f));
  doc.SetPlayhead(60);
  doc.KeyCamera(3, Seen(2.0f));
  doc.EndGesture();
  const size_t steps_before = 2;                      // the two keys above

  CHECK(doc.MoveKey(3, 60, 20, "drag"));
  CHECK(doc.MoveKey(3, 20, 25, "drag"));              // the same drag: one step to undo
  CHECK(doc.selected()->keys == std::vector<int>({0, 25}) && doc.selected()->views[1].position[0] == 2.0f);
  CHECK(!doc.MoveKey(3, 25, 0, "drag"));              // onto another key: it stays where it is
  CHECK(!doc.MoveKey(3, 77, 10, "drag"));             // there is no key at 77
  doc.EndGesture();

  CHECK(doc.MoveKey(3, 0, 40, {}));                   // past the other key: the order is kept
  CHECK(doc.selected()->keys == std::vector<int>({25, 40}));
  CHECK(doc.selected()->views[0].position[0] == 2.0f && doc.selected()->views[1].position[0] == 1.0f);
  CHECK(doc.MoveKey(3, 40, 5000, {}));                // never past the end of the shot
  CHECK(doc.selected()->keys == std::vector<int>({25, 99}));
  CHECK(doc.MoveKey(3, 25, -40, {}));                 // nor before its start
  CHECK(doc.selected()->keys == std::vector<int>({0, 99}));

  CHECK(doc.Undo() && doc.Undo() && doc.Undo());
  CHECK(doc.selected()->keys == std::vector<int>({0, 25}));
  CHECK(doc.Undo());                                  // the whole drag
  CHECK(doc.selected()->keys == std::vector<int>({0, 60}));
  size_t left = 0;
  while (doc.Undo()) ++left;
  CHECK(left == steps_before);
}

void TestMovingAKeyOfSomethingElse() {
  Document doc(TwoShots());                           // the actor, id 2, has keys at 10 and 40
  CHECK(doc.MoveKey(2, 10, 11, {}));                  // anything with keys can be retimed
  doc.Select(2);
  CHECK(doc.selected()->keys == std::vector<int>({11, 40}) && doc.selected()->views.empty());
}

void TestTransport() {
  Document doc(TwoShots());                           // 24 frames a second, 100 frames
  CHECK(!doc.playing() && Close(doc.time(), 0.0));
  doc.Advance(1.0f);
  CHECK(doc.playhead() == 0);                         // a film that is not playing does not move
  doc.Play();
  CHECK(doc.playing());
  doc.Advance(0.5f);                                  // twelve frames
  CHECK(doc.playhead() == 12 && Close(doc.time(), 12.0));
  doc.Advance(1.0f / 48.0f);                          // half a frame: the playhead waits, the time does not
  CHECK(doc.playhead() == 12 && Close(doc.time(), 12.5));
  doc.Advance(1.0f / 48.0f);
  CHECK(doc.playhead() == 13 && Close(doc.time(), 13.0));
  doc.SetPlayhead(50);                                // a new place starts on the frame
  CHECK(doc.playing() && Close(doc.time(), 50.0));
  doc.Advance(60.0f);                                 // runs to the last frame and stops there
  CHECK(doc.playhead() == 99 && !doc.playing() && Close(doc.time(), 99.0));
  doc.Play();                                         // from the end: it starts over
  CHECK(doc.playing() && doc.playhead() == 0);
  doc.Stop();
  doc.Advance(1.0f);
  CHECK(!doc.playing() && doc.playhead() == 0);
  doc.Play();
  doc.Advance(-5.0f);                                 // time does not run backwards
  doc.Advance(0.0f);
  CHECK(doc.playhead() == 0);
  CHECK(!doc.dirty() && !doc.CanUndo());              // playing is not an edit
}

void TestPlaybackSpeed() {
  // host_timescale: the film's clock runs at the speed, and so does all it carries.
  Document doc(TwoShots());                           // 24 frames a second
  CHECK(Close(doc.speed(), 1.0));
  doc.SetSpeed(0.25f);
  CHECK(Close(doc.speed(), 0.25));
  doc.Play();
  doc.Advance(1.0f);                                  // a second of the clock: a quarter of one of the film
  CHECK(Close(doc.time(), 6.0));
  doc.SetSpeed(2.0f);
  doc.Advance(0.5f);
  CHECK(Close(doc.time(), 30.0));
  doc.SetSpeed(0.0f);                                 // never stands still by it: that is freezing
  CHECK(doc.speed() >= Document::kSlowest - 1e-6f);
  doc.SetSpeed(100.0f);
  CHECK(Close(doc.speed(), Document::kFastest));
  doc.SetSpeed(std::numeric_limits<float>::quiet_NaN());
  CHECK(Close(doc.speed(), Document::kFastest));      // not a number: nothing changes
  CHECK(!doc.dirty() && !doc.CanUndo());              // not an edit
}

void TestLookingThroughTheCamera() {
  Document doc(TwoShots());
  CHECK(!doc.looking_through());                      // the director's own camera, by default
  doc.SetLookingThrough(true);
  CHECK(doc.looking_through());
  CHECK(!doc.dirty() && !doc.CanUndo());              // a way of looking, not an edit
}

void TestAKeyPastTheEndIsOneStep() {
  // The shot made longer for a key, and the key, undo together.
  Document doc(TwoShots());                           // 100 frames; the camera, id 3, has keys at 0 and 60
  doc.EditShot("Add key", "flight-key")->length = 151;
  doc.SetPlayhead(150);
  CHECK(doc.KeyCamera(3, Seen(5), "flight-key"));
  doc.EndGesture();
  CHECK(doc.UndoLabel() == "Add key");
  CHECK(doc.Undo());
  CHECK(doc.shot().length == 100 && !doc.CanUndo());
  doc.Select(3);
  CHECK(doc.selected()->keys == std::vector<int>({0, 60}));
}

void TestPlayingAStretch() {
  Document doc(TwoShots());                           // 24 frames a second, 100 frames
  doc.PlayRange(12, 36);
  CHECK(doc.playing() && doc.playhead() == 12);
  doc.Advance(0.5f);                                  // twelve frames
  CHECK(doc.playing() && doc.playhead() == 24);
  doc.Advance(5.0f);                                  // past the end of the stretch: stops on it
  CHECK(!doc.playing() && doc.playhead() == 36 && Close(doc.time(), 36.0));
  doc.Play();                                         // plain play goes on to the end of the shot
  doc.Advance(1.0f);
  CHECK(doc.playing() && doc.playhead() == 60);
  doc.PlayRange(80, 500);                             // a stretch past the shot ends with the shot
  doc.Advance(5.0f);
  CHECK(!doc.playing() && doc.playhead() == 99);
  doc.PlayRange(30, 50);
  doc.SetPlayhead(70);                                // moved past its end while it plays: the stretch is off
  doc.Advance(0.5f);
  CHECK(doc.playing() && doc.playhead() == 82);
  CHECK(!doc.dirty() && !doc.CanUndo());              // playing is not an edit
}

void TestTheCinematicCamera() {
  // A camera with a path to play, three keys or more, that is not hidden: the selection
  // first, then the camera the picture is seen through, then the first in the shot.
  Shot shot = TwoShots().shots[0];
  shot.items[1].keys = {0, 30, 60};                   // A cam, id 3
  Item second;
  second.id = 9;
  second.kind = ItemKind::Camera;
  second.name = "B cam";
  second.keys = {10, 20, 30};
  shot.items.push_back(second);
  const Item* camera = CinematicCamera(shot, 9);
  CHECK(camera && camera->id == 9);
  camera = CinematicCamera(shot, 2);                  // an actor selected: the camera seen through
  CHECK(camera && camera->id == 3);
  shot.items[1].keys = {0, 60};                       // A cam has two keys: not enough to play
  camera = CinematicCamera(shot, 3);
  CHECK(camera && camera->id == 9);
  shot.items[2].hidden = true;
  CHECK(CinematicCamera(shot, 9) == nullptr);         // and B cam is hidden: none
  CHECK(CinematicCamera(TwoShots().shots[1], 0) == nullptr);
}

void TestPlayingTheCinematic() {
  Document doc(TwoShots());                           // A cam, id 3, has keys at 0 and 60
  CHECK(!doc.PlayCinematic() && !doc.playing());      // two keys: nothing to play yet
  doc.SetPlayhead(30);
  CHECK(doc.KeyCamera(3, Seen(2)));                   // a third
  doc.Select(2);                                      // the actor
  doc.SetPlayhead(80);
  doc.MarkSaved();
  CHECK(doc.PlayCinematic());
  // A cam is looked through, from its first key, and the film stops on its last.
  CHECK(doc.selected_id() == 3 && doc.playing() && doc.playhead() == 0);
  doc.Advance(10.0f);
  CHECK(!doc.playing() && doc.playhead() == 60);
  CHECK(!doc.dirty() && doc.UndoLabel() == "Add key");   // playing is not an edit
  Document none(TwoShots());
  none.SelectShot(1);                                 // a shot without cameras
  none.SetPlayhead(7);
  CHECK(!none.PlayCinematic());
  CHECK(!none.playing() && none.playhead() == 7);     // nothing changed
}

// The pause key (N) and the timeline's Play/Pause button: the film plays and pauses, and goes on
// from where it was paused. A plain play is not a cinematic: the director's own camera stays where
// it is (Document::cinematic).
void TestPausingAndPlayingAgain() {
  Document doc(TwoShots());                           // 24 frames a second, 100 frames
  doc.SetPlayhead(20);
  doc.TogglePlay();                                   // stopped: it plays from the playhead
  CHECK(doc.playing() && doc.playhead() == 20 && !doc.cinematic());
  doc.Advance(0.5f);
  doc.TogglePlay();                                   // playing: it pauses where it is
  CHECK(!doc.playing() && doc.playhead() == 32);
  doc.Advance(1.0f);
  CHECK(doc.playhead() == 32);                        // a paused film does not move
  doc.TogglePlay();                                   // and goes on from there
  CHECK(doc.playing() && doc.playhead() == 32);
  doc.Advance(0.5f);
  CHECK(doc.playhead() == 44);
  doc.Advance(60.0f);                                 // on to the end, where it stops
  CHECK(!doc.playing() && doc.playhead() == 99);
  doc.TogglePlay();                                   // from the end: it starts over, as Play does
  CHECK(doc.playing() && doc.playhead() == 0);
  CHECK(!doc.dirty() && !doc.CanUndo());              // not an edit
}

// A cinematic paused with N goes on as the cinematic: its camera still flies the path and it still
// stops on the last key. Stopped (F4, Stop, a step of the playhead) or over, it is no cinematic any more.
void TestPausingTheCinematic() {
  Document doc(TwoShots());                           // A cam, id 3, has keys at 0 and 60
  doc.SetPlayhead(30);
  CHECK(doc.KeyCamera(3, Seen(2)));                   // a third
  CHECK(!doc.cinematic());
  CHECK(doc.PlayCinematic() && doc.cinematic());
  doc.Advance(0.5f);                                  // twelve frames
  doc.TogglePlay();
  CHECK(!doc.playing() && doc.cinematic() && doc.playhead() == 12);   // paused: still the cinematic
  doc.TogglePlay();
  CHECK(doc.playing() && doc.cinematic() && doc.playhead() == 12);
  doc.Advance(10.0f);
  CHECK(!doc.playing() && doc.playhead() == 60 && !doc.cinematic());   // over on its last key
  CHECK(doc.PlayCinematic());
  doc.Stop();
  CHECK(!doc.playing() && !doc.cinematic());          // stopped: over
  doc.TogglePlay();                                   // a play after that is a plain one
  CHECK(doc.playing() && !doc.cinematic());
  doc.Advance(10.0f);
  CHECK(doc.playhead() > 60);                         // and runs on past the last key
  CHECK(doc.PlayCinematic());
  doc.TogglePlay();
  doc.Play();                                         // Play, not N: a plain play from the playhead
  CHECK(doc.playing() && !doc.cinematic());
}

void TestGameFilm() {
  const Film film = GameFilm();
  CHECK(film.fps == 60 && film.shots.size() == 1);
  const Shot& shot = film.shots[0];
  CHECK(shot.length == 600);                          // ten seconds to start with
  CHECK(shot.items.size() == 1 && shot.items[0].kind == ItemKind::Camera);
  CHECK(shot.items[0].keys.empty() && shot.items[0].views.empty() && shot.items[0].id != 0);
  Document doc(film);
  CHECK(ViewCamera(doc.shot(), 0) != nullptr);
}

// Each document is told apart from the one it replaces, even when it takes its place in the
// same object (a new film, or a film opened from a file): what a host keeps for the items of one
// film (the soldiers of its actors) is not taken for another film's items with the same ids.
void TestADocumentIsToldApartFromTheOneItReplaces() {
  Document doc(GameFilm());
  const uint64_t first = doc.serial();
  doc.AddItem(ItemKind::Actor, "Actor 1");
  CHECK(doc.serial() == first);        // edits keep it
  doc.Undo();
  CHECK(doc.serial() == first);
  doc = Document(GameFilm());
  CHECK(doc.serial() != first);
  const Document other(GameFilm());
  CHECK(other.serial() != doc.serial());
  CHECK(first != 0 && doc.serial() != 0);
}

// The time set between frames, as an exporter steps the film: the playhead is the frame it is in.
void TestSettingTheTime() {
  Document doc(GameFilm());
  doc.SetTime(12.5);
  CHECK(doc.time() == 12.5);
  CHECK(doc.playhead() == 12);
  doc.SetTime(-4.0);
  CHECK(doc.time() == 0.0 && doc.playhead() == 0);
  doc.SetTime(1e9);
  CHECK(doc.playhead() == doc.shot().length - 1);
  CHECK(doc.time() <= static_cast<double>(doc.shot().length - 1));
}

// A camera with keys at 0, 30, 60 and 80, seen from x = 1, 2, 3 and 4.
Document FourKeys() {
  Document doc(TwoShots());                           // the shot is 100 frames long
  doc.Select(3);
  const int frames[] = {0, 30, 60, 80};
  for (int i = 0; i < 4; ++i) {
    doc.SetPlayhead(frames[i]);
    doc.KeyCamera(3, Seen(static_cast<float>(i + 1)));
  }
  doc.EndGesture();
  doc.SetPlayhead(0);
  return doc;
}

void TestAKeyKeepsItsEase() {
  Document doc(TwoShots());                           // the camera, id 3, has keys at 0 and 60
  doc.Select(3);
  CHECK(doc.selected()->views[0].ease == KeyEase::Smooth && doc.selected()->views[1].ease == KeyEase::Smooth);
  CHECK(doc.SetKeyEase(3, {60}, KeyEase::Ease));
  CHECK(doc.selected()->views[1].ease == KeyEase::Ease && doc.selected()->views[0].ease == KeyEase::Smooth);
  CHECK(doc.UndoLabel() == "Ease key");
  CHECK(!doc.SetKeyEase(3, {60}, KeyEase::Ease));     // it is that already: nothing to undo
  CHECK(!doc.SetKeyEase(3, {61}, KeyEase::Hold));     // there is no key at 61
  CHECK(!doc.SetKeyEase(2, {10}, KeyEase::Hold));     // an actor's keys are not flown
  CHECK(!doc.SetKeyEase(999, {0}, KeyEase::Hold));
  CHECK(doc.UndoLabel() == "Ease key");

  doc.SetPlayhead(60);
  CHECK(doc.KeyCamera(3, Seen(7.0f)));                // seen anew, the key keeps its ease
  CHECK(doc.selected()->views[1].position[0] == 7.0f && doc.selected()->views[1].ease == KeyEase::Ease);
  CHECK(doc.MoveKey(3, 60, 20, {}));                  // and takes it along when it is moved
  CHECK(doc.selected()->keys == std::vector<int>({0, 20}) && doc.selected()->views[1].ease == KeyEase::Ease);

  CHECK(doc.SetKeyEase(3, {0, 20, 55}, KeyEase::Linear));   // several keys: one step, frames without a key skipped
  CHECK(doc.selected()->views[0].ease == KeyEase::Linear && doc.selected()->views[1].ease == KeyEase::Linear);
  CHECK(doc.UndoLabel() == "Ease keys");
  CHECK(doc.Undo());
  CHECK(doc.selected()->views[0].ease == KeyEase::Smooth && doc.selected()->views[1].ease == KeyEase::Ease);

  // Dragging through the choices is one step to undo.
  CHECK(doc.SetKeyEase(3, {0}, KeyEase::Hold, "ease"));
  CHECK(doc.SetKeyEase(3, {0}, KeyEase::EaseOut, "ease"));
  doc.EndGesture();
  CHECK(doc.Undo() && doc.selected()->views[0].ease == KeyEase::Smooth);
}

void TestMovingSeveralKeysTogether() {
  Document doc = FourKeys();
  CHECK(doc.MoveKeys(3, {30, 60}, 5, "drag") == 5);
  CHECK(doc.selected()->keys == std::vector<int>({0, 35, 65, 80}));
  CHECK(doc.selected()->views[1].position[0] == 2.0f && doc.selected()->views[2].position[0] == 3.0f);
  CHECK(doc.MoveKeys(3, {35, 65}, 10, "drag") == 10);       // the same drag goes on
  CHECK(doc.selected()->keys == std::vector<int>({0, 45, 75, 80}));
  CHECK(doc.MoveKeys(3, {45, 75}, 5, "drag") == 0);         // 80 is another key's frame: nothing moves
  CHECK(doc.selected()->keys == std::vector<int>({0, 45, 75, 80}));
  CHECK(doc.MoveKeys(3, {45, 75}, 10, "drag") == 10);       // past it: the keys keep their own views
  CHECK(doc.selected()->keys == std::vector<int>({0, 55, 80, 85}));
  CHECK(doc.selected()->views[1].position[0] == 2.0f && doc.selected()->views[2].position[0] == 4.0f &&
        doc.selected()->views[3].position[0] == 3.0f);
  doc.EndGesture();
  CHECK(doc.Undo());                                        // the whole drag is one step
  CHECK(doc.selected()->keys == std::vector<int>({0, 30, 60, 80}));
  CHECK(doc.selected()->views[2].position[0] == 3.0f);
  CHECK(doc.Redo());

  CHECK(doc.MoveKeys(3, {55, 85}, 500, {}) == 14);          // together, as far as the shot goes: 85 ends on 99
  CHECK(doc.selected()->keys == std::vector<int>({0, 69, 80, 99}));
  CHECK(doc.MoveKeys(3, {69, 80}, -500, {}) == 0);          // 69 back by 69 would land on the key at 0
  CHECK(doc.MoveKeys(3, {0, 69}, -30, {}) == 0);            // the first is at the start already
  CHECK(doc.MoveKeys(3, {0, 69, 80, 99}, -30, {}) == 0);
  CHECK(doc.MoveKeys(3, {70, 71}, 3, {}) == 0);             // no keys there
  CHECK(doc.MoveKeys(3, {}, 3, {}) == 0);
  CHECK(doc.MoveKeys(3, {69}, 0, {}) == 0);
  CHECK(doc.MoveKeys(999, {0}, 3, {}) == 0);
  CHECK(doc.selected()->keys == std::vector<int>({0, 69, 80, 99}));
  CHECK(doc.MoveKeys(2, {10, 40}, 2, {}) == 2);             // an actor's keys move the same way
  doc.Select(2);
  CHECK(doc.selected()->keys == std::vector<int>({12, 42}) && doc.selected()->views.empty());
}

void TestRemovingSeveralKeys() {
  Document doc = FourKeys();
  CHECK(doc.RemoveKeys(3, {30, 80, 81}) == 2);              // 81 has no key
  CHECK(doc.selected()->keys == std::vector<int>({0, 60}));
  CHECK(doc.selected()->views.size() == 2 && doc.selected()->views[0].position[0] == 1.0f &&
        doc.selected()->views[1].position[0] == 3.0f);
  CHECK(doc.UndoLabel() == "Remove keys");
  CHECK(doc.Undo() && doc.selected()->keys.size() == 4 && doc.selected()->views[3].position[0] == 4.0f);
  CHECK(doc.RemoveKeys(3, {5, 6}) == 0);                    // nothing there: no step either
  CHECK(doc.UndoLabel() != "Remove keys");
  CHECK(doc.RemoveKeys(3, {60}) == 1 && doc.UndoLabel() == "Remove key");
  CHECK(doc.RemoveKeys(999, {0}) == 0);
}

// A step given up while it is being made (Esc while a new actor is still being placed) leaves no
// trace: the film as it was before it, the selection too, and nothing of it to redo.
void TestAStepGivenUpLeavesNoTrace() {
  Document doc(TwoShots());
  doc.Select(3);
  doc.EditSelected("Change focal length")->focal_mm = 50.0f;
  const size_t items = doc.shot().items.size();
  const int id = doc.AddItem(ItemKind::Actor, "Actor 9", "place-actor");
  for (int i = 0; i < 4; ++i) doc.EditItem(id, "Place actor", "place-actor")->position[0] = static_cast<float>(i);
  CHECK(doc.shot().items.size() == items + 1 && doc.selected_id() == id);
  CHECK(doc.AbandonGesture("place-actor"));
  CHECK(doc.shot().items.size() == items && doc.selected_id() == 3);
  CHECK(!doc.CanRedo());
  CHECK(doc.UndoLabel() == "Change focal length");           // the step before it is the next to undo
  CHECK(doc.Undo() && doc.selected()->focal_mm != 50.0f);
  // Only the gesture under way is given up: not one that has ended, nor one of another name.
  doc.AddItem(ItemKind::Actor, "Actor 9", "place-actor");
  CHECK(!doc.AbandonGesture("drag-key"));
  doc.EndGesture();
  CHECK(!doc.AbandonGesture("place-actor"));
  CHECK(doc.shot().items.size() == items + 1);
  CHECK(!doc.AbandonGesture(""));
}

// A step given up gives back what there was to redo before it (2026-12-09 review: a vehicle let go
// inside another, or a turn given up with Esc, left Ctrl+Y with "Nothing to redo").
void TestAStepGivenUpKeepsTheRedo() {
  Document doc(TwoShots());
  doc.Select(3);
  doc.EditSelected("Change focal length")->focal_mm = 50.0f;
  CHECK(doc.Undo() && doc.CanRedo() && doc.RedoLabel() == "Change focal length");
  // A drag in the picture (item 2 stands in for a vehicle): its first edit opens the step, and that
  // ends what there was to redo.
  for (int i = 0; i < 3; ++i) doc.EditItem(2, "Move vehicle", "drag-vehicle")->position[0] = static_cast<float>(i + 1);
  CHECK(!doc.CanRedo());
  CHECK(doc.AbandonGesture("drag-vehicle"));
  CHECK(doc.CanRedo() && doc.RedoLabel() == "Change focal length");
  CHECK(doc.UndoLabel() != "Move vehicle");
  CHECK(doc.Redo() && doc.selected()->focal_mm == 50.0f);
  CHECK(!doc.CanRedo());

  // A gesture split by another edit: that edit ended the redo for good, and giving up the gesture's
  // newest step gives back only what that step found (nothing).
  CHECK(doc.Undo() && doc.CanRedo());
  doc.EditItem(2, "Turn vehicle", "turn-vehicle")->heading = 10.0f;
  doc.EditSelected("Change focal length")->focal_mm = 35.0f;
  doc.EditItem(2, "Turn vehicle", "turn-vehicle")->heading = 20.0f;
  CHECK(doc.AbandonGesture("turn-vehicle"));
  CHECK(!doc.CanRedo());
  CHECK(doc.selected()->focal_mm == 35.0f && doc.UndoLabel() == "Change focal length");

  // A gesture that ended keeps nothing to give back: abandoning it later is refused, and the redo it
  // ended stays ended.
  CHECK(doc.Undo() && doc.Undo() && doc.CanRedo());
  doc.EditItem(2, "Move vehicle", "drag-vehicle")->position[0] = 9.0f;
  doc.EndGesture();
  CHECK(!doc.AbandonGesture("drag-vehicle") && !doc.CanRedo());
}

// An undo in the middle of a gesture ends its step, but the gesture goes on being written (a vehicle
// turned with R is turned every frame, one dragged is moved every frame) and opens a step again: what
// there is to redo then is the gesture's own step, and giving the gesture up must not give that back
// (2026-12-09 review: Ctrl+Z, then Esc, left Ctrl+Y to turn the vehicle as the turn given up had, or
// to put a tank back inside the helicopter it was let go in).
void TestAGestureCutByAnUndoGivesNoneOfItBack() {
  Document doc(TwoShots());
  const auto vehicle = [&doc]() -> const Item& { return doc.shot().items[0]; };   // item 2
  const float heading = vehicle().heading;
  doc.Select(3);
  doc.EditSelected("Change focal length")->focal_mm = 50.0f;
  CHECK(doc.Undo() && doc.RedoLabel() == "Change focal length");
  doc.EditItem(2, "Turn vehicle", "turn-vehicle")->heading = 10.0f;
  CHECK(doc.Undo() && doc.RedoLabel() == "Turn vehicle");               // Ctrl+Z while it turns
  doc.EditItem(2, "Turn vehicle", "turn-vehicle")->heading = 20.0f;   // the next frame turns it again
  CHECK(!doc.CanRedo() && vehicle().heading == 20.0f);
  CHECK(doc.AbandonGesture("turn-vehicle"));                         // Esc
  CHECK(vehicle().heading == heading);
  CHECK(!doc.CanRedo() && doc.RedoLabel() != "Turn vehicle");
  CHECK(!doc.Redo() && vehicle().heading == heading);

  // More undone than the gesture's step, and some of it redone, before the drag goes on: the drag's
  // step is still not given back.
  const float x = vehicle().position[0];
  doc.EditSelected("Change focal length")->focal_mm = 35.0f;
  doc.EditItem(2, "Move vehicle", "drag-vehicle")->position[0] = 5.0f;
  CHECK(doc.Undo() && doc.Undo() && doc.Redo() && doc.RedoLabel() == "Move vehicle");
  doc.EditItem(2, "Move vehicle", "drag-vehicle")->position[0] = 6.0f;
  CHECK(doc.AbandonGesture("drag-vehicle"));                         // let go inside another vehicle
  CHECK(vehicle().position[0] == x && doc.selected()->focal_mm == 35.0f);
  CHECK(!doc.CanRedo() && doc.RedoLabel() != "Move vehicle");

  // The cut is the gesture's that was cut only: once the UI has ended it, a new drag gives back what
  // there was to redo, and so does a gesture of another name.
  doc.EditItem(2, "Move vehicle", "drag-vehicle")->position[0] = 7.0f;
  CHECK(doc.Undo());
  doc.EndGesture();
  CHECK(doc.Undo() && doc.RedoLabel() == "Change focal length");
  doc.EditItem(2, "Move vehicle", "drag-vehicle")->position[0] = 8.0f;
  CHECK(!doc.CanRedo());
  CHECK(doc.AbandonGesture("drag-vehicle"));
  CHECK(doc.CanRedo() && doc.RedoLabel() == "Change focal length");
  doc.EditItem(2, "Turn vehicle", "turn-vehicle")->heading = 30.0f;
  CHECK(doc.Undo() && doc.RedoLabel() == "Turn vehicle");
  doc.EditItem(2, "Move vehicle", "drag-vehicle")->position[0] = 9.0f;
  CHECK(doc.AbandonGesture("drag-vehicle"));
  CHECK(doc.CanRedo() && doc.RedoLabel() == "Turn vehicle");
}

// The UI giving a cut gesture up ends the cut, even when there was nothing left of it to give up
// (2026-12-09 review: an R turn cut by Ctrl+Z and given up with Esc while flying, or a vehicle being
// placed that an undo took away; a later turn or placing given up then lost the redo).
void TestAGestureGivenUpAfterItsCutStartsAfresh() {
  Document doc(TwoShots());
  doc.Select(3);
  doc.EditSelected("Change focal length")->focal_mm = 50.0f;
  doc.EditItem(2, "Turn vehicle", "turn-vehicle")->heading = 10.0f;
  CHECK(doc.Undo() && doc.RedoLabel() == "Turn vehicle");             // Ctrl+Z while it turns
  CHECK(!doc.AbandonGesture("turn-vehicle"));                       // Esc: nothing of it left to give up
  CHECK(doc.Undo() && doc.RedoLabel() == "Change focal length");
  // A new turn, later, given up: what there was to redo when it began comes back.
  doc.EditItem(2, "Turn vehicle", "turn-vehicle")->heading = 40.0f;
  CHECK(!doc.CanRedo());
  CHECK(doc.AbandonGesture("turn-vehicle"));
  CHECK(doc.CanRedo() && doc.RedoLabel() == "Change focal length");
  // Giving up another gesture than the one cut leaves the cut as it was.
  doc.EditItem(2, "Move vehicle", "drag-vehicle")->position[0] = 3.0f;
  CHECK(doc.Undo() && doc.RedoLabel() == "Move vehicle");
  CHECK(!doc.AbandonGesture("turn-vehicle"));
  doc.EditItem(2, "Move vehicle", "drag-vehicle")->position[0] = 4.0f;
  CHECK(doc.AbandonGesture("drag-vehicle"));
  CHECK(doc.RedoLabel() != "Move vehicle");
}

// A vehicle's drives (core/drive.h) are part of the film: a drive drawn, its points dragged in one
// gesture and the vehicle removed each undo and redo as one step, and the drives come back as they were.
void TestDrivesUndoAndRedo() {
  Document doc(TwoShots());
  const int tank = doc.AddItem(ItemKind::Vehicle, "M1 Abrams");
  CHECK(doc.shot().items.size() == 3);
  const auto drives = [&]() -> const std::vector<Drive>* {
    for (const Item& item : doc.shot().items) {
      if (item.id == tank) return &item.drives;
    }
    return nullptr;
  };
  Drive drive;
  drive.start = 12;
  drive.points = {{10.0f, 0.0f, 0.0f}, {20.0f, 0.0f, 5.0f}};
  doc.EditItem(tank, "Draw a drive", "draw-drive")->drives.push_back(drive);
  doc.EditItem(tank, "Draw a drive", "draw-drive")->drives[0].points.push_back({30.0f, 0.0f, 5.0f});
  doc.EndGesture();
  CHECK(drives() && drives()->size() == 1 && (*drives())[0].points.size() == 3);
  // A drag of a point, every frame of it: one step.
  for (int i = 0; i < 10; ++i) {
    doc.EditItem(tank, "Move a drive's point", "drag-drive-point")->drives[0].points[1][0] = 20.0f + static_cast<float>(i);
  }
  doc.EndGesture();
  CHECK(drives() && (*drives())[0].points[1][0] == 29.0f);
  CHECK(doc.Undo() && drives() && (*drives())[0].points[1][0] == 20.0f && (*drives())[0].points.size() == 3);
  CHECK(doc.Undo() && drives() && drives()->empty());
  CHECK(doc.Redo() && drives() && drives()->size() == 1 && (*drives())[0].start == 12);
  CHECK(doc.Redo() && drives() && (*drives())[0].points[1][0] == 29.0f);
  // The vehicle removed with its drives, and back with them.
  doc.Select(tank);
  CHECK(doc.RemoveSelected() && !drives());
  CHECK(doc.Undo() && drives() && drives()->size() == 1 && (*drives())[0].points[1][0] == 29.0f);
}

// An item added beside the selection (a new actor carried by the pointer: the camera in use stays
// the one selected) leaves its gesture under way, so the steps that place it are one with the add.
void TestAnItemAddedBesideTheSelection() {
  Document doc(TwoShots());
  doc.Select(3);
  const size_t items = doc.shot().items.size();
  const int id = doc.AddItem(ItemKind::Actor, "Actor 9", "place-actor", false);
  CHECK(doc.shot().items.size() == items + 1);
  CHECK(doc.selected_id() == 3);
  doc.EditItem(id, "Place actor", "place-actor")->position[0] = 2.0f;
  CHECK(doc.UndoLabel() == "Add actor");
  CHECK(doc.Undo() && !doc.CanUndo());
  CHECK(doc.shot().items.size() == items && doc.selected_id() == 3);
  CHECK(doc.Redo() && doc.selected_id() == 3 && doc.shot().items.size() == items + 1);
  // Added the usual way, it is the selection.
  const int usual = doc.AddItem(ItemKind::Actor, "Actor 10");
  CHECK(doc.selected_id() == usual);
}

void TestWorkspaceAutoLoop() {
  Document doc(TwoShots());  // 100 frames at 24 fps
  doc.SetLoopRange(20, 50);
  CHECK(doc.loop_in() == 20 && doc.loop_out() == 50);
  doc.SetPlayhead(40);
  doc.Play();
  // Advance 12 frames (0.5 s at 24 fps): 40 + 12 = 52 -> wraps past 50 to 22 (span 30).
  doc.Advance(0.5f);
  CHECK(doc.playing() && doc.playhead() == 22);
  // Advance another 30 frames (1.25 s): wraps cleanly right back to 22.
  doc.Advance(1.25f);
  CHECK(doc.playing() && doc.playhead() == 22);
  // Starting parked right on Out jumps to In immediately.
  doc.Stop();
  doc.SetPlayhead(50);
  doc.Play();
  CHECK(doc.playing() && doc.playhead() == 20);
  // Moving playhead past Out plays onward to the end of the shot and stops.
  doc.Stop();
  doc.SetPlayhead(60);
  doc.Play();
  doc.Advance(10.0f);
  CHECK(!doc.playing() && doc.playhead() == 99);
  // Clearing loop restores normal stop-at-end behavior.
  doc.ClearLoopRange();
  CHECK(doc.loop_in() == -1 && doc.loop_out() == -1);
  doc.SetPlayhead(40);
  doc.Play();
  doc.Advance(1.0f);
  CHECK(doc.playing() && doc.playhead() == 64);
}

}  // namespace

int main() {
  TestAnItemAddedBesideTheSelection();
  TestSettingTheTime();
  TestSample();
  TestSelectionAndPlayhead();
  TestEditUndoRedo();
  TestGesturesCoalesce();
  TestSavedState();
  TestShots();
  TestItems();
  TestKeys();
  TestShotEdits();
  TestViewCamera();
  TestCameraKeysCarryTheirViews();
  TestSameView();
  TestMovingAKey();
  TestMovingAKeyOfSomethingElse();
  TestTransport();
  TestPlaybackSpeed();
  TestLookingThroughTheCamera();
  TestAKeyPastTheEndIsOneStep();
  TestPlayingAStretch();
  TestTheCinematicCamera();
  TestPlayingTheCinematic();
  TestPausingAndPlayingAgain();
  TestPausingTheCinematic();
  TestGameFilm();
  TestADocumentIsToldApartFromTheOneItReplaces();
  TestAKeyKeepsItsEase();
  TestMovingSeveralKeysTogether();
  TestRemovingSeveralKeys();
  TestAStepGivenUpLeavesNoTrace();
  TestAStepGivenUpKeepsTheRedo();
  TestAGestureCutByAnUndoGivesNoneOfItBack();
  TestAGestureGivenUpAfterItsCutStartsAfresh();
  TestDrivesUndoAndRedo();
  TestWorkspaceAutoLoop();
  return test::Finish("film_tests");
}
