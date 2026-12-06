#ifndef RECEIVER_H
#define RECEIVER_H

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

// Capture slots are named for Arduino pins, independent of receiver channels.
enum PwmInput {
  PWM_D48, PWM_D49, PWM_D3, PWM_D2, PWM_D18, PWM_INPUT_COUNT
};
extern uint16_t receiver_pulses[PWM_INPUT_COUNT];

void setup_pwm_receiver(uint8_t extra_interrupts);
bool read_pwm_receiver(PwmInput required_aux);
uint16_t get_raw_steering();
uint16_t get_raw_throttle();
uint16_t get_raw_takeover();

// Shared serial telemetry formatting. Driver hooks choose keys and labels.
void toggle_receiver_debug_channel(char key);
bool begin_receiver_debug_channel(char key, bool &has_fields);
void print_receiver_debug_number(PGM_P label, uint16_t pulse, int16_t value, uint8_t columns = 3);
void print_receiver_debug_switch(PGM_P label, uint16_t pulse, PGM_P value);

#endif
