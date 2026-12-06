#ifndef RECEIVER_PWM_H
#define RECEIVER_PWM_H

#include <stdint.h>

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

#endif
