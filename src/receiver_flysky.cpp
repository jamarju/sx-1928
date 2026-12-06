#include "receiver.h"
#ifdef RX_FLYSKY

#include <EEPROM.h>
#include <avr/io.h>
#include <avr/interrupt.h>

// FS-G7P+ outputs: CH1 steering, CH2 throttle, CH3 SW1, CH6 VR1 (AUX.CH)
static const uint8_t STEERING_PIN = 48;      // ICP5 (Timer5)
static const uint8_t THROTTLE_PIN = 49;      // ICP4 (Timer4)
static const uint8_t TAKEOVER_PIN = 3;       // INT5 - SW1
static const uint8_t MAX_THROTTLE_PIN = 18;  // INT3 - VR1

static const uint16_t PWM_TIMEOUT_MS = 100;
static const uint16_t THROTTLE_DEADZONE_US = 25;
static const uint16_t CALIBRATION_MAGIC = 0xF511;

struct Calibration {
  uint16_t magic;
  uint16_t steering_min, steering_center, steering_max;
  uint16_t throttle_min, throttle_center, throttle_max;
  uint16_t speed_min, speed_max;
};

static Calibration calibration = {CALIBRATION_MAGIC, 900, 1500, 2100, 900, 1500, 2100, 900, 2100};
static Calibration sampled;
static bool calibrating = false;

volatile uint16_t steering_t_rise = 0, throttle_t_rise = 0;
volatile uint16_t takeover_t_rise = 0, max_throttle_t_rise = 0;
volatile unsigned long steering_last_activity = 0, throttle_last_activity = 0;
volatile unsigned long takeover_last_activity = 0, max_throttle_last_activity = 0;
volatile bool steering_updated = false, throttle_updated = false;
volatile bool takeover_updated = false, max_throttle_updated = false;
volatile uint16_t steering_us = 1500, throttle_us = 1500;
volatile uint16_t takeover_us = 1500, max_throttle_us = 1500;

ISR(TIMER4_CAPT_vect) {
  uint16_t t = ICR4;
  if (TCCR4B & _BV(ICES4)) {
    throttle_t_rise = t;
    TCCR4B &= ~_BV(ICES4);
  } else {
    throttle_us = ((uint16_t)(t - throttle_t_rise) + 1) >> 1;
    throttle_updated = true;  // A complete, fresh pulse is available
    TCCR4B |= _BV(ICES4);
  }
}

ISR(TIMER5_CAPT_vect) {
  uint16_t t = ICR5;
  if (TCCR5B & _BV(ICES5)) {
    steering_t_rise = t;
    TCCR5B &= ~_BV(ICES5);
  } else {
    steering_us = ((uint16_t)(t - steering_t_rise) + 1) >> 1;
    steering_updated = true;
    TCCR5B |= _BV(ICES5);
  }
}

ISR(INT5_vect) {
  uint16_t now = TCNT1;
  if ((EICRB & (_BV(ISC51) | _BV(ISC50))) == (_BV(ISC51) | _BV(ISC50))) {
    takeover_t_rise = now;
    EICRB = (EICRB & ~(_BV(ISC51) | _BV(ISC50))) | _BV(ISC51);
  } else {
    takeover_us = ((uint16_t)(now - takeover_t_rise) + 1) >> 1;
    takeover_updated = true;
    EICRB |= _BV(ISC51) | _BV(ISC50);
  }
}

ISR(INT3_vect) {
  uint16_t now = TCNT1;
  if ((EICRA & (_BV(ISC31) | _BV(ISC30))) == (_BV(ISC31) | _BV(ISC30))) {
    max_throttle_t_rise = now;
    EICRA = (EICRA & ~(_BV(ISC31) | _BV(ISC30))) | _BV(ISC31);
  } else {
    max_throttle_us = ((uint16_t)(now - max_throttle_t_rise) + 1) >> 1;
    max_throttle_updated = true;
    EICRA |= _BV(ISC31) | _BV(ISC30);
  }
}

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

void setup_receiver() {
  pinMode(STEERING_PIN, INPUT);
  pinMode(THROTTLE_PIN, INPUT);
  pinMode(TAKEOVER_PIN, INPUT);
  pinMode(MAX_THROTTLE_PIN, INPUT);

  unsigned long expired = millis() - PWM_TIMEOUT_MS;
  steering_last_activity = expired;
  throttle_last_activity = expired;
  takeover_last_activity = expired;
  max_throttle_last_activity = expired;

  Calibration stored;
  EEPROM.get(0, stored);
  if (stored.magic == CALIBRATION_MAGIC && valid_calibration(stored)) calibration = stored;
  print_calibration();

  TCCR1A = 0;
  TCCR1B = _BV(CS11);
  TCNT1 = 0;

  TCCR4A = 0;
  TCCR4B = _BV(CS41) | _BV(ICES4) | _BV(ICNC4);
  TCNT4 = 0;
  TIFR4 |= _BV(ICF4);
  TIMSK4 |= _BV(ICIE4);

  TCCR5A = 0;
  TCCR5B = _BV(CS51) | _BV(ICES5) | _BV(ICNC5);
  TCNT5 = 0;
  TIFR5 |= _BV(ICF5);
  TIMSK5 |= _BV(ICIE5);

  EICRB = (EICRB & ~(_BV(ISC51) | _BV(ISC50))) | _BV(ISC51) | _BV(ISC50);
  EIFR = _BV(INTF5);
  EIMSK |= _BV(INT5);

  EICRA = (EICRA & ~(_BV(ISC31) | _BV(ISC30))) | _BV(ISC31) | _BV(ISC30);
  EIFR = _BV(INTF3);
  EIMSK |= _BV(INT3);

  sei();
}

static uint16_t read_pulse(const volatile uint16_t &pulse) {
  noInterrupts();
  uint16_t value = pulse;
  interrupts();
  return value;
}

uint16_t get_raw_steering() { return read_pulse(steering_us); }
uint16_t get_raw_throttle() { return read_pulse(throttle_us); }
uint16_t get_raw_reverse() { return 1500; }  // Signed throttle replaces the reverse switch
uint16_t get_raw_takeover() { return read_pulse(takeover_us); }
uint16_t get_raw_max_throttle() { return read_pulse(max_throttle_us); }

static long map_clamped(long value, long in_min, long in_max, long out_min, long out_max) {
  long mapped = map(value, in_min, in_max, out_min, out_max);
  return constrain(mapped, out_min, out_max);
}

uint8_t get_steering() {
  uint16_t pulse = read_pulse(steering_us);
  if (pulse < calibration.steering_center) {
    return map_clamped(pulse, calibration.steering_min, calibration.steering_center, 0, 128);
  }
  return map_clamped(pulse, calibration.steering_center, calibration.steering_max, 128, 255);
}

uint8_t get_max_throttle() {
  // VR1's native direction is opposite to its physical speed-control direction
  return 254 - map_clamped(read_pulse(max_throttle_us), calibration.speed_min, calibration.speed_max, 0, 254);
}

static bool throttle_neutral(uint16_t pulse) {
  return abs((int16_t)pulse - (int16_t)calibration.throttle_center) <= (int16_t)THROTTLE_DEADZONE_US;
}

bool is_throttle_neutral() {
  return throttle_neutral(read_pulse(throttle_us));
}

int16_t get_throttle() {
  uint16_t pulse = read_pulse(throttle_us);
  if (throttle_neutral(pulse)) return 0;
  int16_t limit = get_max_throttle();
  if (pulse < calibration.throttle_center) {
    return map_clamped(pulse, calibration.throttle_min,
                       calibration.throttle_center - THROTTLE_DEADZONE_US, -limit, 0);
  }
  return map_clamped(pulse, calibration.throttle_center + THROTTLE_DEADZONE_US,
                     calibration.throttle_max, 0, limit);
}

bool get_reverse() { return false; }
bool get_takeover() { return read_pulse(takeover_us) < 1500; }  // SW1 out = RC, in = kids

// Activity is timestamped only after complete pulses, preventing stale values on recovery
static bool channels_active() {
  noInterrupts();
  unsigned long now = millis();
  if (steering_updated) { steering_last_activity = now; steering_updated = false; }
  if (throttle_updated) { throttle_last_activity = now; throttle_updated = false; }
  if (takeover_updated) { takeover_last_activity = now; takeover_updated = false; }
  if (max_throttle_updated) { max_throttle_last_activity = now; max_throttle_updated = false; }
  // The R11P can output neutral pulses at startup even with its RX LED slow-flashing.
  // SW1 is a two-position control, so a neutral value is not a valid RC/KID selection.
  bool takeover_valid = takeover_us <= 1200 || takeover_us >= 1800;
  bool all_active = takeover_valid &&
                    (now - steering_last_activity) < PWM_TIMEOUT_MS &&
                    (now - throttle_last_activity) < PWM_TIMEOUT_MS &&
                    (now - takeover_last_activity) < PWM_TIMEOUT_MS &&
                    (now - max_throttle_last_activity) < PWM_TIMEOUT_MS;
  if (!all_active) {
    unsigned long expired = now - PWM_TIMEOUT_MS;
    if ((now - steering_last_activity) >= PWM_TIMEOUT_MS) steering_last_activity = expired;
    if ((now - throttle_last_activity) >= PWM_TIMEOUT_MS) throttle_last_activity = expired;
    if ((now - takeover_last_activity) >= PWM_TIMEOUT_MS) takeover_last_activity = expired;
    if ((now - max_throttle_last_activity) >= PWM_TIMEOUT_MS) max_throttle_last_activity = expired;
  }
  interrupts();
  return all_active;
}

static void sample_calibration() {
  uint16_t steering = read_pulse(steering_us);
  uint16_t throttle = read_pulse(throttle_us);
  uint16_t speed = read_pulse(max_throttle_us);
  sampled.steering_min = min(sampled.steering_min, steering);
  sampled.steering_max = max(sampled.steering_max, steering);
  sampled.throttle_min = min(sampled.throttle_min, throttle);
  sampled.throttle_max = max(sampled.throttle_max, throttle);
  sampled.speed_min = min(sampled.speed_min, speed);
  sampled.speed_max = max(sampled.speed_max, speed);
}

void process_receiver_command(char cmd) {
  if (cmd == 'K') {
    if (calibrating) Serial.println(F("Calibration cancelled; previous values kept"));
    calibrating = false;
    return;
  }
  if (cmd != 'k') return;

  if (!calibrating) {
    if (!channels_active()) {
      Serial.println(F("Cannot calibrate: TX signal missing"));
      return;
    }
    sampled = {CALIBRATION_MAGIC, 0xFFFF, 0, 0, 0xFFFF, 0, 0, 0xFFFF, 0};
    calibrating = true;
    Serial.println(F("Calibrating; motors disabled. Move steering, throttle and VR1 through their full range."));
    Serial.println(F("Release steering and throttle, then press 'k' to save or 'K' to cancel."));
    return;
  }

  calibrating = false;
  if (!channels_active()) {
    Serial.println(F("Calibration rejected: TX signal lost; previous values kept"));
    return;
  }
  sampled.steering_center = read_pulse(steering_us);
  sampled.throttle_center = read_pulse(throttle_us);
  if (!valid_calibration(sampled)) {
    Serial.println(F("Calibration rejected; previous values kept. Check full travel and centered controls."));
    return;
  }
  calibration = sampled;
  EEPROM.put(0, calibration);
  Serial.println(F("Calibration saved to EEPROM"));
  print_calibration();
}

bool is_tx_on() {
  bool active = channels_active();
  if (calibrating) {
    if (active) sample_calibration();
    return false;  // Keep the main state machine in WAIT_TX during calibration
  }
  return active;
}

#endif  // RX_FLYSKY
