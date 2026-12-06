#include "debug.h"
#include "receiver_common.h"
#include "motors.h"
#include "main.h"
#include "version.h"
#include <avr/io.h>

// Timing for periodic prints
static unsigned long last_print = 0;
static const unsigned long PRINT_INTERVAL = 100; // Print every 100ms

// Debug toggle bitfield
static struct {
  uint8_t control_mode : 1;
  uint8_t throttle : 1;
  uint8_t steering : 1;
} debug_flags = {};

static bool debug_paused = false;
static const DebugHooks *debug_hooks;

void register_debug_hooks(const DebugHooks &hooks) {
  debug_hooks = &hooks;
}

void begin_debug_field(bool &has_fields) {
  if (has_fields) Serial.print(F(" | "));
  has_fields = true;
}

// MOSTERRAK ASCII art logo in PROGMEM
const char MOSTERRAK_LOGO[] PROGMEM = 
  "• ▌ ▄ ·.       .▄▄ · ▄▄▄▄▄▄▄▄ .▄▄▄  ▄▄▄   ▄▄▄· ▄ •▄\n"
  "·██ ▐███▪▪     ▐█ ▀. •██  ▀▄.▀·▀▄ █·▀▄ █·▐█ ▀█ █▌▄▌▪\n"
  "▐█ ▌▐▌▐█· ▄█▀▄ ▄▀▀▀█▄ ▐█.▪▐▀▀▪▄▐▀▀▄ ▐▀▀▄ ▄█▀▀█ ▐▀▀▄·\n"
  "██ ██▌▐█▌▐█▌.▐▌▐█▄▪▐█ ▐█▌·▐█▄▄▌▐█•█▌▐█•█▌▐█ ▪▐▌▐█.█▌\n"
  "▀▀  █▪▀▀▀ ▀█▄▀▪ ▀▀▀▀  ▀▀▀  ▀▀▀ .▀  ▀.▀  ▀ ▀  ▀ ·▀  ▀\n"
  "\n";

// Version string with build info in PROGMEM
const char VERSION_INFO_STR[] PROGMEM = 
  "Version: " FW_GIT_VERSION " (" FW_BUILD_DATE " " FW_BUILD_TIME ")";

void setup_debug() {
  Serial.begin(115200);
}


static void print_help() {
  Serial.print(FPSTR(MOSTERRAK_LOGO));
  Serial.println(FPSTR(VERSION_INFO_STR));
  Serial.print(F("\n"
    "Debug help:\n"
    "\n"
    "c - Toggle control mode display\n"
    "t - Toggle throttle info (RC command, current, A1, A2, OCR2A)\n"
    "s - Toggle steering info\n"
  ));
  if (debug_hooks) debug_hooks->print_help();
  Serial.print(F(
    "SPACE - Pause/resume debug output\n"
    "X - Emergency stop (latched until reset)\n"
    "h - Show this help\n"
  ));
}

void process_debug_input() {
  if (!Serial.available()) return;
  
  char cmd = Serial.read();
  switch (cmd) {
    case 'c': debug_flags.control_mode = !debug_flags.control_mode; break;
    case 't': debug_flags.throttle = !debug_flags.throttle; break;
    case 's': debug_flags.steering = !debug_flags.steering; break;
    case ' ': debug_paused = !debug_paused; break;
    case 'X':
      emergency_stop = true;
      stop_motors();
      disable_steering();
      Serial.println(F("EMERGENCY STOP: outputs disabled; reset required"));
      break;
    case 'h':
    case 'H':
    case '?':
      print_help();
      break;
    default:
      if (debug_hooks) debug_hooks->handle_command(cmd);
      break;
  }
}

void print_debug_status() {
  unsigned long now = millis();
  
  // Check if paused
  if (debug_paused) return;
  
  // Only print at specified interval
  if (now - last_print < PRINT_INTERVAL) return;
  last_print = now;
  
  char buf[40];  // Reusable small buffer
  bool has_fields = false;
  
  // Control mode
  if (debug_flags.control_mode) {
    begin_debug_field(has_fields);
    const char* mode_str = "UNKNOWN";
    switch (control_mode) {
      case WAIT_TX: mode_str = "WAIT_TX"; break;
      case ARMING_REMOTE_CONTROL: mode_str = "ARM_RC "; break;
      case ARMING_KID_CONTROL: mode_str = "ARM_KID"; break;
      case SWITCHING_TO_REMOTE_CONTROL: mode_str = "SW_RC  "; break;
      case SWITCHING_TO_KID_CONTROL: mode_str = "SW_KID "; break;
      case REMOTE_CONTROL: mode_str = "RC     "; break;
      case KID_CONTROL: mode_str = "KID    "; break;
    }
    Serial.print(F("C:"));
    Serial.print(mode_str);
  }
  
  // Throttle info
  if (debug_flags.throttle) {
    begin_debug_field(has_fields);
    int16_t ramped = get_ramped_speed();
    int16_t rc_command = is_tx_on() ? get_throttle() : 0;
    uint8_t a1 = digitalRead(22);
    uint8_t a2 = digitalRead(23);
    sprintf(buf, "T:rc=%4d cur=%4d A%d%d OCR2A=%3d",
            rc_command, ramped, a1, a2, OCR2A);
    Serial.print(buf);
  }
  
  // Steering info
  if (debug_flags.steering) {
    begin_debug_field(has_fields);
    uint8_t steer_in = get_steering();
    uint8_t b1 = digitalRead(24);
    uint8_t b2 = digitalRead(25);
    sprintf(buf, "S:in=%3d B%d%d OCR2B=%3d", steer_in, b1, b2, OCR2B);
    Serial.print(buf);
  }
  
  if (debug_hooks) debug_hooks->print_status(has_fields);
  if (has_fields) Serial.println();
}
