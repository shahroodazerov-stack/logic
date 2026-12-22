// AudioUnit.framework only re-exports AudioToolbox. ld64 cannot link against a library
// without any symbol of its own, so it carries the usual framework version number.
__attribute__((visibility("default"))) const double AudioUnitVersionNumber = 1.0;
