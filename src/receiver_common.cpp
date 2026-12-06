#include "receiver_common.h"
#include "debug.h"
#include <avr/interrupt.h>
#include <util/atomic.h>

static constexpr int16_t PWM_TIMEOUT_MS = 100;
static constexpr uint16_t PWM_MIN_US = 700;
static constexpr uint16_t PWM_MAX_US = 2300;

struct PulseCapture {
  uint16_t rise_ticks;
  uint16_t rise_ms;
  uint16_t last_ms;
  uint16_t width_ticks;
  bool high;
};

static volatile PulseCapture captures[CHANNEL_COUNT];
uint16_t receiver_pulses[CHANNEL_COUNT];

// Arduino AVR updates this clock in the Timer0 ISR. Capture ISRs already run atomically.
extern "C" volatile unsigned long timer0_millis;

static inline __attribute__((always_inline)) void capture_edge(PwmChannel channel, uint16_t ticks, bool rising) {
  volatile PulseCapture &pulse = captures[channel];
  // Only short intervals are needed. The main loop clears expired samples.
  const volatile uint8_t *clock = reinterpret_cast<const volatile uint8_t *>(&timer0_millis);
  uint8_t low = clock[0];
  uint16_t now = low | ((uint16_t)clock[1] << 8);
  if (rising) {
    pulse.rise_ticks = ticks;
    pulse.rise_ms = now;
    pulse.high = true;
  } else if (pulse.high) {
    pulse.high = false;
    pulse.width_ticks = (uint16_t)(now - pulse.rise_ms) < 5 ? (uint16_t)(ticks - pulse.rise_ticks) : 0;
    pulse.last_ms = now;
  }
}

ISR(TIMER4_CAPT_vect) {
  uint16_t ticks = ICR4;
  bool rising = TCCR4B & _BV(ICES4);
  TCCR4B ^= _BV(ICES4);
  TIFR4 = _BV(ICF4);
  capture_edge(THROTTLE, ticks, rising);
}

ISR(TIMER5_CAPT_vect) {
  uint16_t ticks = ICR5;
  bool rising = TCCR5B & _BV(ICES5);
  TCCR5B ^= _BV(ICES5);
  TIFR5 = _BV(ICF5);
  capture_edge(STEERING, ticks, rising);
}

ISR(INT5_vect) {
  uint16_t ticks = TCNT1;
  capture_edge(TAKEOVER, ticks, PINE & _BV(PE5));
}

#ifdef RX_FLYSKY
ISR(INT3_vect) {
  uint16_t ticks = TCNT1;
  capture_edge(AUXILIARY, ticks, PIND & _BV(PD3));
}
#endif

ISR(INT4_vect) {
  uint16_t ticks = TCNT1;
#ifdef RX_FLYSKY
  capture_edge(SW3, ticks, PINE & _BV(PE4));
#else
  capture_edge(AUXILIARY, ticks, PINE & _BV(PE4));
#endif
}

void setup_pwm_receiver() {
  pinMode(48, INPUT);  // Steering, ICP5
  pinMode(49, INPUT);  // Throttle, ICP4
  pinMode(3, INPUT);   // Takeover, INT5

  TCCR1A = 0;
  TCCR1B = _BV(CS11);  // Half-microsecond ticks for external interrupts

  TCCR4A = 0;
  TCCR4B = _BV(CS41) | _BV(ICES4) | _BV(ICNC4);
  TIFR4 = _BV(ICF4);
  TIMSK4 |= _BV(ICIE4);

  TCCR5A = 0;
  TCCR5B = _BV(CS51) | _BV(ICES5) | _BV(ICNC5);
  TIFR5 = _BV(ICF5);
  TIMSK5 |= _BV(ICIE5);

  EICRB = _BV(ISC50) | _BV(ISC40);  // Interrupt on both edges
#ifdef RX_FLYSKY
  pinMode(2, INPUT_PULLUP);  // Optional SW3 signal, INT4
  pinMode(18, INPUT);  // VR1, INT3
  EICRA = _BV(ISC30);
  EIFR = _BV(INTF5) | _BV(INTF4) | _BV(INTF3);
  EIMSK = _BV(INT5) | _BV(INT4) | _BV(INT3);
#else
  pinMode(2, INPUT);   // Reverse, INT4
  EIFR = _BV(INTF5) | _BV(INTF4);
  EIMSK = _BV(INT5) | _BV(INT4);
#endif
}

bool read_pwm_receiver() {
  uint16_t now = millis();
  bool active = true;
  for (uint8_t channel = 0; channel < CHANNEL_COUNT; ++channel) {
    volatile PulseCapture &pulse = captures[channel];
    uint16_t width;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
      // A capture between millis() and this read can be newer than now.
      if ((int16_t)(now - pulse.last_ms) >= PWM_TIMEOUT_MS) {
        pulse.width_ticks = 0;
        if ((int16_t)(now - pulse.rise_ms) >= PWM_TIMEOUT_MS) pulse.high = false;
      }
      width = pulse.width_ticks;
    }
    width = width >= 2 * PWM_MIN_US && width <= 2 * PWM_MAX_US ? (width + 1U) >> 1 : 0;
    receiver_pulses[channel] = width;
    active &= channel > AUXILIARY || width != 0;  // SW3 is telemetry only
  }
  return active;
}

uint16_t get_raw_steering() { return receiver_pulses[STEERING]; }
uint16_t get_raw_throttle() { return receiver_pulses[THROTTLE]; }
uint16_t get_raw_takeover() { return receiver_pulses[TAKEOVER]; }

static uint8_t debug_channels;

void toggle_receiver_debug_channel(char key) {
  if (key >= '1' && key <= '7') debug_channels ^= _BV(key - '1');
}

bool begin_receiver_debug_channel(char key, bool &has_fields) {
  if (!(debug_channels & _BV(key - '1'))) return false;
  begin_debug_field(has_fields);
  return true;
}

void print_receiver_debug_number(PGM_P label, uint16_t pulse, int16_t value, uint8_t columns) {
  char text[24];
  if (is_tx_on()) {
    PGM_P format = columns == 4 ? PSTR("%S %4uus (%4d)") : PSTR("%S %4uus (%3d)");
    snprintf_P(text, sizeof(text), format, label, pulse, value);
  } else {
    snprintf_P(text, sizeof(text), PSTR("%S %4uus (N/A)"), label, pulse);
  }
  Serial.print(text);
}

void print_receiver_debug_switch(PGM_P label, uint16_t pulse, PGM_P value) {
  char text[24];
  snprintf_P(text, sizeof(text), PSTR("%S %4uus (%S)"), label, pulse, is_tx_on() ? value : PSTR("N/A"));
  Serial.print(text);
}
