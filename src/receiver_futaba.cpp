#include "receiver.h"
#include "debug.h"

static bool tx_on;

void update_receiver() { tx_on = read_pwm_receiver(PWM_D2); }
bool is_tx_on() { return tx_on; }

static uint16_t get_raw_reverse() { return receiver_pulses[PWM_D2]; }
static bool get_reverse() { return get_raw_reverse() > 1500; }
bool get_takeover() { return get_raw_takeover() < 1600; }

static uint8_t map_axis(uint16_t us) {
  return map(constrain(us, 1100, 1900), 1100, 1900, 0, 255);
}

uint8_t get_steering() { return map_axis(get_raw_steering()); }
uint8_t get_max_throttle() { return 255 - map_axis(get_raw_throttle()); }
bool ready_to_arm_rc() { return !get_reverse() && get_max_throttle() == 0; }

int16_t get_throttle() {
  int16_t magnitude = get_max_throttle();
  return get_reverse() ? -magnitude : magnitude;
}

static void print_debug_help() {
  Serial.print(F(
    "1 - Toggle CH1 (steer) receiver info\n"
    "3 - Toggle CH3 (throttle) receiver info\n"
    "5 - Toggle CH5 (reverse) receiver info\n"
    "7 - Toggle CH7 (takeover) receiver info\n"
  ));
}

static void print_receiver_status(bool &has_fields) {
  if (begin_receiver_debug_channel('1', has_fields)) {
    print_receiver_debug_number(PSTR("1:STEER"), get_raw_steering(), get_steering());
  }
  if (begin_receiver_debug_channel('3', has_fields)) {
    print_receiver_debug_number(PSTR("3:THROT"), get_raw_throttle(), get_throttle(), 4);
  }
  if (begin_receiver_debug_channel('5', has_fields)) {
    print_receiver_debug_switch(PSTR("5:REV  "), get_raw_reverse(), get_reverse() ? PSTR("ON ") : PSTR("OFF"));
  }
  if (begin_receiver_debug_channel('7', has_fields)) {
    print_receiver_debug_switch(PSTR("7:TAKEO"), get_raw_takeover(), get_takeover() ? PSTR("RC ") : PSTR("KID"));
  }
}

void setup_receiver() {
  static constexpr DebugHooks hooks{print_debug_help, toggle_receiver_debug_channel, print_receiver_status};
  register_debug_hooks(hooks);
  pinMode(2, INPUT);  // Reverse, INT4
  setup_pwm_receiver(_BV(INT4));
}
