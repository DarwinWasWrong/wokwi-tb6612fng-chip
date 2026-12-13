# TB6612FNG dual motor driver - Wokwi custom chip

Emulates the Toshiba **TB6612FNG** dual H-bridge, as on the common breakout
boards. Works with the [motor chip](https://github.com/DarwinWasWrong/wokwi-motor-chip)
(wire AO1/AO2 or BO1/BO2 to the motor's M1/M2).

## Use it in a Wokwi project

Add the chip to the `dependencies` in your project's `diagram.json`:

```json
"dependencies": {
  "chip-tb6612fng": "github:DarwinWasWrong/wokwi-tb6612fng-chip@1.0.0",
  "chip-motor": "github:DarwinWasWrong/wokwi-motor-chip@2.2.0"
}
```

then add a part of type `chip-tb6612fng` (and `chip-motor` parts for the motors).

## Pins

| Pin | |
|---|---|
| PWMA, AIN1, AIN2 | channel A speed (PWM) and direction |
| PWMB, BIN1, BIN2 | channel B speed (PWM) and direction |
| AO1, AO2 / BO1, BO2 | motor outputs |
| STBY | must be HIGH to run (LOW or unconnected = standby) |
| VM, VCC, GND | power (not checked by the simulation) |

All logic inputs have pull-downs, like the real chip.

## Truth table (per channel)

| IN1 | IN2 | PWM | Result |
|---|---|---|---|
| H | L | H | forward (CW): OUT1 driven |
| L | H | H | reverse (CCW): OUT2 driven |
| H | H | any | short brake (both outputs LOW) |
| H/L | L/H | L | short brake |
| L | L | any | stop: outputs off, motor coasts |
| STBY = L | | | standby: everything off |

With PWM the motor is driven during the high part of each cycle and
short-braked during the low part (the L298N coasts instead). PWM can come from
`analogWrite` / `ledc`, or the pin can be held HIGH / LOW with `digitalWrite`.

## Outputs

The outputs are analog levels: the driven output gives the average motor
voltage, `(supplyVoltage - voltageDrop) x duty`, and the other output 0 V. That
is what the motor chip measures. Brake, stop and standby give 0 V on both
outputs, so the motor chip shows them all as stopped (a TB6612 short brake
pulls both outputs LOW); the TB6612 chip's own display tells them apart.

## Controls

| Control | Range | Default |
|---|---|---|
| Motor supply VM (V) `supplyVoltage` | 2.5 - 13.5 | 12 |
| Bridge voltage drop (V) `voltageDrop` | 0 - 2 | 0.5 |

They can also be set in `diagram.json`, e.g. `"attrs": { "supplyVoltage": "9" }`.

With the motor chip at its default 12 V, full speed shows 96 % (11.5 V / 12 V).

## Display

The breakout board with:

- **STBY LED**: green = running, off = standby
- per channel an **LED and level bar**: green = forward, yellow = reverse,
  red = short brake, off = stop, blue = standby

## Example

The [example](example) folder has a complete project (`sketch.ino`, `diagram.json`): an Arduino Uno and two motor chips,
running through forward, reverse, PWM speeds, short brake, stop and standby.

## Credits

Written by Claude (Anthropic's AI model, using Claude Code), working with
Darwin WasWrong.
