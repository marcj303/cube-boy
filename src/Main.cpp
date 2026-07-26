// setup()/loop() live here, NOT in rpg-cube.ino.
//
// The arduino-cli sketch preprocessor mangles prototypes for functions defined
// in a .ino on this toolchain and emits a setup() whose first instruction calls
// setup() itself. The recursion destroys the loop task stack and the firmware
// panics with a double exception before reaching any application code.
// Keep these definitions in a .cpp. Verified by tools/check-setup-recursion.sh.

#include "RomLauncher.h"

void setup() {
  romLauncherSetup();
}

void loop() {
  romLauncherLoop();
}
