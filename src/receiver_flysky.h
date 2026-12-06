#ifndef RECEIVER_FLYSKY_H
#define RECEIVER_FLYSKY_H

#include "receiver_control.h"

uint16_t get_raw_max_throttle();
uint16_t get_raw_sw3();
void process_receiver_command(char cmd);

#endif
