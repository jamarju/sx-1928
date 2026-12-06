# Mosterrak State Machine

This document describes the control state machine for the Mosterrak system.

## State Diagram

```mermaid
---
config:
  theme: 'default'
---
stateDiagram-v2
    [*] --> WAIT_TX: Boot

    WAIT_TX --> TX_ON: Valid signal and RC selected
    TX_ON --> WAIT_TX: Signal unavailable

    state TX_ON {
        direction LR
        [*] --> RC_MODE: Enter at RC arming
        RC_MODE --> KID_MODE: Select KID while switching to RC or driving in RC
        KID_MODE --> RC_MODE: Select RC and enter at RC switching

        state RC_MODE {
            SWITCHING_TO_REMOTE_CONTROL --> ARMING_REMOTE_CONTROL: Drive stopped
            ARMING_REMOTE_CONTROL --> REMOTE_CONTROL: Stopped, RC selected, throttle at rest
        }

        state KID_MODE {
            [*] --> SWITCHING_TO_KID_CONTROL
            SWITCHING_TO_KID_CONTROL --> ARMING_KID_CONTROL: Drive stopped
            ARMING_KID_CONTROL --> KID_CONTROL: Stopped and both pedals released
        }
    }
```

## State Descriptions

### WAIT_TX
- **Purpose**: Initial safe state, waiting for TX to be powered on. Drive ramps to zero, steering is disabled, and the system waits for four valid PWM channels.
- **Previous state/s**: 
  - Boot (initial state)
  - Any state (when TX signal is lost)
- **Transitions**:
  - Valid TX signal and RC selected → `ARMING_REMOTE_CONTROL`

### ARMING_REMOTE_CONTROL
- **Purpose**: Safety check before entering RC control mode. FlySky requires the trigger centered, even when VR1 is at zero. Futaba requires the throttle stick fully down and reverse off.
- **Previous state/s**:
  - `WAIT_TX` (valid TX signal and RC selected)
  - `SWITCHING_TO_REMOTE_CONTROL` (when motors fully stopped)
- **Transitions**:
  - Throttle at rest AND (Futaba only) reverse switch OFF AND drive stopped AND RC selected → `REMOTE_CONTROL`
  - Takeover switch changed to KID → remain in `ARMING_REMOTE_CONTROL` until RC arming completes
  - TX signal lost → `WAIT_TX`

### ARMING_KID_CONTROL
- **Purpose**: Safety check before entering kid control mode. System waits for both pedals to be in neutral position before allowing kid control.
- **Previous state/s**:
  - `SWITCHING_TO_KID_CONTROL` (when motors fully stopped)
- **Transitions**:
  - Forward pedal OFF AND reverse pedal OFF AND motors stopped AND takeover switch == KID → `KID_CONTROL`
  - Takeover switch changed to RC → `SWITCHING_TO_REMOTE_CONTROL`
  - TX signal lost → `WAIT_TX`

### SWITCHING_TO_REMOTE_CONTROL
- **Purpose**: Safe transition to RC mode by ramping motors down to zero first. Prevents sudden motor behavior when switching modes.
- **Previous state/s**:
  - `KID_CONTROL` (takeover switch changed to RC)
  - `ARMING_KID_CONTROL` (takeover switch changed to RC)
  - `SWITCHING_TO_KID_CONTROL` (takeover switch changed back to RC)
- **Transitions**:
  - Motors fully stopped (ramped_speed == 0) → `ARMING_REMOTE_CONTROL`
  - Takeover switch changed to KID → `SWITCHING_TO_KID_CONTROL`
  - TX signal lost → `WAIT_TX`

### SWITCHING_TO_KID_CONTROL
- **Purpose**: Safe transition to kid mode by ramping motors down to zero first. Prevents sudden motor behavior when switching modes.
- **Previous state/s**:
  - `REMOTE_CONTROL` (takeover switch changed to KID)
  - `SWITCHING_TO_REMOTE_CONTROL` (takeover switch changed back to KID)
- **Transitions**:
  - Motors fully stopped (ramped_speed == 0) → `ARMING_KID_CONTROL`
  - Takeover switch changed to RC → `SWITCHING_TO_REMOTE_CONTROL`
  - TX signal lost → `WAIT_TX`

### REMOTE_CONTROL
- **Purpose**: Active RC control operation. Operator has full control of throttle, reverse, and steering via the RC transmitter.
- **Previous state/s**:
  - `ARMING_REMOTE_CONTROL` (successfully armed)
- **Transitions**:
  - Takeover switch changed to KID → `SWITCHING_TO_KID_CONTROL`
  - TX signal lost → `WAIT_TX`

### KID_CONTROL
- **Purpose**: Active kid control operation. Kid has control via pedals (FWD/REV) and speed selector. Steering is controlled by RC transmitter (allows parent to steer). The receiver driver's speed-limit input sets maximum pedal speed: the Futaba throttle stick or FlySky VR1 knob. A zero limit commands zero speed.
- **Previous state/s**:
  - `ARMING_KID_CONTROL` (successfully armed)
- **Transitions**:
  - Takeover switch changed to RC → `SWITCHING_TO_REMOTE_CONTROL`
  - TX signal lost → `WAIT_TX`

## Common Transitions (Highest Priority)

These transitions override all state-specific transitions:

1. **TX Loss** (checked first): Any state → `WAIT_TX`
   - Condition: Any of the four required PWM inputs goes 100 ms without a complete pulse or reports an invalid pulse width. FlySky also rejects neutral SW1 pulses.
   - Motors immediately begin ramping down to 0

2. **Takeover Change** (checked second): Most states → `SWITCHING_TO_*`
   - Condition: Takeover switch position changes from previous loop
   - Direction: RC mode → `SWITCHING_TO_REMOTE_CONTROL`, KID mode → `SWITCHING_TO_KID_CONTROL`
   - Exceptions: Not checked in `WAIT_TX` or `ARMING_REMOTE_CONTROL`; RC arming must complete after boot/recovery before KID mode is allowed

## Safety Features

1. **Boot and recovery** start in `WAIT_TX` and require RC arming
2. **PWM validation** requires four complete, valid pulses updated within 100 ms
3. **Motor Ramping**: State changes that stop motors use ramping for smooth deceleration
4. **Arming Required**: Both control modes require specific safe input conditions before activation
5. **Switching States**: Mode changes always go through switching states to stop motors first
6. **TX Loss Priority**: TX signal loss takes absolute priority and immediately starts shutdown sequence
7. **Mode lock** requires the correct takeover switch position to arm. Steering is active only in RC and KID.
8. **Serial stop and calibration** set drive to zero and disable steering immediately. A serial stop stays latched until reset.
