#include "core/weapon_names.h"

#include "check.h"

using namespace bf6d;

namespace {

// Paths as the game lists them (read live 2026-12-14 in the Prologue): the folder is spelled
// "Weapons" and "weapons", and the underbarrel builds follow their weapon.
std::vector<std::string> Loaded() {
  return {"Common/Hardware/Weapons/AssaultRifle/HK433/HK433_Ability",
          "Common/Hardware/Weapons/AssaultRifle/HK433/HK433_UBL_M320HE_Ability",
          "Common/Hardware/Weapons/AssaultRifle/HK433/HK433_UBL_M26DB_Ability",
          "Common/Hardware/weapons/AssaultRifle/G3A4/G3A4_Ability",
          "Common/Hardware/weapons/Carbine/XM7/XM7_Ability",
          "Common/Hardware/Weapons/MG/M250/M250_Ability",
          "Common/Hardware/Weapons/MG/M240L/M240L_Ability",
          "Common/Hardware/Weapons/DMR/M39EMR/M39EMR_Ability",
          "Common/Hardware/Weapons/BoltAction/M2010ESR/M2010ESR_Ability",
          "Common/Hardware/weapons/shotgun/M1014/M1014_Ability",
          "Common/Hardware/weapons/SMG/P90/P90_Ability",
          "Test/TestData/Hardware/Weapons/SMG/MP7A2/MP7A2_Suppressor_Ability_SP",
          "Common/Hardware/Weapons/SMG/MP7A2/MP7A2_Ability",
          "Common/Hardware/Weapons/Secondary/M18/M18_Ability",
          "Common/Hardware/Weapons/Melee/CombatKnife/Ability_Melee_CombatKnife",
          "Common/Hardware/Gadgets/Misc/Defibrillator/Ability_Defibrillator_Equipped_SP",
          "DiceAI/SP/Kits/Shared/Ability_SP_AI_Common"};
}

void APathNamesItsWeaponAndItsKind() {
  WeaponName name;
  CHECK(ParseWeapon("Common/Hardware/Weapons/MG/M250/M250_Ability", &name));
  CHECK(name.group == WeaponGroup::MachineGuns);
  CHECK(name.title == "M250");
  CHECK(name.variant.empty());
  CHECK(ParseWeapon("Common/Hardware/weapons/shotgun/M1014/M1014_Ability", &name));   // as the game spells it
  CHECK(name.group == WeaponGroup::Shotguns);
  CHECK(name.title == "M1014");
  CHECK(ParseWeapon("Common/Hardware/Weapons/Secondary/M18/M18_Ability", &name));
  CHECK(name.group == WeaponGroup::Pistols);
  CHECK(ParseWeapon("Common/Hardware/Weapons/BoltAction/M2010ESR/M2010ESR_Ability", &name));
  CHECK(name.group == WeaponGroup::Snipers);
  CHECK(ParseWeapon("Common/Hardware/Weapons/DMR/M39EMR/M39EMR_Ability", &name));
  CHECK(name.group == WeaponGroup::Marksman);
  CHECK(ParseWeapon("Common/Hardware/weapons/Carbine/XM7/XM7_Ability", &name));
  CHECK(name.group == WeaponGroup::Carbines);
  CHECK(ParseWeapon("Common/Hardware/weapons/SMG/P90/P90_Ability", &name));
  CHECK(name.group == WeaponGroup::Smgs);
}

void WhatIsFittedIsItsVariant() {
  WeaponName name;
  CHECK(ParseWeapon("Common/Hardware/Weapons/AssaultRifle/HK433/HK433_UBL_M320HE_Ability", &name));
  CHECK(name.group == WeaponGroup::AssaultRifles);
  CHECK(name.title == "HK433");
  CHECK(name.variant == "M320HE");
  CHECK(ParseWeapon("Test/TestData/Hardware/Weapons/SMG/MP7A2/MP7A2_Suppressor_Ability_SP", &name));
  CHECK(name.title == "MP7A2");
  CHECK(name.variant == "Suppressor");
  CHECK(WeaponLabel("Common/Hardware/Weapons/AssaultRifle/HK433/HK433_UBL_M320HE_Ability") == "HK433 + M320HE");
  CHECK(WeaponLabel("Common/Hardware/Weapons/MG/M250/M250_Ability") == "M250");
}

void AKnifeIsNamedWithoutItsPrefix() {
  WeaponName name;
  CHECK(ParseWeapon("Common/Hardware/Weapons/Melee/CombatKnife/Ability_Melee_CombatKnife", &name));
  CHECK(name.group == WeaponGroup::Melee);
  CHECK(name.title == "CombatKnife");
}

void WhatIsNotAWeaponIsRefused() {
  WeaponName name;
  CHECK(!ParseWeapon("Common/Hardware/Gadgets/Misc/Defibrillator/Ability_Defibrillator_Equipped_SP", &name));
  CHECK(!ParseWeapon("DiceAI/SP/Kits/Shared/Ability_SP_AI_Common", &name));
  CHECK(!ParseWeapon("", &name));
  CHECK(!ParseWeapon("Common/Hardware/Weapons", &name));
  CHECK(!ParseWeapon("Common/Hardware/Weapons/MG", &name));
  CHECK(WeaponLabel("DiceAI/SP/Kits/Shared/Ability_SP_AI_Common") == "Ability_SP_AI_Common");
}

void PathsAreTheSameWhateverTheirCase() {
  CHECK(SameWeapon("Common/Hardware/Weapons/MG/M250/M250_Ability", "common/hardware/weapons/mg/m250/m250_ability"));
  CHECK(!SameWeapon("Common/Hardware/Weapons/MG/M250/M250_Ability", "Common/Hardware/Weapons/MG/M240L/M240L_Ability"));
  CHECK(!SameWeapon("", "Common/Hardware/Weapons/MG/M250/M250_Ability"));
  CHECK(SameWeapon("", ""));
}

void AGroupListsItsPlainWeaponsByTitle() {
  const auto loaded = Loaded();
  const auto rifles = WeaponsOf(loaded, WeaponGroup::AssaultRifles, false);
  CHECK(rifles.size() == 2);
  CHECK(rifles.size() == 2 && WeaponLabel(rifles[0]) == "G3A4");
  CHECK(rifles.size() == 2 && WeaponLabel(rifles[1]) == "HK433");
  const auto all = WeaponsOf(loaded, WeaponGroup::AssaultRifles, true);
  CHECK(all.size() == 4);
  CHECK(all.size() == 4 && WeaponLabel(all[1]) == "HK433");            // the plain one before its builds
  const auto smgs = WeaponsOf(loaded, WeaponGroup::Smgs, false);
  CHECK(smgs.size() == 2);                                            // the suppressed MP7 is a build
  auto twice = loaded;
  twice.push_back("common/hardware/weapons/mg/m250/m250_ability");
  CHECK(WeaponsOf(twice, WeaponGroup::MachineGuns, false).size() == 2);
  CHECK(WeaponsOf(loaded, WeaponGroup::Other, true).empty());
}

void WordsFindAWeapon() {
  const auto loaded = Loaded();
  CHECK(FindWeapon(loaded, "m250") == 5);
  CHECK(FindWeapon(loaded, "HK433") == 0);                 // the plain one, not a build
  CHECK(FindWeapon(loaded, "hk433 m320he") == 1);
  CHECK(FindWeapon(loaded, "hk433:m26") == 2);
  CHECK(FindWeapon(loaded, "mp7a2") == 12);                // exact title, plain, though listed after its build
  CHECK(FindWeapon(loaded, "common/hardware/weapons/mg/m240l/m240l_ability") == 6);
  CHECK(FindWeapon(loaded, "m2") == 5);                    // a part of a title: the shortest label
  CHECK(FindWeapon(loaded, "defibrillator") == -1);       // not a weapon
  CHECK(FindWeapon(loaded, "bazooka") == -1);
  CHECK(FindWeapon(loaded, "") == -1);
}

void AWeaponIsHandedOverUntilHeHasIt() {
  const std::string m250 = "Common/Hardware/Weapons/MG/M250/M250_Ability";
  const std::string xm7 = "Common/Hardware/weapons/Carbine/XM7/XM7_Ability";
  WeaponWant want;
  CHECK(!GiveNow(&want, "", xm7, 0.0));                    // nothing wished: he keeps his kit's
  CHECK(GiveNow(&want, m250, xm7, 1.0));
  CHECK(!GiveNow(&want, m250, xm7, 1.5));                  // just handed over: wait for it to show
  CHECK(!GiveNow(&want, m250, "common/hardware/weapons/mg/m250/m250_ability", 2.0));   // he has it
  CHECK(want.tries == 0);
  CHECK(!GiveNow(&want, m250, m250, 60.0));
  // His soldier is made anew and comes with his kit's weapon: it is handed over again.
  CHECK(GiveNow(&want, m250, xm7, 61.0));
  CHECK(!GiveNow(&want, m250, m250, 62.0));
}

void AWeaponThatNeverArrivesIsGivenUp() {
  const std::string m250 = "Common/Hardware/Weapons/MG/M250/M250_Ability";
  const std::string xm7 = "Common/Hardware/weapons/Carbine/XM7/XM7_Ability";
  WeaponWant want;
  int given = 0;
  for (int i = 0; i < 100; ++i) {
    if (GiveNow(&want, m250, xm7, i * 1.0)) ++given;
  }
  CHECK(given == kWeaponTries);
  // Another wish is a new start.
  CHECK(GiveNow(&want, xm7, "", 200.0));
  CHECK(want.tries == 1);
  // And the first again, once more.
  CHECK(GiveNow(&want, m250, xm7, 300.0));
}

// What the soldier was seen to do live (2026-12-14): without a primary weapon he draws his pistol,
// without that his knife, and with none of the three his hands are empty.
void AWeaponIsHeldOnceNothingComesBeforeIt() {
  const std::string l85 = "Common/Hardware/weapons/AssaultRifle/L85A3/L85A3_Ability";
  const std::string m250 = "Common/Hardware/Weapons/MG/M250/M250_Ability";
  const std::string m18 = "Common/Hardware/Weapons/Secondary/M18/M18_Ability";
  const std::string g22 = "Common/Hardware/weapons/Secondary/G22/G22_Ability";
  const std::string knife = "Common/Hardware/Weapons/Melee/CombatKnife/Ability_Melee_CombatKnife";
  CHECK(SlotOfWeapon(l85) == WeaponSlot::Primary);
  CHECK(SlotOfWeapon(m18) == WeaponSlot::Secondary);
  CHECK(SlotOfWeapon(knife) == WeaponSlot::Melee);
  using What = WeaponStep::What;
  // Nothing wished: nothing is done.
  CHECK(NextWeaponStep("", {l85, m18, knife}).what == What::Nothing);
  // A rifle: handed over (it takes the place of the one he has), and then all is well.
  WeaponStep step = NextWeaponStep(m250, {l85, m18, knife});
  CHECK(step.what == What::Give && step.path == m250);
  CHECK(NextWeaponStep(m250, {m250, m18, knife}).what == What::Nothing);
  CHECK(NextWeaponStep("common/hardware/weapons/mg/m250/m250_ability", {m250, m18, knife}).what == What::Nothing);
  // The pistol he has: his rifle goes, so that he draws it.
  step = NextWeaponStep(m18, {l85, m18, knife});
  CHECK(step.what == What::Take && step.path == l85);
  CHECK(NextWeaponStep(m18, {m18, knife}).what == What::Nothing);
  // Another pistol: handed over first, then the rifle goes.
  step = NextWeaponStep(g22, {l85, m18, knife});
  CHECK(step.what == What::Give && step.path == g22);
  step = NextWeaponStep(g22, {l85, g22, knife});
  CHECK(step.what == What::Take && step.path == l85);
  // The knife: rifle and pistol go, one at a time.
  step = NextWeaponStep(knife, {l85, m18, knife});
  CHECK(step.what == What::Take && step.path == l85);
  step = NextWeaponStep(knife, {m18, knife});
  CHECK(step.what == What::Take && step.path == m18);
  CHECK(NextWeaponStep(knife, {knife}).what == What::Nothing);
  // A knife for one who has none.
  step = NextWeaponStep(knife, {l85});
  CHECK(step.what == What::Give && step.path == knife);
  // Unarmed: everything goes.
  step = NextWeaponStep(kUnarmed, {l85, m18, knife});
  CHECK(step.what == What::Take && step.path == l85);
  step = NextWeaponStep(kUnarmed, {knife});
  CHECK(step.what == What::Take && step.path == knife);
  CHECK(NextWeaponStep(kUnarmed, {}).what == What::Nothing);
  // A rifle again after the knife: handed over, and he is left with what he has.
  step = NextWeaponStep(m250, {knife});
  CHECK(step.what == What::Give && step.path == m250);
  CHECK(NextWeaponStep(m250, {knife, m250}).what == What::Nothing);
}

void HisKitsOwnComesBack() {
  const std::string l85 = "Common/Hardware/weapons/AssaultRifle/L85A3/L85A3_Ability";
  const std::string m250 = "Common/Hardware/Weapons/MG/M250/M250_Ability";
  const std::string m18 = "Common/Hardware/Weapons/Secondary/M18/M18_Ability";
  const std::string g22 = "Common/Hardware/weapons/Secondary/G22/G22_Ability";
  const std::string knife = "Common/Hardware/Weapons/Melee/CombatKnife/Ability_Melee_CombatKnife";
  using What = WeaponStep::What;
  const std::vector<std::string> own = {l85, m18, knife};
  CHECK(NextKitStep(own, {l85, m18, knife}).what == What::Nothing);
  // After another rifle: his own is handed back (it takes the other's place).
  WeaponStep step = NextKitStep(own, {m250, m18, knife});
  CHECK(step.what == What::Give && step.path == l85);
  // After unarmed: one at a time.
  step = NextKitStep(own, {});
  CHECK(step.what == What::Give && step.path == l85);
  step = NextKitStep(own, {l85});
  CHECK(step.what == What::Give && step.path == m18);
  step = NextKitStep(own, {l85, m18});
  CHECK(step.what == What::Give && step.path == knife);
  // What he was given and never had goes: a pistol for one whose kit has none.
  step = NextKitStep({l85}, {l85, g22});
  CHECK(step.what == What::Take && step.path == g22);
  CHECK(NextKitStep({}, {}).what == What::Nothing);
}

// A soldier whose actor is gone is in no wish: he is the one who gets his own back.
void ASoldierWithoutAnActorGetsHisOwnBack() {
  CHECK(ChangedAndUnwished({}, {}).empty());
  CHECK(ChangedAndUnwished({0x10, 0x20}, {0x10, 0x20}).empty());
  CHECK(ChangedAndUnwished({0x10, 0x20, 0x30}, {0x20}) == (std::vector<uint64_t>{0x10, 0x30}));
  CHECK(ChangedAndUnwished({0x10}, {}) == (std::vector<uint64_t>{0x10}));
  CHECK(ChangedAndUnwished({0, 0x10}, {0x10}).empty());   // no soldier is nobody
}

void TheChoiceIsNamedForThePerson() {
  CHECK(WeaponChoiceLabel("") == "Kit's own");
  CHECK(WeaponChoiceLabel(kUnarmed) == "Unarmed");
  CHECK(WeaponChoiceLabel("Common/Hardware/Weapons/MG/M250/M250_Ability") == "M250");
  CHECK(IsWeaponChoice(""));
  CHECK(IsWeaponChoice(kUnarmed));
  CHECK(IsWeaponChoice("Common/Hardware/Weapons/MG/M250/M250_Ability"));
  CHECK(!IsWeaponChoice("Common/Hardware/Gadgets/Misc/Defibrillator/Ability_Defibrillator_Equipped_SP"));
}

void AStepIsTakenUntilAllIsWell() {
  WeaponWant want;
  CHECK(!StepNow(&want, "", false, 0.0));          // nothing wished
  CHECK(StepNow(&want, "a", false, 1.0));
  CHECK(!StepNow(&want, "a", false, 1.5));         // just asked: wait
  CHECK(StepNow(&want, "a", false, 3.5));          // the next step of the same wish
  CHECK(want.tries == 2);
  CHECK(!StepNow(&want, "a", true, 4.0));          // all is well
  CHECK(want.tries == 0);
}

void EveryGroupHasATitle() {
  for (int i = 0; i < kWeaponGroups; ++i) {
    const auto group = static_cast<WeaponGroup>(i);
    CHECK(WeaponGroupTitle(group) != nullptr && WeaponGroupTitle(group)[0] != 0);
    CHECK(WeaponGroupTab(group) != nullptr && WeaponGroupTab(group)[0] != 0);
  }
}

}  // namespace

int main() {
  APathNamesItsWeaponAndItsKind();
  WhatIsFittedIsItsVariant();
  AKnifeIsNamedWithoutItsPrefix();
  WhatIsNotAWeaponIsRefused();
  PathsAreTheSameWhateverTheirCase();
  AGroupListsItsPlainWeaponsByTitle();
  WordsFindAWeapon();
  AWeaponIsHandedOverUntilHeHasIt();
  AWeaponThatNeverArrivesIsGivenUp();
  AWeaponIsHeldOnceNothingComesBeforeIt();
  HisKitsOwnComesBack();
  ASoldierWithoutAnActorGetsHisOwnBack();
  TheChoiceIsNamedForThePerson();
  AStepIsTakenUntilAllIsWell();
  EveryGroupHasATitle();
  return test::Finish("weapon_names_tests");
}
