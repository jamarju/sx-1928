#ifndef RECEIVER_COMMON_H
#define RECEIVER_COMMON_H

#include <Arduino.h>

// Control API implemented by the receiver selected at build time.
void setup_receiver();
void update_receiver();
bool is_tx_on();
uint8_t get_steering();
int16_t get_throttle();
uint8_t get_max_throttle();
bool ready_to_arm_rc();
bool get_takeover();  // true = RC mode, false = KID mode

// Shared capture and validated pulse snapshot.
enum PwmChannel {
  STEERING, THROTTLE, TAKEOVER, AUXILIARY,
#ifdef RX_FLYSKY
  SW3,
#endif
  CHANNEL_COUNT
};
extern uint16_t receiver_pulses[CHANNEL_COUNT];

void setup_pwm_receiver();
bool read_pwm_receiver();
uint16_t get_raw_steering();
uint16_t get_raw_throttle();
uint16_t get_raw_takeover();

// Shared serial telemetry formatting. Driver hooks choose keys and labels.
void toggle_receiver_debug_channel(char key);
bool begin_receiver_debug_channel(char key, bool &has_fields);
void print_receiver_debug_number(PGM_P label, uint16_t pulse, int16_t value, uint8_t columns = 3);
void print_receiver_debug_switch(PGM_P label, uint16_t pulse, PGM_P value);

#endif
