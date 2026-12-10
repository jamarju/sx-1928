# Mosterrak state machine

## State diagram

```mermaid
stateDiagram-v2
    [*] --> WAIT_TX: Boot or reset
    WAIT_TX --> CONTROL: TX usable and RC selected
    CONTROL --> WAIT_TX: TX unusable

    CONTROL: Arming, switching and driving
    state CONTROL {
        [*] --> ARMING_REMOTE_CONTROL
        ARMING_REMOTE_CONTROL --> REMOTE_CONTROL: Drive zero, RC selected, RC ready
        REMOTE_CONTROL --> SWITCHING_TO_KID_CONTROL: Select KID
        SWITCHING_TO_KID_CONTROL --> ARMING_KID_CONTROL: Drive zero
        ARMING_KID_CONTROL --> KID_CONTROL: Drive zero and pedal released
        KID_CONTROL --> SWITCHING_TO_REMOTE_CONTROL: Select RC
        ARMING_KID_CONTROL --> SWITCHING_TO_REMOTE_CONTROL: Select RC
        SWITCHING_TO_KID_CONTROL --> SWITCHING_TO_REMOTE_CONTROL: Select RC
        SWITCHING_TO_REMOTE_CONTROL --> SWITCHING_TO_KID_CONTROL: Select KID
        SWITCHING_TO_REMOTE_CONTROL --> ARMING_REMOTE_CONTROL: Drive zero
    }
```

The outer group shares the `is_tx_on()` check. The seven named states inside and outside it are the values of [`ControlMode`](../src/main.h). The transitions follow [`loop()`](../src/main.cpp).

- **TX usability** requires four fresh, valid PWM inputs. Each required input times out after 100 ms without a complete pulse. FlySky also rejects neutral SW1 pulses and reports TX unusable while calibrating. An unusable TX takes priority over takeover changes and sends every control state to `WAIT_TX`. A usable TX with KID selected leaves `WAIT_TX` waiting for RC selection.
- **Takeover changes** take priority over the per-state checks. A change to RC or KID first selects that mode's switching state. If drive is already zero, that switching state advances to arming in the same loop iteration. In `ARMING_REMOTE_CONTROL`, changing the switch to KID leaves the state waiting for RC selection.
- **Drive zero** means the ramped drive command is zero. In `WAIT_TX`, switching and arming, the firmware targets zero drive and disables steering while it remains in those states.
- **RC ready** means the FlySky trigger is within 25 μs of its calibrated center, regardless of VR1, or the Futaba throttle command is zero with reverse off.
- **Pedal released** means both `FWD` and `REV` inputs are inactive. Both are wired through the same pedal, so releasing it satisfies this check in either direction lever position.
- **Emergency stop** immediately zeros drive and disables steering. While latched, the loop skips state transitions until reset. Starting FlySky calibration also zeros drive and disables steering immediately and holds the machine in `WAIT_TX` until calibration ends.

## RC and KID drive control

| Armed state | Drive magnitude and direction |
| --- | --- |
| `REMOTE_CONTROL` | Futaba uses the transmitter throttle stick and reverse switch. FlySky uses the signed transmitter trigger, with VR1 limiting its maximum magnitude. |
| `KID_CONTROL` | Exactly one direction input (`FWD` or `REV`) must be active. It selects forward or reverse, using the transmitter's speed limit (Futaba throttle stick or FlySky VR1). The onboard low-speed selector halves that limit. If both inputs are active or both are inactive, drive ramps toward zero. |

The transmitter controls steering in both armed states. Both use the same drive ramping and receiver-validity checks.
