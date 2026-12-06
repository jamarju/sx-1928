#ifndef DEBUG_H
#define DEBUG_H

#include <Arduino.h>
#include "version.h"

#define FPSTR(p) (reinterpret_cast<const __FlashStringHelper *>(p))

// PROGMEM logo string
extern const char MOSTERRAK_LOGO[] PROGMEM;

// PROGMEM version string with build info
extern const char VERSION_INFO_STR[] PROGMEM;

struct DebugHooks {
  void (*print_help)();
  void (*handle_command)(char);
  void (*print_status)(bool &has_fields);
};

// The build links one receiver. Its hooks must have static lifetime.
void register_debug_hooks(const DebugHooks &hooks);
void begin_debug_field(bool &has_fields);
void setup_debug();
void process_debug_input();
void print_debug_status();

#endif // DEBUG_H

