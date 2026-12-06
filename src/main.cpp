#include <Arduino.h>
#include <avr/wdt.h>
#include "receiver_control.h"
#include "motors.h"
#include "debug.h"
#include "main.h"
#include "onboard.h"
#include "version.h"

// Global state (non-static so debug.cpp can access)
ControlMode control_mode = WAIT_TX;         // Start in waiting for TX to be powered on
bool emergency_stop = false;                // Latched serial emergency stop (reset to clear)
static bool last_takeover_state = false;    // Track takeover changes

// Disable watchdog at boot to prevent reset loop
void wdt_init(void) __attribute__((naked)) __attribute__((section(".init3")));
void wdt_init(void) {
  MCUSR = 0;
  wdt_disable();
}

void setup() {
  setup_motors();
  setup_onboard();
  setup_debug();
  setup_receiver();

  // Enable watchdog timer - 500ms timeout
  // If loop() doesn't call wdt_reset() within 500ms, MCU will reset
  wdt_enable(WDTO_500MS);

  // Print firmware version
  Serial.print(FPSTR(MOSTERRAK_LOGO));
  Serial.println(FPSTR(VERSION_INFO_STR));
  Serial.println(F("Press 'h' for help"));
}

void loop() {
  wdt_reset();  // Pet the watchdog
  
  update_receiver();
  process_debug_input();

  if (emergency_stop) return;

  bool tx_powered_on = is_tx_on();
  bool takeover_active = get_takeover();
  bool stopped = get_ramped_speed() == 0;

  // Read onboard control states
  bool rev_pedal = get_rev_pedal();
  bool fwd_pedal = get_fwd_pedal();
  const bool pedal_pressed = rev_pedal || fwd_pedal;
  
  // Common state transitions (apply to all states)
  if (!tx_powered_on) {
    // Switch to WAIT_TX state if TX loss, this gets top priority
    control_mode = WAIT_TX;
  } else if (control_mode != WAIT_TX && control_mode != ARMING_REMOTE_CONTROL &&
             takeover_active != last_takeover_state) {
    // After boot/TX recovery, RC arming must complete before KID mode is allowed
    last_takeover_state = takeover_active;
    control_mode = takeover_active ? SWITCHING_TO_REMOTE_CONTROL : SWITCHING_TO_KID_CONTROL;
  }
  
  // Control state machine - each case handles its own state transitions
  switch (control_mode) {
    case WAIT_TX:
      ramp_motors(0);
      last_takeover_state = takeover_active;
      if (tx_powered_on && takeover_active) {
        control_mode = ARMING_REMOTE_CONTROL;
      }
      break;

    case SWITCHING_TO_REMOTE_CONTROL:
      ramp_motors(0);
      if (stopped) {
        control_mode = ARMING_REMOTE_CONTROL;
      }
      break;

    case SWITCHING_TO_KID_CONTROL:
      ramp_motors(0);
      if (stopped) {
        control_mode = ARMING_KID_CONTROL;
      }
      break;

    case ARMING_REMOTE_CONTROL:
      ramp_motors(0);
      last_takeover_state = takeover_active;
      if (takeover_active && stopped && ready_to_arm_rc()) {
        control_mode = REMOTE_CONTROL;
      }
      break;

    case ARMING_KID_CONTROL:
      ramp_motors(0);
      if (stopped && !pedal_pressed) {
        control_mode = KID_CONTROL;
      }
      break;

    case REMOTE_CONTROL:
      ramp_motors(get_throttle());
      break;

    case KID_CONTROL: {
      int16_t limit = get_max_throttle();
      if (get_speed_low()) limit /= 2;
      if (fwd_pedal == rev_pedal) ramp_motors(0);
      else ramp_motors(fwd_pedal ? limit : -limit);
      break;
    }
  }

  if (control_mode == REMOTE_CONTROL || control_mode == KID_CONTROL) {
    update_steering(get_steering());
  } else {
    disable_steering();
  }

  // Debug output
  print_debug_status();
}
