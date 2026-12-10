// A vehicle's drives in the editor (core/drive.h, core/drive_plan.h). This holds only what the rest of
// the editor and the hosts ask of the drive tool already; the tool itself (drawn paths, bars on the
// timeline, the Vehicle page's drive section) comes after, in this file.

#include "ui/director_ui.h"

namespace bf6d::ui {

// The drive tool is not built yet: it is never on.
int DirectorUi::DriveToolItem() const { return 0; }

// Nor can a drive be picked yet.
bool DirectorUi::PickedDrive(int* item, int* index) const {
  (void)item;
  (void)index;
  return false;
}

}  // namespace bf6d::ui
