# Wi-Fi Robot Car

An ESP32 robot car that accepts movement commands from an Android tablet over
UDP. The tablet joins the car's password-protected `RobotCar` hotspot and sends
commands to `192.168.4.1:4210`. The firmware accepts one controller at a time
and stops both motors after 250 ms without a fresh command.

## Firmware

The PlatformIO project is in [firmware/](firmware/). Build and flash it from
the repository root:

```sh
cd firmware
pio run -e esp32dev
pio run -e esp32dev -t upload
pio device monitor -b 115200
```

Set the hotspot password with `controlApPassword` in
[firmware/src/main.cpp](firmware/src/main.cpp) before flashing.

## Android controller

The [Android app plan](firmware/codex/APP_PLAN.txt) covers the UDP command
format, session handshake, and steps to build and test the Kotlin Multiplatform
controller. It includes the hardware setup and a wheels-lifted bench test.

## Hardware

| Component | Details |
| --- | --- |
| Microcontroller | ESP32 DevKitC |
| Motor driver | TB6612FNG dual motor driver |
| Motors | Four DC motors |
| Motor power | Four AA batteries |
| Chassis | Custom 3D-printed casing |

| Signal | ESP32 GPIO |
| --- | --- |
| PWMA | 12 |
| AIN2 | 14 |
| AIN1 | 27 |
| BIN1 | 26 |
| BIN2 | 25 |
| PWMB | 33 |

The motor driver and ESP32 share a common ground. Power the motors separately
from the ESP32 logic supply.

## Contributors

- Hemish — ESP32 firmware and controller software
- Harmish — motor wiring, power setup, and hardware debugging
