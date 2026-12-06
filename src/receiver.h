#ifndef RECEIVER_H
#define RECEIVER_H

#include <Arduino.h>

void setup_receiver();
void update_receiver();  // Refresh the pulse snapshot before reading controls
bool is_tx_on();

uint16_t get_raw_steering();
uint16_t get_raw_throttle();
uint16_t get_raw_takeover();
#ifdef RX_FLYSKY
uint16_t get_raw_max_throttle();
uint16_t get_raw_sw3();
void process_receiver_command(char cmd);
#else
uint16_t get_raw_reverse();
bool get_reverse();
#endif

uint8_t get_steering();      // 0–255
int16_t get_throttle();      // Signed motor command
uint8_t get_max_throttle();  // Pedal speed limit
bool ready_to_arm_rc();      // Neutral throttle, plus forward selected on Futaba
bool get_takeover();         // true = RC mode, false = kid mode

#endif
