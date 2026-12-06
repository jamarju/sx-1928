#include "receiver_futaba.h"
#include "receiver_pwm.h"

static bool tx_on;

void setup_receiver() { setup_pwm_receiver(); }
void update_receiver() { tx_on = read_pwm_receiver(); }
bool is_tx_on() { return tx_on; }

uint16_t get_raw_reverse() { return receiver_pulses[AUXILIARY]; }
bool get_reverse() { return get_raw_reverse() > 1500; }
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
