#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

extern "C" {
#include "sim_avr.h"
#include "sim_cycle_timers.h"
#include "avr_ioport.h"
#include "avr_uart.h"
#include "sim_io.h"
#include "sim_irq.h"
}

namespace {

constexpr uint32_t CPU_HZ = 16000000UL;
constexpr uint32_t PWM_PERIOD_US = 20000;
constexpr uint8_t PORTA_ADDR = 0x22;
constexpr uint8_t OCR2A_ADDR = 0xB3;
constexpr uint8_t OCR2B_ADDR = 0xB4;

struct PwmChannel {
  avr_t *avr = nullptr;
  avr_irq_t *irq = nullptr;
  uint32_t high_us = 1500;
  bool active = false;
  bool level = false;

  static avr_cycle_count_t edge_callback(avr_t *avr, avr_cycle_count_t when, void *param) {
    (void)when;
    PwmChannel *channel = static_cast<PwmChannel *>(param);
    if (!channel->active) return 0;
    channel->level = !channel->level;
    avr_raise_irq(channel->irq, channel->level);
    uint32_t delay = channel->level ? channel->high_us : PWM_PERIOD_US - channel->high_us;
    avr_cycle_timer_register_usec(avr, delay, edge_callback, channel);
    return 0;
  }

  void start() {
    if (active) return;
    active = true;
    level = false;
    avr_raise_irq(irq, 0);
    avr_cycle_timer_register_usec(avr, 1, edge_callback, this);
  }

  void stop() {
    active = false;
    level = false;
    avr_raise_irq(irq, 0);
  }

  void rising_only() {
    stop();
    avr_raise_irq(irq, 1);
  }
};

struct Failure : std::runtime_error {
  explicit Failure(const std::string &message) : std::runtime_error(message) {}
};

std::vector<uint8_t> load_hex(const char *path) {
  std::ifstream input(path);
  if (!input) throw Failure(std::string("Cannot load ") + path);
  std::vector<uint8_t> image;
  uint32_t base = 0;
  std::string line;
  while (std::getline(input, line)) {
    if (line.empty() || line[0] != ':') continue;
    auto byte_at = [&](size_t index) {
      return static_cast<uint8_t>(std::stoul(line.substr(index, 2), nullptr, 16));
    };
    uint8_t count = byte_at(1), type = byte_at(7);
    uint16_t address = static_cast<uint16_t>(std::stoul(line.substr(3, 4), nullptr, 16));
    if (type == 1) break;
    if (type == 4) {
      base = static_cast<uint32_t>(std::stoul(line.substr(9, 4), nullptr, 16)) << 16;
      continue;
    }
    if (type != 0) continue;
    uint32_t destination = base + address;
    if (image.size() < destination + count) image.resize(destination + count, 0xFF);
    for (uint8_t i = 0; i < count; ++i) image[destination + i] = byte_at(9 + i * 2);
  }
  if (image.empty()) throw Failure(std::string("No code found in ") + path);
  return image;
}

class Simulation {
 public:
  Simulation(const char *hex_file, uint16_t control_mode_addr,
             std::array<uint16_t, 4> raw_addresses = {0, 0, 0, 0})
      : control_mode_addr_(control_mode_addr), raw_addresses_(raw_addresses) {
    avr = avr_make_mcu_by_name("atmega2560");
    if (!avr) throw Failure("SimAVR does not support atmega2560");
    avr->frequency = CPU_HZ;
    avr->log = LOG_NONE;
    avr->options.no_pullups = 1;  // Test inputs are driven explicitly, including active-low pedals
    if (avr_init(avr) != 0) throw Failure("avr_init failed");
    uint32_t uart_flags = 0;
    avr_ioctl(avr, AVR_IOCTL_UART_SET_FLAGS('0'), &uart_flags);
    avr_irq_register_notify(avr_io_getirq(avr, AVR_IOCTL_UART_GETIRQ('0'), UART_IRQ_OUTPUT),
                            [](avr_irq_t *, uint32_t value, void *output) {
                              static_cast<std::string *>(output)->push_back(static_cast<char>(value));
                            }, &serial_output_);

    std::vector<uint8_t> code = load_hex(hex_file);
    avr_loadcode(avr, code.data(), code.size(), 0);
    avr->codeend = code.size();

    channels_[STEERING].avr = avr;
    channels_[STEERING].irq = avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ('L'), 1);
    channels_[THROTTLE].avr = avr;
    channels_[THROTTLE].irq = avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ('L'), 0);
    channels_[TAKEOVER].avr = avr;
    channels_[TAKEOVER].irq = avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ('E'), 5);
    channels_[SPEED].avr = avr;
    channels_[SPEED].irq = avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ('D'), 3);
    channels_[SW3].avr = avr;
    channels_[SW3].irq = avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ('E'), 4);
    for (PwmChannel &channel : channels_) {
      if (!channel.irq) throw Failure("Cannot resolve receiver pin IRQ");
    }
    pedal(true, false);
    pedal(false, false);
    avr_raise_irq(avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ('A'), 6), 1);
  }

  ~Simulation() {
    avr_terminate(avr);
    free(avr->flash);
    free(avr->data);
    free(avr);
  }

  enum Channel { STEERING, THROTTLE, TAKEOVER, SPEED, SW3 };
  enum State { WAIT_TX = 0, ARM_RC = 1, ARM_KID = 2, SWITCH_RC = 3, SWITCH_KID = 4, RC = 5, KID = 6 };

  void run_ms(uint32_t duration_ms) {
    uint64_t target = avr->cycle + (uint64_t)duration_ms * (CPU_HZ / 1000);
    while (avr->cycle < target && avr->state != cpu_Crashed && avr->state != cpu_Done) {
      avr_run(avr);
    }
    if (avr->state == cpu_Crashed || avr->state == cpu_Done) {
      throw Failure("Firmware stopped or crashed in SimAVR");
    }
  }

  void set(Channel channel, uint16_t pulse_us) { channels_[channel].high_us = pulse_us; }
  uint16_t raw(Channel channel) const {
    uint16_t address = raw_addresses_[channel];
    if (!address) throw Failure("Raw pulse symbol address not provided");
    return avr_core_watch_read(avr, address) | (avr_core_watch_read(avr, address + 1) << 8);
  }
  void start(Channel channel) { channels_[channel].start(); }
  void stop(Channel channel) { channels_[channel].stop(); }
  void rising_only(Channel channel) { channels_[channel].rising_only(); }

  void use_futaba_reverse_pin() {
    channels_[SPEED].irq = avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ('E'), 4);
  }

  void serial(char command) {
    avr_raise_irq(avr_io_getirq(avr, AVR_IOCTL_UART_GETIRQ('0'), UART_IRQ_INPUT), command);
  }

  const std::string &serial_output() const { return serial_output_; }

  void start_all() {
    for (int channel = STEERING; channel <= SPEED; ++channel) channels_[channel].start();
  }

  void stop_all() {
    for (int channel = STEERING; channel <= SPEED; ++channel) channels_[channel].stop();
  }

  void pedal(bool forward, bool pressed) {
    int pin = forward ? 5 : 4;  // D27/PA5 forward, D26/PA4 reverse
    avr_irq_t *irq = avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ('A'), pin);
    avr_raise_irq(irq, pressed ? 0 : 1);
  }

  uint8_t state() const { return avr->data[control_mode_addr_]; }
  uint8_t porta() const { return avr_core_watch_read(avr, PORTA_ADDR); }
  uint8_t drive_pwm() const { return avr_core_watch_read(avr, OCR2A_ADDR); }
  uint8_t steering_pwm() const { return avr_core_watch_read(avr, OCR2B_ADDR); }

  std::string snapshot() const {
    char buffer[160];
    snprintf(buffer, sizeof(buffer), "state=%s OCR2A=%u OCR2B=%u A1=%u A2=%u B1=%u B2=%u",
             state_name(state()), drive_pwm(), steering_pwm(), (porta() >> 0) & 1,
             (porta() >> 1) & 1, (porta() >> 2) & 1, (porta() >> 3) & 1);
    return buffer;
  }

  static const char *state_name(uint8_t value) {
    static const char *names[] = {"WAIT_TX", "ARM_RC", "ARM_KID", "SWITCH_RC", "SWITCH_KID", "RC", "KID"};
    return value < 7 ? names[value] : "UNKNOWN";
  }

 private:
  avr_t *avr = nullptr;
  uint16_t control_mode_addr_;
  std::array<uint16_t, 4> raw_addresses_;
  PwmChannel channels_[5];
  std::string serial_output_;
};

void expect_state(Simulation &sim, uint8_t expected) {
  if (sim.state() != expected) {
    throw Failure(std::string("expected state ") + Simulation::state_name(expected) + ", got " +
                  Simulation::state_name(sim.state()) + " | " + sim.snapshot());
  }
}

void expect_stopped(Simulation &sim) {
  if (sim.drive_pwm() != 0) {
    throw Failure("expected OCR2A=0, got " + std::to_string(sim.drive_pwm()) + " | " + sim.snapshot());
  }
}

void expect_steering_disabled(Simulation &sim) {
  uint8_t direction = (sim.porta() >> 2) & 3;
  if (direction != 3 || sim.steering_pwm() != 255) {
    throw Failure("expected steering disabled (B1=B2=1, OCR2B=255) | " + sim.snapshot());
  }
}

void expect_debug_output(Simulation &sim, char key, const char *expected) {
  size_t before = sim.serial_output().size();
  sim.serial(key);
  sim.run_ms(150);
  if (sim.serial_output().find(expected, before) == std::string::npos) {
    throw Failure(std::string("expected debug output containing ") + expected + " | " + sim.serial_output().substr(before));
  }
}

void boot(Simulation &sim) {
  sim.run_ms(50);
  expect_state(sim, Simulation::WAIT_TX);
  expect_stopped(sim);
}

void apply_neutral_rc(Simulation &sim) {
  sim.set(Simulation::STEERING, 1500);
  sim.set(Simulation::THROTTLE, 1500);
  sim.set(Simulation::TAKEOVER, 1000);
  sim.set(Simulation::SPEED, 900);  // Inverted VR1: full speed
}

void arm_rc(Simulation &sim) {
  boot(sim);
  apply_neutral_rc(sim);
  sim.start_all();
  sim.run_ms(100);
  expect_state(sim, Simulation::RC);
  expect_stopped(sim);
}

void test_control_forward(Simulation &sim) {
  arm_rc(sim);
  sim.set(Simulation::THROTTLE, 2100);
  sim.run_ms(200);
  if (sim.drive_pwm() == 0 || (sim.porta() & 3) != 1) {
    throw Failure("expected forward drive (A1=1,A2=0,OCR2A>0) | " + sim.snapshot());
  }
}

void test_control_reverse(Simulation &sim) {
  arm_rc(sim);
  sim.set(Simulation::THROTTLE, 900);
  sim.run_ms(200);
  if (sim.drive_pwm() == 0 || (sim.porta() & 3) != 2) {
    throw Failure("expected reverse drive (A1=0,A2=1,OCR2A>0) | " + sim.snapshot());
  }
}

void test_control_left(Simulation &sim) {
  arm_rc(sim);
  sim.set(Simulation::STEERING, 900);
  sim.run_ms(50);
  if (((sim.porta() >> 2) & 3) != 2 || sim.steering_pwm() != 254) {
    throw Failure("expected left steering (B1=0,B2=1,OCR2B=254) | " + sim.snapshot());
  }
}

void test_control_right(Simulation &sim) {
  arm_rc(sim);
  sim.set(Simulation::STEERING, 2100);
  sim.run_ms(50);
  if (((sim.porta() >> 2) & 3) != 1 || sim.steering_pwm() != 254) {
    throw Failure("expected right steering (B1=1,B2=0,OCR2B=254) | " + sim.snapshot());
  }
}

void arming_throttle(Simulation &sim, uint16_t throttle) {
  boot(sim);
  apply_neutral_rc(sim);
  sim.set(Simulation::THROTTLE, throttle);
  sim.start_all();
  sim.run_ms(150);
  expect_state(sim, Simulation::ARM_RC);
  expect_stopped(sim);
}

void test_arming_throttle_forward(Simulation &sim) { arming_throttle(sim, 2100); }
void test_arming_throttle_reverse(Simulation &sim) { arming_throttle(sim, 900); }

void test_arming_rc_required_before_kid(Simulation &sim) {
  boot(sim);
  apply_neutral_rc(sim);
  sim.set(Simulation::THROTTLE, 2100);
  sim.start_all();
  sim.run_ms(100);
  expect_state(sim, Simulation::ARM_RC);

  sim.set(Simulation::TAKEOVER, 2000);
  sim.run_ms(1200);
  expect_state(sim, Simulation::ARM_RC);
  expect_stopped(sim);
}

void test_arming_kid_selected(Simulation &sim) {
  boot(sim);
  apply_neutral_rc(sim);
  sim.set(Simulation::TAKEOVER, 2000);
  sim.start_all();
  sim.run_ms(150);
  expect_state(sim, Simulation::WAIT_TX);
  expect_stopped(sim);
}

void test_startup_neutral_sw1_rejected(Simulation &sim) {
  boot(sim);
  apply_neutral_rc(sim);
  sim.set(Simulation::TAKEOVER, 1500);
  sim.start_all();
  sim.run_ms(200);
  expect_state(sim, Simulation::WAIT_TX);
  expect_stopped(sim);

  sim.set(Simulation::TAKEOVER, 1000);
  sim.run_ms(100);
  expect_state(sim, Simulation::RC);
  expect_stopped(sim);
}

void test_arming_zero_limit(Simulation &sim) {
  boot(sim);
  apply_neutral_rc(sim);
  sim.set(Simulation::SPEED, 2092);  // Inverted VR1 at zero with an 8 us measurement error
  sim.set(Simulation::THROTTLE, 2100);
  sim.start_all();
  sim.run_ms(150);
  expect_state(sim, Simulation::ARM_RC);
  expect_stopped(sim);

  sim.set(Simulation::THROTTLE, 1500);
  sim.run_ms(50);
  expect_state(sim, Simulation::RC);
  sim.set(Simulation::THROTTLE, 2100);
  sim.run_ms(200);
  expect_stopped(sim);

  sim.set(Simulation::TAKEOVER, 2000);
  sim.run_ms(50);
  expect_state(sim, Simulation::KID);
  sim.pedal(true, true);
  sim.run_ms(200);
  expect_stopped(sim);
}

void test_arming_kid_pedal_blocked(Simulation &sim) {
  arm_rc(sim);
  for (bool forward : {true, false}) {
    sim.pedal(forward, true);
    sim.set(Simulation::TAKEOVER, 2000);
    sim.run_ms(1200);
    expect_state(sim, Simulation::ARM_KID);
    expect_stopped(sim);

    sim.pedal(forward, false);
    sim.run_ms(50);
    expect_state(sim, Simulation::KID);
    expect_stopped(sim);

    sim.set(Simulation::TAKEOVER, 1000);
    sim.run_ms(100);
    expect_state(sim, Simulation::RC);
  }
}

void failsafe_channel(Simulation &sim, Simulation::Channel channel) {
  arm_rc(sim);
  sim.set(Simulation::THROTTLE, 2100);
  sim.set(Simulation::STEERING, 2100);
  sim.run_ms(200);
  sim.stop(channel);
  sim.run_ms(110);
  expect_state(sim, Simulation::WAIT_TX);
  expect_steering_disabled(sim);
  sim.run_ms(1100);
  expect_stopped(sim);
}

void test_failsafe_ch1(Simulation &sim) { failsafe_channel(sim, Simulation::STEERING); }
void test_failsafe_ch2(Simulation &sim) { failsafe_channel(sim, Simulation::THROTTLE); }
void test_failsafe_ch3(Simulation &sim) { failsafe_channel(sim, Simulation::TAKEOVER); }
void test_failsafe_ch6(Simulation &sim) { failsafe_channel(sim, Simulation::SPEED); }

void test_recovery_kid_requires_rc(Simulation &sim) {
  arm_rc(sim);
  sim.set(Simulation::THROTTLE, 2100);
  sim.run_ms(200);
  sim.stop_all();
  sim.run_ms(1200);
  expect_state(sim, Simulation::WAIT_TX);
  expect_stopped(sim);

  sim.set(Simulation::THROTTLE, 1500);
  sim.set(Simulation::TAKEOVER, 2000);
  sim.pedal(true, true);
  sim.start_all();
  sim.run_ms(200);
  if (sim.state() != Simulation::WAIT_TX && sim.state() != Simulation::ARM_RC) {
    throw Failure("expected WAIT_TX/ARM_RC after KID recovery | " + sim.snapshot());
  }
  expect_stopped(sim);

  sim.set(Simulation::TAKEOVER, 1000);
  sim.run_ms(100);
  expect_state(sim, Simulation::RC);
  sim.set(Simulation::TAKEOVER, 2000);
  sim.run_ms(1200);
  expect_state(sim, Simulation::ARM_KID);
  expect_stopped(sim);
}

void test_recovery_incomplete_pulses(Simulation &sim) {
  arm_rc(sim);
  sim.stop_all();
  sim.run_ms(150);
  expect_state(sim, Simulation::WAIT_TX);

  sim.set(Simulation::TAKEOVER, 2000);
  for (int channel = Simulation::STEERING; channel <= Simulation::SPEED; ++channel) {
    sim.rising_only(static_cast<Simulation::Channel>(channel));
  }
  sim.run_ms(50);
  expect_state(sim, Simulation::WAIT_TX);
  expect_stopped(sim);
}

void test_invalid_pulse_rejected(Simulation &sim) {
  arm_rc(sim);
  sim.set(Simulation::THROTTLE, 2600);
  sim.run_ms(50);
  expect_state(sim, Simulation::WAIT_TX);
  expect_stopped(sim);

  // The next pulse wraps the 16-bit counter and would appear to be a valid width.
  sim.rising_only(Simulation::THROTTLE);
  sim.run_ms(34);
  sim.stop(Simulation::THROTTLE);
  sim.run_ms(30);
  expect_state(sim, Simulation::WAIT_TX);
  expect_stopped(sim);

  sim.set(Simulation::THROTTLE, 1500);
  sim.start(Simulation::THROTTLE);
  sim.run_ms(40);
  expect_state(sim, Simulation::RC);
  expect_stopped(sim);
}

void test_steering_disabled_during_arming(Simulation &sim) {
  arm_rc(sim);
  sim.set(Simulation::STEERING, 2100);
  sim.run_ms(50);
  if (sim.steering_pwm() != 254) throw Failure("expected active steering before switching");

  sim.pedal(true, true);
  sim.set(Simulation::TAKEOVER, 2000);
  sim.run_ms(50);
  expect_state(sim, Simulation::ARM_KID);
  expect_steering_disabled(sim);
}

void test_kid_conflicting_pedals(Simulation &sim) {
  arm_rc(sim);
  sim.set(Simulation::TAKEOVER, 2000);
  sim.run_ms(50);
  expect_state(sim, Simulation::KID);
  sim.pedal(true, true);
  sim.pedal(false, true);
  sim.run_ms(200);
  expect_stopped(sim);
}

void test_serial_stop_and_calibration(Simulation &sim) {
  arm_rc(sim);
  sim.set(Simulation::THROTTLE, 2100);
  sim.set(Simulation::STEERING, 2100);
  sim.run_ms(250);
  if (sim.drive_pwm() == 0) throw Failure("expected active drive before calibration");

  sim.serial('k');
  sim.run_ms(35);
  expect_state(sim, Simulation::WAIT_TX);
  expect_stopped(sim);
  expect_steering_disabled(sim);

  sim.serial('K');
  sim.run_ms(50);
  expect_state(sim, Simulation::ARM_RC);
  expect_stopped(sim);

  sim.set(Simulation::THROTTLE, 1500);
  sim.run_ms(50);
  expect_state(sim, Simulation::RC);
  sim.set(Simulation::THROTTLE, 2100);
  sim.run_ms(250);
  if (sim.drive_pwm() == 0) throw Failure("expected active drive before X");

  sim.serial('X');
  sim.run_ms(10);
  expect_stopped(sim);
  expect_steering_disabled(sim);
  sim.run_ms(600);
  expect_stopped(sim);
  expect_steering_disabled(sim);
}

void test_futaba_controls(Simulation &sim) {
  sim.use_futaba_reverse_pin();
  boot(sim);
  apply_neutral_rc(sim);
  sim.set(Simulation::THROTTLE, 1900);
  sim.set(Simulation::SPEED, 1900);  // CH5 reverse switch on
  sim.start_all();
  sim.run_ms(100);
  expect_state(sim, Simulation::ARM_RC);
  expect_stopped(sim);

  expect_debug_output(sim, 'h', "5 - Toggle CH5 (reverse) receiver info");
  expect_debug_output(sim, '5', "5:REV   ");
  size_t reverse_label = sim.serial_output().rfind("5:REV");
  unsigned reverse_pulse;
  char reverse_state[4];
  if (std::sscanf(sim.serial_output().c_str() + reverse_label, "5:REV %uus (%3s", &reverse_pulse, reverse_state) != 2 ||
      abs((int)reverse_pulse - 1900) > 16 || std::strcmp(reverse_state, "ON") != 0) {
    throw Failure("expected Futaba reverse diagnostics to show ON");
  }
  sim.serial('5');

  sim.set(Simulation::SPEED, 1100);
  sim.run_ms(50);
  expect_state(sim, Simulation::RC);
  sim.set(Simulation::THROTTLE, 1100);
  sim.run_ms(200);
  if (sim.drive_pwm() == 0 || (sim.porta() & 3) != 1) throw Failure("expected Futaba forward drive");

  sim.set(Simulation::THROTTLE, 1900);
  sim.set(Simulation::TAKEOVER, 1900);
  sim.run_ms(500);
  expect_state(sim, Simulation::KID);
  sim.pedal(true, true);
  sim.run_ms(150);
  expect_stopped(sim);
  sim.set(Simulation::THROTTLE, 1100);
  sim.run_ms(200);
  if (sim.drive_pwm() == 0 || (sim.porta() & 3) != 1) throw Failure("expected Futaba pedal drive");

  sim.stop(Simulation::THROTTLE);
  sim.run_ms(150);
  expect_state(sim, Simulation::WAIT_TX);
  expect_steering_disabled(sim);
  expect_stopped(sim);
}

void test_sw3_telemetry_only(Simulation &sim) {
  arm_rc(sim);
  expect_debug_output(sim, 'h', "6 - Toggle CH6 (VR1/speed limit) receiver info");
  expect_debug_output(sim, 'c', "C:RC");
  expect_debug_output(sim, '6', "C:RC      | 6:VR1 ");
  size_t vr1_label = sim.serial_output().rfind("6:VR1");
  unsigned vr1_pulse, speed_limit;
  if (std::sscanf(sim.serial_output().c_str() + vr1_label, "6:VR1 %uus (%u)", &vr1_pulse, &speed_limit) != 2 ||
      abs((int)vr1_pulse - 900) > 16 || speed_limit < 250 || speed_limit > 254) {
    throw Failure("expected VR1 diagnostics with a valid pulse and speed limit");
  }
  for (char key : {'c', '6'}) {
    sim.serial(key);
    sim.run_ms(10);
  }

  sim.serial('5');
  sim.run_ms(110);
  if (sim.serial_output().find("5:SW3   N/A") == std::string::npos) {
    throw Failure("debug key 5 should report SW3 without signal");
  }

  sim.start(Simulation::SW3);
  for (uint16_t pulse : {1000, 1500, 2000}) {
    size_t before = sim.serial_output().size();
    sim.set(Simulation::SW3, pulse);
    sim.run_ms(220);
    const std::string &output = sim.serial_output();
    size_t label = output.rfind("5:SW3");
    unsigned measured;
    if (label == std::string::npos || label < before ||
        std::sscanf(output.c_str() + label, "5:SW3 %u", &measured) != 1 ||
        abs((int)measured - pulse) > 16) {
      throw Failure("expected SW3 pulse near " + std::to_string(pulse) + " us | " + output.substr(before));
    }
    expect_state(sim, Simulation::RC);
    expect_stopped(sim);
    expect_steering_disabled(sim);
  }

  sim.stop(Simulation::SW3);
  size_t before = sim.serial_output().size();
  sim.run_ms(220);
  if (sim.serial_output().find("5:SW3   N/A", before) == std::string::npos) {
    throw Failure("debug should report loss of SW3");
  }
  expect_state(sim, Simulation::RC);

  sim.serial('5');
  sim.run_ms(20);
  before = sim.serial_output().size();
  sim.start(Simulation::SW3);
  sim.stop(Simulation::THROTTLE);
  sim.run_ms(220);
  expect_state(sim, Simulation::WAIT_TX);
  if (sim.serial_output().find("5:SW3", before) != std::string::npos) {
    throw Failure("debug key 5 should toggle SW3 output off");
  }
}

void test_measurement_clean_pwm(Simulation &sim) {
  arm_rc(sim);
  sim.set(Simulation::SPEED, 1500);
  std::array<uint16_t, 4> expected = {1500, 1500, 1000, 1500};
  std::array<uint16_t, 4> minimum = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
  std::array<uint16_t, 4> maximum = {0, 0, 0, 0};
  for (int sample = 0; sample < 100; ++sample) {
    sim.run_ms(20);
    for (int channel = Simulation::STEERING; channel <= Simulation::SPEED; ++channel) {
      uint16_t pulse = sim.raw(static_cast<Simulation::Channel>(channel));
      minimum[channel] = std::min(minimum[channel], pulse);
      maximum[channel] = std::max(maximum[channel], pulse);
    }
  }
  const char *names[] = {"steering", "throttle", "takeover", "speed"};
  std::string report;
  for (int channel = 0; channel < 4; ++channel) {
    char line[100];
    snprintf(line, sizeof(line), "%s=%u..%uus(expected %u) ", names[channel], minimum[channel],
             maximum[channel], expected[channel]);
    report += line;
  }
  std::printf("MEASURE %s\n", report.c_str());
  for (int channel = 0; channel < 4; ++channel) {
    uint16_t jitter = maximum[channel] - minimum[channel];
    uint16_t tolerance = channel <= Simulation::THROTTLE ? 1 : 16;
    if (jitter > tolerance || expected[channel] < minimum[channel] || expected[channel] > maximum[channel]) {
      throw Failure("unexpected PWM measurement error | " + report);
    }
  }
}

struct TestCase {
  const char *name;
  std::function<void(Simulation &)> run;
};

const std::vector<TestCase> &tests() {
  static const std::vector<TestCase> cases = {
      {"control_forward", test_control_forward},
      {"control_reverse", test_control_reverse},
      {"control_left", test_control_left},
      {"control_right", test_control_right},
      {"arming_throttle_forward", test_arming_throttle_forward},
      {"arming_throttle_reverse", test_arming_throttle_reverse},
      {"arming_rc_required_before_kid", test_arming_rc_required_before_kid},
      {"arming_kid_selected", test_arming_kid_selected},
      {"startup_neutral_sw1_rejected", test_startup_neutral_sw1_rejected},
      {"arming_zero_limit", test_arming_zero_limit},
      {"arming_kid_pedal_blocked", test_arming_kid_pedal_blocked},
      {"failsafe_ch1", test_failsafe_ch1},
      {"failsafe_ch2", test_failsafe_ch2},
      {"failsafe_ch3", test_failsafe_ch3},
      {"failsafe_ch6", test_failsafe_ch6},
      {"recovery_kid_requires_rc", test_recovery_kid_requires_rc},
      {"recovery_incomplete_pulses", test_recovery_incomplete_pulses},
      {"invalid_pulse_rejected", test_invalid_pulse_rejected},
      {"steering_disabled_during_arming", test_steering_disabled_during_arming},
      {"kid_conflicting_pedals", test_kid_conflicting_pedals},
      {"serial_stop_and_calibration", test_serial_stop_and_calibration},
      {"sw3_telemetry_only", test_sw3_telemetry_only},
      {"measurement_clean_pwm", test_measurement_clean_pwm},
      {"futaba_controls", test_futaba_controls},
  };
  return cases;
}

}  // namespace

int main(int argc, char **argv) {
  if (argc == 2 && std::strcmp(argv[1], "--list") == 0) {
    for (const TestCase &test : tests()) std::printf("%s\n", test.name);
    return 0;
  }
  if (argc != 4 && argc != 8) {
    std::fprintf(stderr, "Usage: sim_runner firmware.hex control_mode_addr test_name [raw_addresses...]|--list\n");
    return 2;
  }

  const std::string requested = argv[3];
  for (const TestCase &test : tests()) {
    if (requested != test.name) continue;
    try {
      auto data_address = [](const char *text) {
        uint32_t address = std::strtoul(text, nullptr, 0);
        if (address >= 0x800000) address -= 0x800000;
        return static_cast<uint16_t>(address);
      };
      std::array<uint16_t, 4> raw_addresses = {0, 0, 0, 0};
      if (argc == 8) {
        for (int channel = 0; channel < 4; ++channel) raw_addresses[channel] = data_address(argv[channel + 4]);
      }
      Simulation sim(argv[1], data_address(argv[2]), raw_addresses);
      test.run(sim);
      std::printf("PASS %s | %s\n", test.name, sim.snapshot().c_str());
      return 0;
    } catch (const std::exception &error) {
      std::printf("FAIL %s | %s\n", test.name, error.what());
      return 1;
    }
  }

  std::fprintf(stderr, "Unknown test: %s\n", requested.c_str());
  return 2;
}
