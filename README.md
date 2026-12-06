# SX-1928 alternative controller

![SX-1928](doc/img/sx1928.jpg)

Control board replacement for the SX-1928 ride-on car, aka "Clash" aka "Challenger" based on a **Robotdyn Mega 2560 Pro** Arduino board. It supports either a **Futaba R617FS** (default build) or a **FlySky FS-G7P+ / FS-R11P** receiver.

The original SX-1928 controller board had several shortcomings:

- **Limited speed control**: Only 2 fixed speed settings via on-board switch (or 3 from the RC transmitter)
- **Unsafe downhill speed**: Even the slowest setting is too fast on slopes
- **Sudden stops**: Car comes to a full stop too abruptly throwing children forward when releasing the pedal or the controller's throttle.
- **Poor steering control**: Basic on/off steering with no proportional control

I replaced the original controller with an Arduino Mega 2560 Pro and a Futaba R617FS receiver, and rewrote the firmware to fix the above issues and enhance the overall experience. Here are the main features:

- Fine-grained speed and steering control using the transmitter's analog sticks.
- Configurable acceleration/deceleration profiles prevent sudden speed changes.
- Kid/RC mode switching: the car can be controlled by the transmitter or by the kids using the pedal.
- Adjustable maximum pedal speed via the Futaba throttle stick or FlySky VR1 knob.
- RC arming procedure prevents the car from moving unless authorized by the parent.

# Firmware builds

The default PlatformIO environment retains the Futaba driver. Select the FlySky driver with the `RX_FLYSKY` build flag through its environment:

```sh
pio run -e megaatmega2560                  # Futaba
pio run -e megaatmega2560_flysky           # FlySky FS-G7P+ / FS-R11P
pio run -e megaatmega2560_flysky -t upload
```

Only one receiver driver is compiled into each firmware image.

## SimAVR integration tests

```sh
python3 test/simavr/run.py
```

This executes the production FlySky firmware in SimAVR, injects receiver PWM signals and checks arming, basic control, per-channel failsafe and TX recovery behavior against the control state, direction pins and `OCR2A/B`. See [test/README](test/README) for coverage and individual test selection.

With the wheels off the ground, guided hardware tests are available through:

```sh
uv run --script test/guided/run.py
```

The serial command `X` immediately latches emergency stop (zero drive and disabled steering) until the Arduino is reset.

# Hardware Setup

- Receiver: Futaba R617FS (7-channel PWM output), or FlySky FS-R11P with FS-G7P+
- Arduino: Robotdyn Mega 2560 Pro
- 100A DC motor drive module: https://aliexpress.com/item/1005005925917904.html
- 1x 24V 40A 4-pin automotive relay: https://www.amazon.es/dp/B0CJHQN6TY
- 1x 24V 40A 5-pin automotive relay: https://www.amazon.es/dp/B07MF5XJP9
- UBEC: Any 24V input, 5V output, 3A rated UBEC will do

Alternatively, 2x 24V 40A 5-pin relays can be used instead of 1x each.

# Electrical Setup

![Electrical Setup](schematic/mosterrak.png)

# Pin Mapping

## Receiver Input Pins

### Futaba R617FS

| Receiver Channel | Function      | Arduino Pin | Method           | Signal Type | Range/Logic |
|------------------|---------------|-------------|------------------|-------------|-------------|
| **CH1**          | Steering      | **Pin 48**  | Input Capture    | Analog      | 1100-1900μs → 0-255 |
| **CH3**          | Throttle      | **Pin 49**  | Input Capture    | Analog      | 1100-1900μs → 255-0 (inverted) |
| **CH5**          | Reverse       | **Pin 2**   | External Int     | Digital     | >1500μs = ON, ≤1500μs = OFF |
| **CH6**          | Wired, ignored | **Pin 18**  | Not read         | Analog      | Unused |
| **CH7**          | Takeover      | **Pin 3**   | External Int     | Digital     | <1600μs = RC, ≥1600μs = pedal |

### FlySky FS-R11P

| Receiver Channel | TX control | Function | Arduino Pin | Method |
|------------------|------------|----------|-------------|--------|
| **CH1** | Steering wheel | Steering | **Pin 48** | Timer5 Input Capture |
| **CH2** | Throttle trigger | Signed throttle, neutral = 0 | **Pin 49** | Timer4 Input Capture |
| **CH3** | SW1 | Out/off = RC; in/on = pedal | **Pin 3** | INT5 |
| **CH5** | SW3 | Optional diagnostics only | **Pin 2** | INT4 |
| **CH6** | VR1 | Maximum speed in RC and pedal modes | **Pin 18** | INT3 |

The trigger commands reverse directly below neutral. VR1 is intentionally inverted in the driver to match its physical speed-control direction. The last 16 μs of travel at the zero-speed end command zero in both modes. Acceleration and deceleration ramps still apply.

Press `5` at 115200 baud to toggle CH5 pulse-width display. CH1, CH2, CH3 and CH6 govern control, arming and failsafe.

## Motor Control Output Pins

### Drive Motor

| Function | Arduino Pin | AVR Pin | Timer/PWM | Notes |
|----------|-------------|---------|-----------|-------|
| **A1** | **Pin 22** | PA0 | - | Direction control bit 1 (digital) |
| **A2** | **Pin 23** | PA1 | - | Direction control bit 2 (digital) |
| **PA_PWM** | **Pin 10** | PB4 | Timer2 OC2A | Motor speed PWM (~3.9kHz Phase Correct) |

## Steering Motor

| Function | Arduino Pin | AVR Pin | Timer/PWM | Notes |
|----------|-------------|---------|-----------|-------|
| **B1** | **Pin 24** | PA2 | - | Direction control bit 1 (digital) |
| **B2** | **Pin 25** | PA3 | - | Direction control bit 2 (digital) |
| **PB_PWM** | **Pin 9** | PH6 | Timer2 OC2B | Steering PWM (~3.9kHz Phase Correct) |

## On-board Kid Controls

All switches are active-low: pins float when inactive and pull to GND when active, so they are read using digital inputs with internal pullups enabled. The direction switches (REV/FWD) and the speed selector are wired in series with the pedal, meaning the pedal must be pressed for them to register as active.

| Function | Arduino Pin | AVR Pin | Signal Type | Logic |
|----------|-------------|---------|-------------|-------|
| **REV Pedal** | **Pin 26** | PA4 | Digital | LOW = reverse (active low) |
| **FWD Pedal** | **Pin 27** | PA5 | Digital | LOW = forward (active low) |
| **Speed Select** | **Pin 28** | PA6 | Digital | Firmware applies half the speed limit when D28 is LOW |

# TX configuration

## Futaba T7C

This is the relevant configuration for the Futaba T7C transmitter.

- Hold `Mode/Page` 
  - `E.POINT`
    - Select `CH1`. Move the right stick left and right to set the steering end points between 1100 and 1900μs. Eg. left: 127%, right: 116%.
    - Select `CH3`. Move the left stick up and down to set the throttle end points between 1100 and 1900μs. Eg. up: 128%, down: 117%.
  - `REVERSE`: set all channels to normal `NOR`.
  - `TH-CUT`: you can assign one of the switches to cut the throttle to 0. Or just disable it by seeting it to `INH`.
  - `FAIL SAFE`: make throttle (CH3) go to 0 when the signal is lost: dial up to set `F/S`, then pull throttle stick down to 0, then push dial 1 sec to save the stick position as the failsafe position. Verify that it works by shutting down the transmitter and checking that the throttle goes to 0.

## FlySky FS-G7P+

Keep the default steering/throttle directions and endpoints.

- Press the center button to open the main menu.
  - `AUX.CH`
    - `CH3` → `SW1` for RC/pedal takeover.
    - `CH5` → `SW3` for optional diagnostics only.
    - `CH6` → `VR1` for the speed limit.
  - `RX SET`
    - `BIND SET`
      - `RF STD` → `ANT 2 WAY` so FlySky Assistant can see the receiver.
      - `OUTPUT` → a PWM mode such as `PWM/IBUS`.
      - `BINDING` → `START` with the wheels raised and the car off. Hold **BIND** on the receiver while powering on the car. Release when the LED flashes quickly. A solid LED confirms the bind.
    - `FAILSAFE`
      - `I-BUS/PPM/PWM` → `OFF` so pulses stop on signal loss.

To update the bound FS-R11P, connect the transmitter over USB and select **Receiver** in [FlySky Assistant](https://assistant.flyskytech.com/#/home).
Test TX power-off with the wheels raised after binding, updating firmware or changing receiver settings.

### FlySky EEPROM calibration

Documented defaults (900/1500/2100 μs) are used until calibration is saved. Calibration is explicit and only writes EEPROM after valid travel and neutral values are observed:

1. Support the car with its wheels off the ground and open the 115200 baud serial monitor.
2. Power on the TX and send `k`. The firmware holds the safe `WAIT_TX` state during calibration.
3. Move steering and throttle through their full travel in both directions, and VR1 through its full range.
4. Release steering and throttle so both are centered, then send `k` to validate and save. Send `K` instead to cancel.
5. Verify the printed values. Use debug keys `1`, `2`, `3` and `6` to inspect CH1, CH2, SW1 and VR1 respectively.

The saved values survive power cycles. Invalid or cancelled calibration retains the previous values. After calibration, turn VR1 fully down and verify zero drive with the wheels raised in both RC and pedal modes.

# Arming procedude

The car always starts in RC (remote control) mode and requires an arming sequence before it will respond to any controls:

1. **Power on transmitter** - Turn on the TX first
2. **Take control** - Switch B up (RC/takeover mode)
3. **Forward mode** - Switch G forward 
4. **Zero throttle** - Pull throttle stick fully down to 0
5. **Armed** - Car is now ready to drive

For FlySky, use SW1 out/off for RC and center the throttle trigger; there is no forward-switch step. Arming checks the raw trigger neutral even when VR1 is set to zero. After boot or TX signal recovery, this RC arming must complete before kid mode can be selected, even if SW1 was moved while the TX was off.

Once armed, you can control the car via RC or switch to kid control mode (Futaba Switch B down / FlySky SW1 in). The car will not move until this arming sequence is completed.


# State Machine

![State Machine](doc/img/mermaid-diagram-2025-11-18-002224.png)

See [state_machine.md](doc/state_machine.md) for the state machine diagram and descriptions.

# Safety features

- **Power relay**: the whole car is powered by a 24V 40A 5-pin automotive relay. Turning the switch off will cut power to the car entirely.
- **Power off back EMF brake**: another relay brakes the car by shorting the motor terminals when the power is turned off. 
  - Note the car does not have mechanical brakes! This is a simple electrical brake that uses the back EMF of the motors to brake the car and only works in relatively flat terrain.
- **Acceleration**: motors ramp up linearly to full speed in 5.0 seconds, and ramp down to 0 speed in 1.0 second to prevent passengers from being thrown forward/backward. Actual ramp rates are definable in `RAMP_UP_RATE` and `RAMP_DN_RATE`.
- **Reversing while moving**: if you accidentally or intentionally reverse while the car is moving, the car will first slow down to a full stop and then ramp up in the opposite direction.
- **Kid control disabled by default**: car starts in RC (takeover) mode after the TX is powered on and the arming sequence is completed. Only then can you switch to kid control mode turning switch B down.
- **Arming procedure**: the car won't move until the arming sequence is completed:
  - Turn switch B up to take over (RC mode).
  - Turn switch G forward (forward mode).
  - Pull throttle stick down to 0.
  - Arming is completed, now you can control the car with the transmitter or switch to kid control mode turning switch B down.
- **Signal loss**: the car stops if the receiver signal is lost.
  - FlySky: configure PWM failsafe `OFF` so channel pulses stop. The firmware requires steering, throttle, SW1 and VR1 activity and enters `WAIT_TX` after 100 ms without a complete pulse on any required channel. An invalid pulse width also enters `WAIT_TX`. The FS-R11P can emit neutral pulses during a cold start even with its LED slow-flashing; therefore SW1 values strictly between 1200 and 1800 μs are rejected instead of being interpreted as RC/KID. Test both cold start and TX power-off with the wheels off the ground.
  - Futaba: fail-safe mode must be configured in the transmitter as described above.
  - Note: The Futaba T7C / R617FS pair don't have a way to notify signal loss. When configured in fail-safe mode, they will simply pull the throttle to 0 and all other channels keep their last value.
- **Steering dead zone**: the steering stick has a dead zone around the center position to prevent motor movement when the stick is in the center position.
- **Steering hold**: the steering motor operates at a speed proportional to the stick position, i.e., the car turns faster the more you move the stick. However, since the steering motor lacks endstop switches or position feedback, the motor switches to "hold" mode after 2 seconds to prevent overheating and mechanical stress. In hold mode, the motor uses only 5% PWM power to maintain position without generating excessive heat.
