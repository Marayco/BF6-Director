#pragma once

// The weapons the director offers an actor, from the paths of the game's own records of them
// ("Common/Hardware/Weapons/MG/M250/M250_Ability" is the M250 machine gun). In this game a weapon a
// soldier carries is one of his "abilities" (plugin/weapons.h), and every one the game has loaded
// is listed with its path; the folder after "Weapons" says what kind of weapon it is.
//
// And when the keeper hands a weapon over: an actor's weapon is asked for again whenever his soldier
// is found with another (a soldier made anew comes with his kit's), but not for ever.

#include <cstdint>
#include <string>
#include <vector>

namespace bf6d {

enum class WeaponGroup { AssaultRifles, Carbines, Smgs, MachineGuns, Marksman, Snipers, Shotguns, Pistols, Melee, Other };
inline constexpr int kWeaponGroups = 10;
const char* WeaponGroupTitle(WeaponGroup group);   // "Machine guns"
const char* WeaponGroupTab(WeaponGroup group);     // "MGs": short enough for a tab

struct WeaponName {
  WeaponGroup group = WeaponGroup::Other;
  std::string title;     // "M250"
  // What is fitted under its barrel ("M320HE"), or another build of it ("Suppressor"); empty for the
  // plain weapon.
  std::string variant;
};

// The weapon a record's path names. False for a path that is not a weapon a soldier holds (a gadget,
// a passive ability, a vehicle's gun).
bool ParseWeapon(const std::string& path, WeaponName* out);
// "M250" for the plain weapon, "HK433 + M320HE" for one with something fitted; a path that does not
// parse gives its last part.
std::string WeaponLabel(const std::string& path);
// The same record: paths are compared without regard to case (the game's own spell the folder
// "Weapons" and "weapons").
bool SameWeapon(const std::string& a, const std::string& b);

// The paths of `group` among `paths`, by title: the plain weapons, or with `variants` every build.
// A path listed twice is given once.
std::vector<std::string> WeaponsOf(const std::vector<std::string>& paths, WeaponGroup group, bool variants);

// The weapon `words` names, for a command: its path, or words of its title and variant apart at
// spaces or ':' ("m250", "hk433 m320he"), each found in its label without regard to case. Words that
// name a title exactly give that weapon, plain before fitted; else the shortest label that has them
// all. The index into `paths`; -1 for none.
int FindWeapon(const std::vector<std::string>& paths, const std::string& words);

// The keeper's memory of one soldier's weapon.
struct WeaponWant {
  std::string wish;       // what was asked for last
  int tries = 0;          // how often it was handed over without his being found with it
  double asked_at = -1;   // when it was handed over last, in seconds; negative: never
};
inline constexpr int kWeaponTries = 6;
inline constexpr double kWeaponRetrySeconds = 2.0;
// True when the next step towards `wish` is to be taken now (`now` in seconds): not once all is well
// (`settled`), not within kWeaponRetrySeconds of the last step, and after kWeaponTries steps without
// all being well not again until something else is wished for. An empty wish asks for nothing.
bool StepNow(WeaponWant* want, const std::string& wish, bool settled, double now);
// The same for a weapon that is only to be handed over: all is well once he is found with it (`held`:
// what he has of its kind, empty for none).
bool GiveNow(WeaponWant* want, const std::string& wish, const std::string& held, double now);

// What an actor is to hold (core/film.h Item::weapon): empty for what his kit gave him, kUnarmed
// for empty hands, else a weapon's path.
inline constexpr const char* kUnarmed = "none";
bool IsWeaponChoice(const std::string& choice);
std::string WeaponChoiceLabel(const std::string& choice);   // "Kit's own", "Unarmed", "M250"

// Which of his weapons a soldier holds, seen live 2026-12-14: his primary weapon; without one his
// pistol; without that his knife; with none of them his hands are empty. So a pistol is held once his
// primary weapon is taken from him, and a knife once the pistol is gone too.
enum class WeaponSlot { Primary, Secondary, Melee };
WeaponSlot SlotOfWeapon(const std::string& path);   // by its kind: a pistol Secondary, a knife Melee, all else Primary
struct WeaponStep {
  enum class What { Nothing, Give, Take };
  What what = What::Nothing;
  std::string path;
};
// The next thing to do so that he holds `wish` (a weapon's path or kUnarmed), carrying the weapons
// `carried`: hand it over when he has not got it, else take from him the first weapon he would hold
// before it. Nothing once he holds it, and for an empty wish.
WeaponStep NextWeaponStep(const std::string& wish, const std::vector<std::string>& carried);
// The next thing to do so that he carries the weapons `own` again (what he had before the director
// handed him anything): the first of them he lacks is handed back, then what he never had is taken.
WeaponStep NextKitStep(const std::vector<std::string>& own, const std::vector<std::string>& carried);

// The soldiers the director changed (changed) that nobody wishes anything for any more (wished):
// their actors were removed, undone or recast, and they get their kit's own back. In changed's order.
std::vector<uint64_t> ChangedAndUnwished(const std::vector<uint64_t>& changed, const std::vector<uint64_t>& wished);
}  // namespace bf6d
