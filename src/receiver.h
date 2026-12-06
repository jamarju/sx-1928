#ifndef RECEIVER_H
#define RECEIVER_H

#include <Arduino.h>

// Initialize the PWM receiver system
void setup_receiver();

// Raw pulse width functions (returns microseconds)
uint16_t get_raw_steering();       // Pin 48 - CH1
uint16_t get_raw_throttle();       // Pin 49 - Futaba CH3 / FlySky CH2
uint16_t get_raw_reverse();        // Futaba only - pin 2, CH5
uint16_t get_raw_takeover();       // Pin 3 - Futaba CH7 / FlySky CH3 (SW1)
uint16_t get_raw_max_throttle();   // FlySky only - pin 18, CH6 (VR1)

// Processed data functions
uint8_t get_steering();            // 0-255
int16_t get_throttle();            // Signed motor command (-255 to +255)
uint8_t get_max_throttle();        // Pedal speed limit (0-255)
bool is_throttle_neutral();        // Raw stick/trigger neutral, independent of speed limit
bool get_reverse();                // Futaba reverse switch; always false on FlySky
bool get_takeover();               // true = RC mode, false = kids mode
void process_receiver_command(char cmd);  // FlySky EEPROM calibration commands

// TX status - returns true only if all required control channels are active
bool is_tx_on();

#endif // RECEIVER_H
