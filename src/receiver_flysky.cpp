#include "receiver.h"
#include "debug.h"
#include "main.h"
#include "motors.h"
#include <EEPROM.h>

static const uint16_t THROTTLE_DEADZONE_US = 25;
static const uint16_t VR1_STOP_MARGIN_US = 16;
static const uint16_t CALIBRATION_MAGIC = 0xF511;

struct Calibration {
  uint16_t steering_min, steering_center, steering_max;
  uint16_t throttle_min, throttle_center, throttle_max;
  uint16_t speed_min, speed_max;
};

static Calibration calibration = {900, 1500, 2100, 900, 1500, 2100, 900, 2100};
static Calibration sampled;
static bool calibrating;
static bool channels_active;

static bool valid_axis(uint16_t min_us, uint16_t center_us, uint16_t max_us) {
  if (min_us < 700 || max_us > 2300 || (uint32_t)center_us < (uint32_t)min_us + 250 ||
      (uint32_t)center_us + 250 > max_us)
    return false;
  int16_t offset = (int16_t)center_us - (int16_t)(((uint32_t)min_us + max_us) / 2);
  return offset >= -100 && offset <= 100;
}

static bool valid_calibration(const Calibration &c) {
  return valid_axis(c.steering_min, c.steering_center, c.steering_max) &&
         valid_axis(c.throttle_min, c.throttle_center, c.throttle_max) &&
         c.speed_min >= 700 && c.speed_max <= 2300 && (uint32_t)c.speed_min + 500 <= c.speed_max;
}

static void print_calibration() {
  Serial.print(F("FlySky calibration (us): ST "));
  Serial.print(calibration.steering_min);
  Serial.print('/');
  Serial.print(calibration.steering_center);
  Serial.print('/');
  Serial.print(calibration.steering_max);
  Serial.print(F(", TH "));
  Serial.print(calibration.throttle_min);
  Serial.print('/');
  Serial.print(calibration.throttle_center);
  Serial.print('/');
  Serial.print(calibration.throttle_max);
  Serial.print(F(", VR1 "));
  Serial.print(calibration.speed_min);
  Serial.print('-');
  Serial.println(calibration.speed_max);
}

static uint16_t get_raw_max_throttle() { return receiver_pulses[PWM_D18]; }

static long map_clamped(long value, long in_min, long in_max, long out_min, long out_max) {
  long mapped = map(value, in_min, in_max, out_min, out_max);
  return constrain(mapped, out_min, out_max);
}

uint8_t get_steering() {
  uint16_t pulse = get_raw_steering();
  if (pulse < calibration.steering_center) {
    return map_clamped(pulse, calibration.steering_min, calibration.steering_center, 0, 128);
  }
  return map_clamped(pulse, calibration.steering_center, calibration.steering_max, 128, 255);
}

uint8_t get_max_throttle() {
  // VR1 is inverted. Keep the zero-speed endpoint stable despite IRQ timing variation.
  return 254 - map_clamped(get_raw_max_throttle(), calibration.speed_min,
                           calibration.speed_max - VR1_STOP_MARGIN_US, 0, 254);
}

static bool throttle_neutral(uint16_t pulse) {
  return abs((int16_t)pulse - (int16_t)calibration.throttle_center) <= (int16_t)THROTTLE_DEADZONE_US;
}

bool ready_to_arm_rc() { return throttle_neutral(get_raw_throttle()); }

int16_t get_throttle() {
  uint16_t pulse = get_raw_throttle();
  if (throttle_neutral(pulse)) return 0;
  int16_t limit = get_max_throttle();
  if (pulse < calibration.throttle_center) {
    return map_clamped(pulse, calibration.throttle_min,
                       calibration.throttle_center - THROTTLE_DEADZONE_US, -limit, 0);
  }
  return map_clamped(pulse, calibration.throttle_center + THROTTLE_DEADZONE_US,
                     calibration.throttle_max, 0, limit);
}

bool get_takeover() { return get_raw_takeover() <= 1200; }  // SW1 out = RC

static void sample_calibration() {
  uint16_t steering = get_raw_steering();
  uint16_t throttle = get_raw_throttle();
  uint16_t speed = get_raw_max_throttle();
  sampled.steering_min = min(sampled.steering_min, steering);
  sampled.steering_max = max(sampled.steering_max, steering);
  sampled.throttle_min = min(sampled.throttle_min, throttle);
  sampled.throttle_max = max(sampled.throttle_max, throttle);
  sampled.speed_min = min(sampled.speed_min, speed);
  sampled.speed_max = max(sampled.speed_max, speed);
}

static void process_calibration_command(char cmd) {
  if (cmd == 'K') {
    if (calibrating) Serial.println(F("Calibration cancelled; previous values kept"));
    calibrating = false;
    return;
  }

  if (!calibrating) {
    if (!channels_active) {
      Serial.println(F("Cannot calibrate: TX signal missing"));
      return;
    }
    sampled = {0xFFFF, 0, 0, 0xFFFF, 0, 0, 0xFFFF, 0};
    stop_motors();
    disable_steering();
    calibrating = true;
    Serial.println(F("Calibrating; motors disabled. Move steering, throttle and VR1 through their full range."));
    Serial.println(F("Release steering and throttle, then press 'k' to save or 'K' to cancel."));
    return;
  }

  calibrating = false;
  if (!channels_active) {
    Serial.println(F("Calibration rejected: TX signal lost; previous values kept"));
    return;
  }
  sampled.steering_center = get_raw_steering();
  sampled.throttle_center = get_raw_throttle();
  if (!valid_calibration(sampled)) {
    Serial.println(F("Calibration rejected; previous values kept. Check full travel and centered controls."));
    return;
  }
  calibration = sampled;
  // Invalidate before changing the payload, then commit with the original marker.
  EEPROM.update(0, 0);
  EEPROM.put(sizeof(CALIBRATION_MAGIC), calibration);
  EEPROM.put(0, CALIBRATION_MAGIC);
  Serial.println(F("Calibration saved to EEPROM"));
  print_calibration();
}

void update_receiver() {
  bool pulses_valid = read_pwm_receiver(PWM_D18);
  // The R11P can output neutral SW1 pulses before it links to the transmitter.
  channels_active = pulses_valid && (get_takeover() || get_raw_takeover() >= 1800);
  if (calibrating && channels_active) sample_calibration();
}

bool is_tx_on() { return channels_active && !calibrating; }

static void print_debug_help() {
  Serial.print(F(
    "1 - Toggle CH1 (steer) receiver info\n"
    "2 - Toggle CH2 (throttle) receiver info\n"
    "3 - Toggle CH3 (SW1/takeover) receiver info\n"
    "5 - Toggle CH5 (SW3) pulse width\n"
    "6 - Toggle CH6 (VR1/speed limit) receiver info\n"
    "k - Start/save EEPROM calibration (motors disabled)\n"
    "K - Cancel calibration\n"
  ));
}

static void handle_debug_command(char cmd) {
  if (cmd == 'k' || cmd == 'K') {
    if (!emergency_stop) process_calibration_command(cmd);
  } else {
    toggle_receiver_debug_channel(cmd);
  }
}

static void print_receiver_status(bool &has_fields) {
  if (begin_receiver_debug_channel('1', has_fields)) {
    print_receiver_debug_number(PSTR("1:STEER"), get_raw_steering(), get_steering());
  }
  if (begin_receiver_debug_channel('2', has_fields)) {
    print_receiver_debug_number(PSTR("2:THROT"), get_raw_throttle(), get_throttle(), 4);
  }
  if (begin_receiver_debug_channel('6', has_fields)) {
    print_receiver_debug_number(PSTR("6:VR1  "), get_raw_max_throttle(), get_max_throttle());
  }
  if (begin_receiver_debug_channel('5', has_fields)) {
    Serial.print(F("5:SW3   "));
    uint16_t pulse = receiver_pulses[PWM_D2];
    if (pulse) {
      Serial.print(pulse);
      Serial.print(F("us"));
    } else {
      Serial.print(F("N/A"));
    }
  }
  if (begin_receiver_debug_channel('3', has_fields)) {
    print_receiver_debug_switch(PSTR("3:TAKEO"), get_raw_takeover(), get_takeover() ? PSTR("RC ") : PSTR("KID"));
  }
}

void setup_receiver() {
  static constexpr DebugHooks hooks{print_debug_help, handle_debug_command, print_receiver_status};
  register_debug_hooks(hooks);

  uint16_t magic;
  Calibration stored;
  EEPROM.get(0, magic);
  EEPROM.get(sizeof(magic), stored);
  if (magic == CALIBRATION_MAGIC && valid_calibration(stored)) calibration = stored;
  pinMode(2, INPUT_PULLUP);  // Optional SW3, INT4
  pinMode(18, INPUT);        // VR1, INT3
  setup_pwm_receiver(_BV(INT4) | _BV(INT3));
  print_calibration();
}
