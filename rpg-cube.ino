// Intentionally code-free. setup() and loop() are defined in src/Main.cpp.
//
// Defining them here makes the arduino-cli sketch preprocessor emit a
// self-recursive setup(), which blows the loop task stack at boot. Do not move
// them back. See tools/check-setup-recursion.sh.
